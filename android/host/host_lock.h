/* The host lock of the parallel guest build: one word, 0 free, 1 held, 2 held and a thread may sleep on it.
 * The protocol is the one of bionic's plain mutex (0 -> 1 to take it; exchange to 2 before every sleep; exchange
 * to 0 to release, wake one if it was 2), but the uncontended take and release are inline. No wake-up is lost:
 * a waiter sleeps only while the word is still 2 (the kernel compares under its own lock), and whoever changes
 * the word from 2 to 0 wakes one; the woken thread puts 2 back, so further sleepers stay announced. */
#ifndef SS_HOST_LOCK_H
#define SS_HOST_LOCK_H
#include <errno.h>
#include <linux/futex.h>
#include <stdint.h>
#include <sys/syscall.h>
#include <unistd.h>

static inline __attribute__((always_inline)) int host_word_try(uint32_t *word)
{
#if defined(__aarch64__)
    uint32_t seen, failed;   /* exclusives: the outline helper of a CAS costs more than the lock itself */
    __asm__ volatile("1: ldaxr %w0, %2\n\tcbnz %w0, 2f\n\tstxr %w1, %w3, %2\n\tcbnz %w1, 1b\n2:"
                     : "=&r"(seen), "=&r"(failed), "+Q"(*word) : "r"(1u) : "memory");
    return !seen;
#else
    uint32_t none = 0;
    return __atomic_compare_exchange_n(word, &none, 1u, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
#endif
}

/* Frees the lock; nonzero: a thread may sleep on it, call host_word_wake. */
static inline __attribute__((always_inline)) int host_word_release(uint32_t *word)
{
#if defined(__aarch64__)
    uint32_t seen, failed;
    __asm__ volatile("1: ldxr %w0, %2\n\tstlxr %w1, wzr, %2\n\tcbnz %w1, 1b"
                     : "=&r"(seen), "=&r"(failed), "+Q"(*word) : : "memory");
    return seen == 2u;
#else
    return __atomic_exchange_n(word, 0u, __ATOMIC_RELEASE) == 2u;
#endif
}

static __attribute__((noinline, unused)) void host_word_wake(uint32_t *word)
{
    int saved = errno;
    syscall(SYS_futex, word, FUTEX_WAKE_PRIVATE, 1, NULL, NULL, 0);
    errno = saved;
}

static __attribute__((noinline, unused)) void host_word_wait(uint32_t *word)
{
    int saved = errno;
    while (__atomic_exchange_n(word, 2u, __ATOMIC_ACQUIRE))
        syscall(SYS_futex, word, FUTEX_WAIT_PRIVATE, 2, NULL, NULL, 0);
    errno = saved;
}
#endif
