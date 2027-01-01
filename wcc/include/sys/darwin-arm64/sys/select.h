#ifndef _WCC_DARWIN_SYS_SELECT_H
#define _WCC_DARWIN_SYS_SELECT_H

#include <bits/timespec.h>
#include <bits/timeval.h>

#define FD_SETSIZE 1024
#define NFDBITS    32UL

typedef struct fd_set {
  int fds_bits[FD_SETSIZE / NFDBITS];
} fd_set;

#define FD_ZERO(set)     ((void)__builtin_memset((set), 0, sizeof(*(set))))
#define FD_SET(fd, set)  ((void)((set)->fds_bits[(fd) / NFDBITS] |= (int)(1U << ((fd) % NFDBITS))))
#define FD_CLR(fd, set)  ((void)((set)->fds_bits[(fd) / NFDBITS] &= (int)~(1U << ((fd) % NFDBITS))))
#define FD_ISSET(fd, set) ((int)((unsigned int)(set)->fds_bits[(fd) / NFDBITS] >> ((fd) % NFDBITS) & 1U))
#define FD_COPY(from, to) ((void)(*(to) = *(from)))

#if defined(__x86_64__)
#define select select$1050
#endif

int select(int nfds, fd_set *restrict readfds, fd_set *restrict writefds,
           fd_set *restrict exceptfds, struct timeval *restrict timeout);

#endif
