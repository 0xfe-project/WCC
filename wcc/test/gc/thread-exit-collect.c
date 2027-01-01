#include "gc_test.h"
#include <pthread.h>
#define WORKERS 4
#define ROUNDS 40
static void *collect_and_exit(void *arg) {
    GC_gcollect();
    return arg;
}
int main(void) {
    for (int round = 0; round < ROUNDS; round++) {
        pthread_t threads[WORKERS];
        for (uintptr_t i = 0; i < WORKERS; i++)
            GC_CHECK(pthread_create(&threads[i], 0, collect_and_exit, (void *)i) == 0);
        for (uintptr_t i = 0; i < WORKERS; i++) {
            void *result;
            GC_CHECK(pthread_join(threads[i], &result) == 0);
            GC_CHECK(result == (void *)i);
        }
    }
    return 0;
}
