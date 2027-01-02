#ifndef _WCC_DARWIN_SYS_SOCKET_H
#define _WCC_DARWIN_SYS_SOCKET_H

#include <sys/types.h>
#include <sys/uio.h>

typedef unsigned char sa_family_t;
typedef uint32_t socklen_t;

#define SOCK_STREAM     1
#define SOCK_DGRAM      2
#define SOCK_RAW        3
#define SOCK_RDM        4
#define SOCK_SEQPACKET  5
#define SOCK_MAXADDRLEN 255

#define SOL_SOCKET 0xffff
#define SOMAXCONN  128

#define SO_DEBUG               0x0001
#define SO_ACCEPTCONN          0x0002
#define SO_REUSEADDR           0x0004
#define SO_KEEPALIVE           0x0008
#define SO_DONTROUTE           0x0010
#define SO_BROADCAST           0x0020
#define SO_USELOOPBACK         0x0040
#define SO_LINGER              0x0080
#define SO_LINGER_SEC          0x1080
#define SO_OOBINLINE           0x0100
#define SO_REUSEPORT           0x0200
#define SO_TIMESTAMP           0x0400
#define SO_TIMESTAMP_MONOTONIC 0x0800
#define SO_SNDBUF              0x1001
#define SO_RCVBUF              0x1002
#define SO_SNDLOWAT            0x1003
#define SO_RCVLOWAT            0x1004
#define SO_SNDTIMEO            0x1005
#define SO_RCVTIMEO            0x1006
#define SO_ERROR               0x1007
#define SO_TYPE                0x1008
#define SO_NREAD               0x1020
#define SO_NOSIGPIPE           0x1022
#define SO_NWRITE              0x1024
#define SO_REUSESHAREUID       0x1025
#define SO_RANDOMPORT          0x1082

#define AF_UNSPEC    0
#define AF_UNIX      1
#define AF_LOCAL     AF_UNIX
#define AF_INET      2
#define AF_SNA       11
#define AF_APPLETALK 16
#define AF_ROUTE     17
#define AF_LINK      18
#define AF_IPX       23
#define AF_INET6     30
#define AF_SYSTEM    32
#define AF_PPP       34
#define AF_UTUN      38
#define AF_VSOCK     40

#define PF_UNSPEC    AF_UNSPEC
#define PF_UNIX      AF_UNIX
#define PF_LOCAL     AF_LOCAL
#define PF_INET      AF_INET
#define PF_SNA       AF_SNA
#define PF_APPLETALK AF_APPLETALK
#define PF_ROUTE     AF_ROUTE
#define PF_LINK      AF_LINK
#define PF_IPX       AF_IPX
#define PF_INET6     AF_INET6
#define PF_SYSTEM    AF_SYSTEM
#define PF_PPP       AF_PPP
#define PF_UTUN      AF_UTUN
#define PF_VSOCK     AF_VSOCK

#define MSG_OOB       0x1
#define MSG_PEEK      0x2
#define MSG_DONTROUTE 0x4
#define MSG_EOR       0x8
#define MSG_TRUNC     0x10
#define MSG_CTRUNC    0x20
#define MSG_WAITALL   0x40
#define MSG_DONTWAIT  0x80
#define MSG_EOF       0x100
#define MSG_NOSIGNAL  0x80000

#define SHUT_RD   0
#define SHUT_WR   1
#define SHUT_RDWR 2

#define SCM_RIGHTS              0x01
#define SCM_TIMESTAMP           0x02
#define SCM_CREDS               0x03
#define SCM_TIMESTAMP_MONOTONIC 0x04

struct linger {
  int l_onoff;
  int l_linger;
};

struct sockaddr {
  uint8_t sa_len;
  sa_family_t sa_family;
  char sa_data[14];
};

struct sockaddr_storage {
  uint8_t ss_len;
  sa_family_t ss_family;
  char __ss_pad1[6];
  int64_t __ss_align;
  char __ss_pad2[112];
};

struct msghdr {
  void *msg_name;
  socklen_t msg_namelen;
  struct iovec *msg_iov;
  int msg_iovlen;
  void *msg_control;
  socklen_t msg_controllen;
  int msg_flags;
};

struct cmsghdr {
  socklen_t cmsg_len;
  int cmsg_level;
  int cmsg_type;
};

struct sf_hdtr {
  struct iovec *headers;
  int hdr_cnt;
  struct iovec *trailers;
  int trl_cnt;
};

#define _WCC_CMSG_ALIGN(size) (((size_t)(size) + 3) & ~(size_t)3)
#define _WCC_CMSG_END(header) ((char *)(header)->msg_control + (header)->msg_controllen)
#define _WCC_CMSG_AFTER(cmsg) ((char *)(cmsg) + _WCC_CMSG_ALIGN((cmsg)->cmsg_len))

#define CMSG_LEN(size)   (_WCC_CMSG_ALIGN(sizeof(struct cmsghdr)) + (size))
#define CMSG_SPACE(size) (_WCC_CMSG_ALIGN(sizeof(struct cmsghdr)) + _WCC_CMSG_ALIGN(size))
#define CMSG_DATA(cmsg)  ((unsigned char *)(cmsg) + _WCC_CMSG_ALIGN(sizeof(struct cmsghdr)))
#define CMSG_FIRSTHDR(header) \
  ((header)->msg_controllen < sizeof(struct cmsghdr) ? (struct cmsghdr *)0 : (struct cmsghdr *)(header)->msg_control)
#define CMSG_NXTHDR(header, cmsg) \
  ((cmsg) == (struct cmsghdr *)0 ? CMSG_FIRSTHDR(header) \
   : _WCC_CMSG_AFTER(cmsg) + sizeof(struct cmsghdr) > _WCC_CMSG_END(header) ? (struct cmsghdr *)0 \
   : (struct cmsghdr *)_WCC_CMSG_AFTER(cmsg))

int socket(int domain, int type, int protocol);
int socketpair(int domain, int type, int protocol, int *fds);
int bind(int fd, const struct sockaddr *address, socklen_t size);
int listen(int fd, int backlog);
int accept(int fd, struct sockaddr *restrict address, socklen_t *restrict size);
int connect(int fd, const struct sockaddr *address, socklen_t size);
int shutdown(int fd, int how);
int sockatmark(int fd);
int getpeername(int fd, struct sockaddr *restrict address, socklen_t *restrict size);
int getsockname(int fd, struct sockaddr *restrict address, socklen_t *restrict size);
int getsockopt(int fd, int level, int option, void *restrict value, socklen_t *restrict size);
int setsockopt(int fd, int level, int option, const void *value, socklen_t size);
ssize_t recv(int fd, void *buf, size_t size, int flags);
ssize_t recvfrom(int fd, void *buf, size_t size, int flags, struct sockaddr *restrict address,
                 socklen_t *restrict address_size);
ssize_t recvmsg(int fd, struct msghdr *message, int flags);
ssize_t send(int fd, const void *buf, size_t size, int flags);
ssize_t sendto(int fd, const void *buf, size_t size, int flags, const struct sockaddr *address,
               socklen_t address_size);
ssize_t sendmsg(int fd, const struct msghdr *message, int flags);
int sendfile(int file, int socket, off_t offset, off_t *size, struct sf_hdtr *around, int flags);

#endif
