// Exercise the fallback on current macOS runners as well.
#define ORVIA_TEST_WAIT
#include "wait.c"
#include <assert.h>
#include <unistd.h>

static _Atomic uint32_t words[2];
static _Atomic int finished[2];

static void *reader(void *context) {
    int i = (int)(uintptr_t)context;
    while (atomic_load(&words[i]) == 0)
        assert(orvia_sync_wait_on_address(&words[i], 0, 4, 0) >= 0);
    atomic_fetch_add(&finished[i], 1);
    return NULL;
}

int main(void) {
    alarm(10);
    assert(orvia_sync_wait_on_address(words, 1, 4, 0) == 0);
    assert(orvia_sync_wait_on_address_with_timeout(words, 0, 4, 0, 32, 1000000) == -1 && errno == ETIMEDOUT);
    assert(orvia_sync_wake_by_address_any(words, 4, 0) == -1 && errno == ENOENT);
    pthread_t threads[5];
    for (int i = 0; i < 5; ++i)
        assert(pthread_create(&threads[i], NULL, reader, (void *)(uintptr_t)(i == 4)) == 0);
    for (;;) {
        int count = 0;
        pthread_mutex_lock(&lock);
        for (Waiter *w = head; w; w = w->next) ++count;
        pthread_mutex_unlock(&lock);
        if (count == 5) break;
        usleep(1000);
    }
    atomic_store(&words[0], 1);
    assert(orvia_sync_wake_by_address_any(words, 4, 0) == 0);
    while (!atomic_load(&finished[0])) usleep(1000);
    assert(atomic_load(&finished[0]) == 1 && !atomic_load(&finished[1]));
    assert(orvia_sync_wake_by_address_all(words, 4, 0) == 0);
    atomic_store(&words[1], 1);
    assert(orvia_sync_wake_by_address_all(&words[1], 4, 0) == 0);
    for (int i = 0; i < 5; ++i) assert(pthread_join(threads[i], NULL) == 0);
    assert(atomic_load(&finished[0]) == 4 && atomic_load(&finished[1]) == 1);
    assert(!head);
}
