/* The converter as a program: sstexconv scan|convert|remove GAME [OUTPUT] [THREADS]. */
#include "sstexconv.h"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: %s scan|convert|remove GAME [OUTPUT] [THREADS]\n", argv[0]);
        return 2;
    }
    const char *game = argv[2], *output = argc > 3 ? argv[3] : game;
    sstexconv_progress p;
    if (!strcmp(argv[1], "scan")) {
        sstexconv_status s;
        if (sstexconv_scan(game, output, nullptr, -1, &s)) { sstexconv_get_progress(&p); fprintf(stderr, "%s\n", p.message); return 1; }
        printf("archives %lld, %.1f MB; needed %.1f MB; converted levels %lld, %.1f MB, complete %d, stale %d\n",
               static_cast<long long>(s.archives), static_cast<double>(s.bytes) / 1e6, static_cast<double>(s.needed) / 1e6,
               static_cast<long long>(s.converted_levels), static_cast<double>(s.converted_bytes) / 1e6, s.complete, s.stale);
        return 0;
    }
    if (!strcmp(argv[1], "remove")) return sstexconv_remove(output) ? 1 : 0;
    if (strcmp(argv[1], "convert")) return 2;
    signal(SIGINT, [](int) { sstexconv_cancel(); });
    signal(SIGTERM, [](int) { sstexconv_cancel(); });
    std::atomic<bool> stop{false};
    std::thread reporter([&] {
        for (int i = 1; !stop; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            if (i % 25) continue;
            sstexconv_progress q;
            sstexconv_get_progress(&q);
            printf("%.0f of %.0f MB, %lld levels\n", static_cast<double>(q.bytes_done) / 1e6, static_cast<double>(q.bytes_total) / 1e6,
                   static_cast<long long>(q.levels));
            fflush(stdout);
        }
    });
    auto start = std::chrono::steady_clock::now();
    int result = sstexconv_convert(game, output, nullptr, -1, argc > 4 ? atoi(argv[4]) : 0);
    stop = true;
    reporter.join();
    sstexconv_get_progress(&p);
    double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    printf("result %d after %.1f s: %lld levels, %.0f MB read %s\n", result, seconds, static_cast<long long>(p.levels),
           static_cast<double>(p.bytes_done) / 1e6, p.message);
    return result < 0;
}
