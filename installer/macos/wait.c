// Blood 0.0.25 uses four macOS 14.4 address-wait functions. Use the native
// operations when present, and a process-local wait set on macOS 13–14.3.
// The generated code uses only private, aligned 32-bit words and flags = 0.
#include <errno.h>
#include <os/os_sync_wait_on_address.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>

typedef struct Waiter {
    void *word;
    pthread_cond_t cond;
    int notified;
    struct Waiter *next;
} Waiter;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static Waiter *head;

static int error(int code) {
    errno = code;
    return -1;
}

static int fallback_wait(void *word, uint64_t expected, uint64_t timeout_ns) {
    Waiter w = { .word = word, .cond = PTHREAD_COND_INITIALIZER };
    int result = 0, count = 0;
    pthread_mutex_lock(&lock);
    // Test and enlist under the same lock used to signal. A wake between
    // the runtime's initial load and this point cannot be lost.
    if (atomic_load_explicit((_Atomic uint32_t *)word, memory_order_acquire) == (uint32_t)expected) {
        w.next = head;
        head = &w;
        if (timeout_ns) {
            struct timespec delay = { timeout_ns / 1000000000, timeout_ns % 1000000000 };
            result = pthread_cond_timedwait_relative_np(&w.cond, &lock, &delay);
        } else {
            result = pthread_cond_wait(&w.cond, &lock);
        }
        Waiter **entry = &head;
        while (*entry != &w) entry = &(*entry)->next;
        *entry = w.next;
        if (w.notified) result = 0;
    }
    for (Waiter *other = head; other; other = other->next)
        count += other->word == word && !other->notified;
    pthread_mutex_unlock(&lock);
    pthread_cond_destroy(&w.cond);
    return result ? error(result) : count;
}

static int fallback_wake(void *word, int all) {
    int found = 0;
    pthread_mutex_lock(&lock);
    for (Waiter *w = head; w; w = w->next) {
        if (w->word != word || w->notified) continue;
        found = w->notified = 1;
        pthread_cond_signal(&w->cond);
        if (!all) break;
    }
    pthread_mutex_unlock(&lock);
    return found ? 0 : error(ENOENT);
}

int orvia_sync_wait_on_address(void *word, uint64_t value, size_t n, unsigned flags) {
#ifndef ORVIA_TEST_WAIT
    if (__builtin_available(macOS 14.4, *)) return os_sync_wait_on_address(word, value, n, flags);
#endif
    if (n != 4 || flags) return error(EINVAL);
    return fallback_wait(word, value, 0);
}

int orvia_sync_wait_on_address_with_timeout(void *word, uint64_t value, size_t n, unsigned flags,
                                           unsigned clock, uint64_t ns) {
#ifndef ORVIA_TEST_WAIT
    if (__builtin_available(macOS 14.4, *))
        return os_sync_wait_on_address_with_timeout(word, value, n, flags, clock, ns);
#endif
    if (n != 4 || flags || clock != 32 || !ns) return error(EINVAL);
    return fallback_wait(word, value, ns);
}

int orvia_sync_wake_by_address_any(void *word, size_t n, unsigned flags) {
#ifndef ORVIA_TEST_WAIT
    if (__builtin_available(macOS 14.4, *)) return os_sync_wake_by_address_any(word, n, flags);
#endif
    if (n != 4 || flags) return error(EINVAL);
    return fallback_wake(word, 0);
}

int orvia_sync_wake_by_address_all(void *word, size_t n, unsigned flags) {
#ifndef ORVIA_TEST_WAIT
    if (__builtin_available(macOS 14.4, *)) return os_sync_wake_by_address_all(word, n, flags);
#endif
    if (n != 4 || flags) return error(EINVAL);
    return fallback_wake(word, 1);
}
