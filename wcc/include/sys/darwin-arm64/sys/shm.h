#ifndef _WCC_DARWIN_SYS_SHM_H
#define _WCC_DARWIN_SYS_SHM_H

#include <sys/ipc.h>

typedef unsigned short shmatt_t;

#define SHM_RDONLY 010000
#define SHM_RND    020000
#define SHM_R      000400
#define SHM_W      000200
#if defined(__aarch64__)
#define SHMLBA 16384
#else
#define SHMLBA 4096
#endif

#pragma pack(push, 4)
struct shmid_ds {
  struct ipc_perm shm_perm;
  size_t shm_segsz;
  pid_t shm_lpid;
  pid_t shm_cpid;
  shmatt_t shm_nattch;
  time_t shm_atime;
  time_t shm_dtime;
  time_t shm_ctime;
  void *shm_internal;
};
#pragma pack(pop)

int shmget(key_t key, size_t size, int flags);
void *shmat(int id, const void *address, int flags);
int shmdt(const void *address);
int shmctl(int id, int command, struct shmid_ds *buf);

#endif
