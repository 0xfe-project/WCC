#ifndef _WCC_DARWIN_SYS_TYPES_H
#define _WCC_DARWIN_SYS_TYPES_H

#include <stddef.h>
#include <stdint.h>
#include <machine/endian.h>

typedef long ssize_t;
typedef long long off_t;
typedef long time_t;
typedef unsigned long clock_t;

typedef int pid_t;
typedef unsigned int uid_t;
typedef unsigned int gid_t;
typedef unsigned int id_t;
typedef int key_t;
typedef unsigned short mode_t;
typedef unsigned short nlink_t;
typedef int dev_t;
typedef unsigned long long ino_t;
typedef int blksize_t;
typedef long long blkcnt_t;
typedef unsigned int fsblkcnt_t;
typedef unsigned int fsfilcnt_t;
typedef int suseconds_t;
typedef unsigned int useconds_t;
typedef int daddr_t;
typedef char *caddr_t;

typedef unsigned char u_char;
typedef unsigned short u_short;
typedef unsigned int u_int;
typedef unsigned long u_long;
typedef unsigned short ushort;
typedef unsigned int uint;
typedef unsigned char u_int8_t;
typedef unsigned short u_int16_t;
typedef unsigned int u_int32_t;
typedef unsigned long long u_int64_t;
typedef long long quad_t;
typedef unsigned long long u_quad_t;

#define major(device)       ((int)(((unsigned int)(device) >> 24) & 0xff))
#define minor(device)       ((int)((device) & 0xffffff))
#define makedev(high, low)  ((dev_t)(((high) << 24) | (low)))

#include <sys/select.h>

#endif
