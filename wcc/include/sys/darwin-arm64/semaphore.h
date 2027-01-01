#ifndef _WCC_DARWIN_SEMAPHORE_H
#define _WCC_DARWIN_SEMAPHORE_H

#include <sys/types.h>

typedef int sem_t;

#define SEM_VALUE_MAX 32767
#define SEM_FAILED    ((sem_t *)-1)

sem_t *sem_open(const char *name, int flags, ...);
int sem_close(sem_t *semaphore);
int sem_unlink(const char *name);
int sem_wait(sem_t *semaphore);
int sem_trywait(sem_t *semaphore);
int sem_post(sem_t *semaphore);
int sem_init(sem_t *semaphore, int shared, unsigned int value);
int sem_destroy(sem_t *semaphore);
int sem_getvalue(sem_t *restrict semaphore, int *restrict value);

#endif
