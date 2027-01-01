#include "gc_test.h"
#include <pthread.h>
#define WORKERS 3
#define COLLECTIONS 100
static void *collect(void *arg) {
    for (int i = 0; i < COLLECTIONS; i++) GC_gcollect();
    return arg;
}
int main(void) {
    pthread_t threads[WORKERS];
    for (uintptr_t i = 0; i < WORKERS; i++)
        GC_CHECK(pthread_create(&threads[i], 0, collect, (void *)i) == 0);
    for (uintptr_t i = 0; i < WORKERS; i++) GC_CHECK(pthread_join(threads[i], 0) == 0);
    return 0;
}
