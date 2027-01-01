#ifndef _WCC_DARWIN_SYS_SEM_H
#define _WCC_DARWIN_SYS_SEM_H

#include <sys/ipc.h>

#pragma pack(push, 4)
struct semid_ds {
  struct ipc_perm sem_perm;
  int32_t sem_base;
  unsigned short sem_nsems;
  time_t sem_otime;
  int32_t sem_pad1;
  time_t sem_ctime;
  int32_t sem_pad2;
  int32_t sem_pad3[4];
};
#pragma pack(pop)

struct sembuf {
  unsigned short sem_num;
  short sem_op;
  short sem_flg;
};

union semun {
  int val;
  struct semid_ds *buf;
  unsigned short *array;
};

#define GETNCNT  3
#define GETPID   4
#define GETVAL   5
#define GETALL   6
#define GETZCNT  7
#define SETVAL   8
#define SETALL   9
#define SEM_UNDO 010000
#define SEM_A    0200
#define SEM_R    0400

int semget(key_t key, int count, int flags);
int semop(int id, struct sembuf *operations, size_t count);
int semctl(int id, int number, int command, ...);

#endif
