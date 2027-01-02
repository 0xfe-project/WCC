#ifndef _WCC_DARWIN_SYS_IPC_H
#define _WCC_DARWIN_SYS_IPC_H

#include <sys/types.h>

struct ipc_perm {
  uid_t uid;
  gid_t gid;
  uid_t cuid;
  gid_t cgid;
  mode_t mode;
  unsigned short _seq;
  key_t _key;
};

#define IPC_CREAT   001000
#define IPC_EXCL    002000
#define IPC_NOWAIT  004000
#define IPC_PRIVATE ((key_t)0)
#define IPC_RMID    0
#define IPC_SET     1
#define IPC_STAT    2

key_t ftok(const char *path, int project);

#endif
