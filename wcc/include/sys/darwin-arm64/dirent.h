#ifndef _WCC_DARWIN_DIRENT_H
#define _WCC_DARWIN_DIRENT_H

#include <sys/types.h>

typedef struct _dirdesc DIR;

struct dirent {
  ino_t d_ino;
  uint64_t d_seekoff;
  uint16_t d_reclen;
  uint16_t d_namlen;
  uint8_t d_type;
  char d_name[1024];
};

#define d_fileno d_ino

#define DT_UNKNOWN 0
#define DT_FIFO    1
#define DT_CHR     2
#define DT_DIR     4
#define DT_BLK     6
#define DT_REG     8
#define DT_LNK     10
#define DT_SOCK    12
#define DT_WHT     14

#if defined(__x86_64__)
#define opendir opendir$INODE64
#define fdopendir fdopendir$INODE64
#define readdir readdir$INODE64
#define readdir_r readdir_r$INODE64
#define rewinddir rewinddir$INODE64
#define telldir telldir$INODE64
#define seekdir seekdir$INODE64
#define alphasort alphasort$INODE64
#define scandir scandir$INODE64
#endif

DIR *opendir(const char *path);
DIR *fdopendir(int fd);
struct dirent *readdir(DIR *dir);
int readdir_r(DIR *dir, struct dirent *entry, struct dirent **result);
int closedir(DIR *dir);
void rewinddir(DIR *dir);
long telldir(DIR *dir);
void seekdir(DIR *dir, long position);
int dirfd(DIR *dir);
int alphasort(const struct dirent **a, const struct dirent **b);
int scandir(const char *path, struct dirent ***entries,
            int (*select)(const struct dirent *),
            int (*compare)(const struct dirent **, const struct dirent **));

#endif
