/* The POSIX calls sstexconv.cpp uses, for the PC test build. */
#ifndef WIN32_FILES_H
#define WIN32_FILES_H

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <io.h>
#include <direct.h>
#include <strings.h>

#define O_CLOEXEC 0
#define mkdir(path, mode) _mkdir(path)
#define fsync(fd) _commit(fd)

static inline ssize_t win32_transfer(int fd, void *buffer, size_t size, uint64_t offset, bool write)
{
    OVERLAPPED at = {};
    at.Offset = static_cast<DWORD>(offset);
    at.OffsetHigh = static_cast<DWORD>(offset >> 32);
    HANDLE file = reinterpret_cast<HANDLE>(_get_osfhandle(fd));
    DWORD part = static_cast<DWORD>(size < (1u << 30) ? size : (1u << 30)), n = 0;
    return (write ? WriteFile(file, buffer, part, &n, &at) : ReadFile(file, buffer, part, &n, &at)) ? static_cast<ssize_t>(n) : -1;
}
#define pread(fd, buffer, size, offset) win32_transfer(fd, buffer, size, static_cast<uint64_t>(offset), false)
#define pwrite(fd, buffer, size, offset) win32_transfer(fd, const_cast<void *>(static_cast<const void *>(buffer)), size, static_cast<uint64_t>(offset), true)

struct statvfs { unsigned long long f_bavail, f_frsize; };
static inline int statvfs(const char *path, struct statvfs *out)
{
    ULARGE_INTEGER available;
    if (!GetDiskFreeSpaceExA(path, &available, nullptr, nullptr)) return -1;
    out->f_bavail = available.QuadPart;
    out->f_frsize = 1;
    return 0;
}

#endif
