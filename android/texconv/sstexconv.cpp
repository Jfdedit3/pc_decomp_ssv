/* The Split/Second texture converter (sstexconv.h). C++17. */
#include "sstexconv.h"
#include "sstc.h"
extern "C" {
#include "../host/dxt_astc.h"
}
#include "../launcher/native/zipmount.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef _WIN32
#include "win32_files.h"
#else
#include <sys/resource.h>
#include <sys/statvfs.h>
#define O_BINARY 0
#endif

namespace {

/* ------------------------------------------------------------- progress */

std::mutex progress_lock;
sstexconv_progress progress_state;
std::atomic<bool> cancelled{false};
std::atomic<int64_t> done_bytes{0}, done_levels{0};

void set_state(int state)
{
    std::lock_guard<std::mutex> lock(progress_lock);
    progress_state.state = state;
}

int fail(const char *format, ...)
{
    std::lock_guard<std::mutex> lock(progress_lock);
    va_list args;
    va_start(args, format);
    vsnprintf(progress_state.message, sizeof progress_state.message, format, args);
    va_end(args);
    progress_state.state = SSTEXCONV_FAILED;
    return -1;
}

int fail_storage(uint64_t needed)
{
    fail("Not enough free storage: %llu MB are needed", static_cast<unsigned long long>((needed + 1048575) >> 20));
    std::lock_guard<std::mutex> lock(progress_lock);
    progress_state.needed = static_cast<int64_t>(needed);
    return -1;
}

void begin(int state)
{
    std::lock_guard<std::mutex> lock(progress_lock);
    progress_state = sstexconv_progress{};
    progress_state.state = state;
    done_bytes = 0;
    done_levels = 0;
}

/* ----------------------------------------------------------------- files */

bool read_exact(int fd, void *buffer, size_t size, uint64_t offset)
{
    uint8_t *p = static_cast<uint8_t *>(buffer);
    while (size) {
        ssize_t n = pread(fd, p, size, static_cast<off_t>(offset));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        p += n;
        size -= static_cast<size_t>(n);
        offset += static_cast<uint64_t>(n);
    }
    return true;
}

bool write_exact(int fd, const void *buffer, size_t size, uint64_t offset)
{
    const uint8_t *p = static_cast<const uint8_t *>(buffer);
    while (size) {
        ssize_t n = pwrite(fd, p, size, static_cast<off_t>(offset));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        p += n;
        size -= static_cast<size_t>(n);
        offset += static_cast<uint64_t>(n);
    }
    return true;
}

struct Fd {
    int fd = -1;
    Fd() = default;
    explicit Fd(int f) : fd(f) {}
    Fd(const Fd &) = delete;
    Fd &operator=(const Fd &) = delete;
    ~Fd() { if (fd >= 0) ::close(fd); }
};

bool ends_with_ci(const std::string &text, const char *suffix)
{
    size_t n = strlen(suffix);
    return text.size() >= n && !strcasecmp(text.c_str() + text.size() - n, suffix);
}

/* The game: a folder, or the stored ZIP it is played from with the folder of changed files over it. */
struct Game {
    std::string folder;
    zm_mount *mount;
    Game(const char *dir, const char *index, int fd) : folder(dir), mount(index ? zm_open(fd, index, dir) : nullptr) {}
    ~Game() { if (mount) zm_close(mount); }
    Game(const Game &) = delete;
    Game &operator=(const Game &) = delete;
};

/* One archive, read by several workers at once. */
struct Archive {
    const Game &game;
    std::string name;                   /* below the game's folder, '/' between the parts */
    const zm_entry *entry = nullptr;
    Fd file;
    uint64_t size = 0;
    bool valid = false;

    Archive(const Game &g, const std::string &n) : game(g), name(n)
    {
        file.fd = ::open((g.folder + "/" + n).c_str(), O_RDONLY | O_CLOEXEC | O_BINARY);
        struct stat st;
        if (file.fd >= 0) {
            valid = !fstat(file.fd, &st) && S_ISREG(st.st_mode);
            if (valid) size = static_cast<uint64_t>(st.st_size);
        } else if (g.mount && (entry = zm_find(g.mount, n.c_str())) && !(entry->flags & ZM_SIDECAR)) {
            size = entry->size;
            valid = true;
        }
    }
    bool read(void *buffer, size_t bytes, uint64_t at) const
    {
        if (!valid || at > size || bytes > size - at) return false;
        if (file.fd >= 0) return read_exact(file.fd, buffer, bytes, at);
        uint8_t *p = static_cast<uint8_t *>(buffer);
        while (bytes) {
            long long n = zm_pread(game.mount, entry, p, bytes, at);
            if (n <= 0) return false;
            p += n;
            bytes -= static_cast<size_t>(n);
            at += static_cast<uint64_t>(n);
        }
        return true;
    }
};

void collect(const std::string &folder, const std::string &below, int depth, std::vector<std::string> &out)
{
    DIR *d = opendir((folder + (below.empty() ? "" : "/" + below)).c_str());
    if (!d) return;
    while (dirent *e = readdir(d)) {
        if (e->d_name[0] == '.') continue;
        std::string name = below.empty() ? e->d_name : below + "/" + e->d_name;
        struct stat st;
        if (stat((folder + "/" + name).c_str(), &st)) continue;
        if (S_ISDIR(st.st_mode)) { if (depth < 12) collect(folder, name, depth + 1, out); }
        else if (ends_with_ci(name, ".ark")) out.push_back(name);
    }
    closedir(d);
}

/* The archives below the game's data folder, sorted by name. */
std::vector<std::unique_ptr<Archive>> archives(const Game &game)
{
    std::vector<std::string> names;
    DIR *d = opendir(game.folder.c_str());
    while (dirent *e = d ? readdir(d) : nullptr)
        if (!strcasecmp(e->d_name, "data")) collect(game.folder, e->d_name, 0, names);
    if (d) closedir(d);
    if (game.mount)
        zm_list(game.mount, "", [](const zm_entry *entry, void *user) {
            std::string path(entry->path, entry->length);
            if (!strncasecmp(path.c_str(), "data/", 5) && ends_with_ci(path, ".ark"))
                static_cast<std::vector<std::string> *>(user)->push_back(path);
            return 0;
        }, &names);
    auto less = [](const std::string &a, const std::string &b) { return strcasecmp(a.c_str(), b.c_str()) < 0; };
    std::sort(names.begin(), names.end(), less);
    names.erase(std::unique(names.begin(), names.end(), [](const std::string &a, const std::string &b) {
        return !strcasecmp(a.c_str(), b.c_str()); }), names.end());
    std::vector<std::unique_ptr<Archive>> out;
    for (const std::string &name : names) {
        auto archive = std::make_unique<Archive>(game, name);
        if (archive->valid) out.push_back(std::move(archive));
    }
    return out;
}

/* Names and sizes: the same for a folder and for the ZIP made of it. */
uint64_t signature_of(const std::vector<std::unique_ptr<Archive>> &list)
{
    uint64_t h = SSTC_VERSION;
    for (const auto &a : list) {
        std::string lower;
        for (char c : a->name) lower += static_cast<char>(tolower(static_cast<unsigned char>(c)));
        h = sstc_xxh64(lower.data(), lower.size(), h ^ (a->size * SSTC_P1));
    }
    return h;
}

/* -------------------------------------------------------------- archives */

uint32_t le32(const uint8_t *p) { return sstc_read32(p); }

struct Item {
    uint32_t archive, size;
    uint64_t offset;
    bool packed;
};

constexpr uint32_t MAX_ITEM = 512u << 20;

/* An .ark's entries: header { 0x10000, first size, count, index offset }, index of 20-byte records
   { size of the entry before, name hash, packed, offset, size }. */
bool read_items(const Archive &archive, uint32_t number, std::vector<Item> &out)
{
    uint8_t header[16];
    if (!archive.read(header, sizeof header, 0) || le32(header) != 0x10000u) return false;
    uint32_t count = le32(header + 8), at = le32(header + 12);
    if (count > 1000000u) return false;
    std::vector<uint8_t> index(static_cast<size_t>(count) * 20);
    if (!index.empty() && !archive.read(index.data(), index.size(), at)) return false;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t *r = &index[static_cast<size_t>(i) * 20];
        Item item{number, le32(r + 16), le32(r + 12), le32(r + 8) != 0};
        if (item.size < 24 || item.size > MAX_ITEM || item.offset > archive.size || item.size > archive.size - item.offset) continue;
        out.push_back(item);
    }
    return true;
}

/* A packed entry: its size, then LZSS with a window of 4096 bytes that starts out as zeros at position 4078;
   flag bits from the lowest up, 1 a byte as it is, 0 two bytes: window position (12 bits), length - 3 (4 bits). */
bool unpack(const std::vector<uint8_t> &in, std::vector<uint8_t> &out)
{
    if (in.size() < 4) return false;
    size_t size = le32(in.data()), i = 4, o = 0, n = in.size();
    if (size > MAX_ITEM) return false;
    out.resize(size);
    while (o < size) {
        if (i >= n) return false;
        unsigned flags = in[i++];
        for (int bit = 0; bit < 8 && o < size; ++bit, flags >>= 1) {
            if (flags & 1) {
                if (i >= n) return false;
                out[o++] = in[i++];
                continue;
            }
            if (i + 2 > n) return false;
            unsigned a = in[i], b = in[i + 1];
            i += 2;
            size_t from = a | ((b & 0xF0) << 4), length = (b & 15) + 3;
            size_t back = (4078 + o - from) & 4095;
            if (!back) back = 4096;
            length = std::min(length, size - o);
            for (size_t k = 0; k < length; ++k, ++o) out[o] = o < back ? 0 : out[o - back];
        }
    }
    return true;
}

struct Level {
    int source;
    uint32_t width, height, bytes;
    const uint8_t *data;
};

int source_of(uint32_t fourcc)
{
    switch (fourcc) {
    case 0x31545844u: return SSTC_DXT1;
    case 0x32545844u: case 0x33545844u: return SSTC_DXT3;
    case 0x34545844u: case 0x35545844u: return SSTC_DXT5;
    default: return 0;
    }
}

/* Every DXT level of every DDS file inside the entry. */
template <typename Visit> void find_levels(const uint8_t *data, size_t size, Visit visit)
{
    static const uint8_t magic[8] = { 'D', 'D', 'S', ' ', 124, 0, 0, 0 };
    const uint8_t *p = data, *end = data + size;
    while (static_cast<size_t>(end - p) >= 128) {
        p = static_cast<const uint8_t *>(memchr(p, 'D', static_cast<size_t>(end - p)));
        if (!p || end - p < 128) return;
        if (memcmp(p, magic, sizeof magic)) { ++p; continue; }
        uint32_t height = le32(p + 12), width = le32(p + 16), mips = std::max(1u, le32(p + 28));
        int source = (le32(p + 80) & 4) ? source_of(le32(p + 84)) : 0;
        uint32_t faces = (le32(p + 112) & 0x200) ? 6 : 1;
        bool volume = (le32(p + 112) & 0x200000) != 0;
        p += 128;
        if (!source || volume || !width || !height || width > 8192 || height > 8192 || mips > 14) continue;
        for (uint32_t face = 0; face < faces; ++face)
            for (uint32_t level = 0; level < mips; ++level) {
                uint32_t w = std::max(1u, width >> level), h = std::max(1u, height >> level);
                uint32_t bytes = sstc_source_bytes(source, w, h);
                if (static_cast<size_t>(end - p) < bytes) { face = faces; break; }
                visit(Level{source, w, h, bytes, p});
                p += bytes;
            }
    }
}

/* ------------------------------------------------------------ DXT to ASTC */

dxt_astc_tables tables;
std::once_flag tables_once;

/* The slow search's blocks; false when the conversion while loading gives the same ones. */
bool encode_level(const Level &level, std::vector<uint8_t> &direct, std::vector<uint8_t> &out)
{
    uint32_t bytes = sstc_encoded_bytes(level.width, level.height), pitch = (level.width + 3) / 4 * 16;
    direct.resize(bytes);
    out.resize(bytes);
    dxt_astc_convert(&tables, level.source, 0, level.data, level.width, level.height, pitch, direct.data());
    dxt_astc_convert(&tables, level.source, 1, level.data, level.width, level.height, pitch, out.data());
    return memcmp(direct.data(), out.data(), bytes) != 0;
}

/* ------------------------------------------------------------- the output */

/* Storage kept free for the system and the game's saves. */
constexpr uint64_t RESERVE = 200ull << 20;
/* The blocks between two checkpoints: an interrupted run loses at most the work on these. */
constexpr uint64_t CHECKPOINT = 24ull << 20;

uint64_t free_space(const std::string &folder)
{
    struct statvfs v;
    return statvfs(folder.c_str(), &v) ? 0 : static_cast<uint64_t>(v.f_bavail) * v.f_frsize;
}

std::string output_folder(const std::string &output) { return output + "/" + SSTC_DIR; }
std::string output_file(const std::string &output) { return output_folder(output) + "/" + SSTC_FILE; }

/* An existing conversion's header, and its index when asked for. */
bool read_output(const std::string &path, sstc_header &h, std::vector<sstc_entry> *index)
{
    Fd f(::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_BINARY));
    struct stat st;
    if (f.fd < 0 || fstat(f.fd, &st) || !read_exact(f.fd, &h, sizeof h, 0)) return false;
    if (h.magic != SSTC_MAGIC || h.version != SSTC_VERSION || h.entry_count > (1u << 24) ||
        static_cast<uint64_t>(st.st_size) < h.file_size || h.index_offset < sizeof h ||
        h.index_offset + static_cast<uint64_t>(h.entry_count) * sizeof(sstc_entry) != h.file_size) return false;
    if (!index) return true;
    index->resize(h.entry_count);
    return index->empty() || read_exact(f.fd, index->data(), index->size() * sizeof(sstc_entry), h.index_offset);
}

struct Output {
    std::string folder;
    Fd file;
    std::mutex lock;
    sstc_header header{};
    std::vector<sstc_entry> index;
    std::unordered_set<uint64_t> keys;          /* converted, or being converted */
    std::vector<uint8_t> finished;              /* per item */
    uint64_t end = sizeof(sstc_header), checkpoint_at = 0;
    std::string error;
    bool full = false;                          /* the error is a lack of storage */

    bool claim(uint64_t key)
    {
        std::lock_guard<std::mutex> l(lock);
        return error.empty() && keys.insert(key).second;
    }

    bool add(uint64_t key, const Level &level, const uint8_t *blocks)
    {
        std::lock_guard<std::mutex> l(lock);
        if (!error.empty()) return false;
        sstc_entry e{};
        e.key = key;
        e.offset = end;
        e.source_bytes = level.bytes;
        e.bytes = sstc_encoded_bytes(level.width, level.height);
        e.width = static_cast<uint16_t>(level.width);
        e.height = static_cast<uint16_t>(level.height);
        e.source = static_cast<uint8_t>(level.source);
        e.encoding = SSTC_ASTC_4X4;
        if (!write_exact(file.fd, blocks, e.bytes, end)) { full = errno == ENOSPC; error = strerror(errno); return false; }
        end = (end + e.bytes + 15) & ~15ull;
        index.push_back(e);
        header.source_bytes += e.source_bytes;
        header.converted_bytes += e.bytes;
        return true;
    }

    void finish_item(size_t item)
    {
        std::lock_guard<std::mutex> l(lock);
        finished[item] = 1;
        if (error.empty() && end - checkpoint_at >= CHECKPOINT) {
            if (free_space(folder) < RESERVE) { error = "not enough free storage"; full = true; }
            write_index();
        }
    }

    /* The index after the blocks, both on the storage before the header that points at them. Under the lock. */
    bool write_index()
    {
        while (header.items_done < finished.size() && finished[header.items_done]) header.items_done++;
        std::sort(index.begin(), index.end(), [](const sstc_entry &a, const sstc_entry &b) { return a.key < b.key; });
        size_t bytes = index.size() * sizeof(sstc_entry);
        header.magic = SSTC_MAGIC;
        header.version = SSTC_VERSION;
        header.flags = header.items_done == header.items_total ? SSTC_COMPLETE : 0;
        header.entry_count = static_cast<uint32_t>(index.size());
        header.index_offset = end;
        header.file_size = end + bytes;
        if ((bytes && !write_exact(file.fd, index.data(), bytes, end)) || fsync(file.fd) ||
            !write_exact(file.fd, &header, sizeof header, 0) || fsync(file.fd)) {
            if (error.empty()) { full = errno == ENOSPC; error = strerror(errno); }
            return false;
        }
        end = checkpoint_at = (header.file_size + 15) & ~15ull;
        return true;
    }
};

/* Converted blocks per byte of the archives, for the storage estimate: measured on the PC version's files. */
constexpr double OUTPUT_SHARE = 0.085;

uint64_t output_estimate(uint64_t archive_bytes) { return static_cast<uint64_t>(static_cast<double>(archive_bytes) * OUTPUT_SHARE); }

int convert(const Game &game, const std::string &output, int threads)
{
    begin(SSTEXCONV_SCANNING);
    cancelled = false;
    std::call_once(tables_once, [] { dxt_astc_init(&tables); });
    auto list = archives(game);
    if (list.empty()) return fail("No .ark archives in the data folder of %s", game.folder.c_str());
    std::vector<Item> items;
    uint64_t archive_bytes = 0;
    for (size_t i = 0; i < list.size(); ++i) {
        archive_bytes += list[i]->size;
        read_items(*list[i], static_cast<uint32_t>(i), items);
    }
    std::sort(items.begin(), items.end(), [](const Item &a, const Item &b) {
        return a.archive != b.archive ? a.archive < b.archive : a.offset < b.offset; });
    uint64_t signature = signature_of(list), item_bytes = 0;
    for (const Item &item : items) item_bytes += item.size;

    Output out;
    out.folder = output_folder(output);
    if (mkdir(out.folder.c_str(), 0775) && errno != EEXIST) return fail("Cannot create %s: %s", out.folder.c_str(), strerror(errno));
    std::string path = output_file(output);
    bool go_on = read_output(path, out.header, &out.index) && out.header.signature == signature && out.header.items_total == items.size();
    if (go_on && (out.header.flags & SSTC_COMPLETE)) { set_state(SSTEXCONV_DONE); return 0; }
    if (!go_on) {
        out.header = sstc_header{};
        out.index.clear();
        if (unlink(path.c_str()) && errno != ENOENT) return fail("Cannot replace %s: %s", path.c_str(), strerror(errno));
    }
    uint64_t estimate = output_estimate(archive_bytes), have = go_on ? out.header.converted_bytes : 0;
    uint64_t needed = RESERVE + (estimate > have ? estimate - have : 0);
    if (free_space(out.folder) < needed) return fail_storage(needed);
    out.file.fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_BINARY, 0664);
    if (out.file.fd < 0) return fail("Cannot create %s: %s", path.c_str(), strerror(errno));
    out.header.signature = signature;
    out.header.items_total = items.size();
    if (go_on) {
        for (const sstc_entry &e : out.index) out.keys.insert(e.key);
        out.end = out.checkpoint_at = (out.header.file_size + 15) & ~15ull;
    }
    out.finished.assign(items.size(), 0);
    size_t first = static_cast<size_t>(out.header.items_done);
    for (size_t i = 0; i < first; ++i) { out.finished[i] = 1; done_bytes += items[i].size; }
    {
        std::lock_guard<std::mutex> lock(progress_lock);
        progress_state.bytes_total = static_cast<int64_t>(item_bytes);
        progress_state.state = SSTEXCONV_CONVERTING;
    }

    std::atomic<size_t> next{first};
    std::atomic<bool> broken{false};
    auto run = [&]() {
#ifndef _WIN32
        setpriority(PRIO_PROCESS, 0, 10);        /* this thread: the launcher stays usable */
#endif
        try {
            std::vector<uint8_t> raw, unpacked, direct, blocks;
            while (!cancelled && !broken) {
                size_t i = next++;
                if (i >= items.size()) break;
                const Item &item = items[i];
                raw.resize(item.size);
                bool readable = list[item.archive]->read(raw.data(), raw.size(), item.offset);
                if (readable && item.packed) readable = unpack(raw, unpacked);
                const std::vector<uint8_t> &data = item.packed ? unpacked : raw;
                if (readable)
                    find_levels(data.data(), data.size(), [&](const Level &level) {
                        if (cancelled || broken) return;
                        if (level.source == SSTC_DXT1) return;
                        uint64_t key = sstc_key(level.data, level.bytes, level.source);
                        if (!out.claim(key)) return;
                        if (encode_level(level, direct, blocks) && !out.add(key, level, blocks.data())) broken = true;
                        done_levels++;
                    });
                if (cancelled || broken) break;
                out.finish_item(i);
                done_bytes += item.size;
            }
        } catch (const std::exception &) {
            broken = true;
        }
    };
    if (threads <= 0) threads = std::max(1, static_cast<int>(std::thread::hardware_concurrency()) - 1);
    std::vector<std::thread> pool;
    try {
        for (int t = 1; t < threads; ++t) pool.emplace_back(run);
    } catch (const std::exception &) {
        /* go on with the threads there are */
    }
    run();
    for (std::thread &t : pool) t.join();

    set_state(SSTEXCONV_FINISHING);
    std::lock_guard<std::mutex> l(out.lock);
    bool written = out.write_index();
    if (out.full) return fail_storage(RESERVE + CHECKPOINT + (estimate > out.header.converted_bytes ? estimate - out.header.converted_bytes : 0));
    if (!written || !out.error.empty()) return fail("Writing %s: %s", path.c_str(), out.error.c_str());
    if (broken) return fail("A worker ran out of memory");
    if (out.header.flags & SSTC_COMPLETE) { set_state(SSTEXCONV_DONE); return 0; }
    set_state(SSTEXCONV_CANCELLED);
    return 1;
}

int scan(const Game &game, const std::string &output, sstexconv_status *status)
{
    begin(SSTEXCONV_SCANNING);
    *status = sstexconv_status{};
    auto list = archives(game);
    for (const auto &a : list) { status->archives++; status->bytes += static_cast<int64_t>(a->size); }
    sstc_header h{};
    uint64_t estimate = output_estimate(static_cast<uint64_t>(status->bytes)), have = 0;
    if (read_output(output_file(output), h, nullptr)) {
        if (h.signature == signature_of(list)) {
            status->complete = (h.flags & SSTC_COMPLETE) != 0;
            have = h.converted_bytes;
        } else {
            status->stale = 1;
        }
        status->converted_levels = h.entry_count;
        status->converted_bytes = static_cast<int64_t>(h.file_size);
    }
    status->needed = status->complete || estimate < have ? 0 : static_cast<int64_t>(estimate - have);
    set_state(SSTEXCONV_IDLE);
    return 0;
}

}  // namespace

extern "C" int sstexconv_scan(const char *game, const char *output, const char *index, int fd, sstexconv_status *out)
try {
    if (!game || !output || !out) return -1;
    Game source(game, index, fd);
    if (index && !source.mount) return fail("Cannot open the game ZIP's index");
    return scan(source, output, out);
} catch (const std::exception &e) {
    return fail("Reading the game's archives failed: %s", e.what());
}

extern "C" int sstexconv_convert(const char *game, const char *output, const char *index, int fd, int threads)
try {
    if (!game || !output) return -1;
    Game source(game, index, fd);
    if (index && !source.mount) return fail("Cannot open the game ZIP's index");
    return convert(source, output, threads);
} catch (const std::exception &e) {
    return fail("Converting the textures failed: %s", e.what());
}

extern "C" int sstexconv_remove(const char *output)
{
    begin(SSTEXCONV_FINISHING);
    std::string path = output_file(output);
    if (unlink(path.c_str()) && errno != ENOENT) return fail("Cannot remove %s: %s", path.c_str(), strerror(errno));
    rmdir(output_folder(output).c_str());
    set_state(SSTEXCONV_DONE);
    return 0;
}

extern "C" void sstexconv_cancel(void) { cancelled = true; }

extern "C" void sstexconv_get_progress(sstexconv_progress *out)
{
    std::lock_guard<std::mutex> lock(progress_lock);
    *out = progress_state;
    out->bytes_done = done_bytes;
    out->levels = done_levels;
}
