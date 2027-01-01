#ifndef _WCC_DARWIN_UNISTD_H
#define _WCC_DARWIN_UNISTD_H

#include <sys/types.h>

#define STDIN_FILENO  0
#define STDOUT_FILENO 1
#define STDERR_FILENO 2

#define F_OK 0
#define X_OK 1
#define W_OK 2
#define R_OK 4

#ifndef SEEK_SET
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#endif

#define F_ULOCK 0
#define F_LOCK  1
#define F_TLOCK 2
#define F_TEST  3

#define _POSIX_VERSION  200112L
#define _POSIX_VDISABLE ((unsigned char)'\377')

#define _SC_ARG_MAX           1
#define _SC_CHILD_MAX         2
#define _SC_CLK_TCK           3
#define _SC_NGROUPS_MAX       4
#define _SC_OPEN_MAX          5
#define _SC_VERSION           8
#define _SC_LINE_MAX          15
#define _SC_STREAM_MAX        26
#define _SC_TZNAME_MAX        27
#define _SC_PAGESIZE          29
#define _SC_PAGE_SIZE         _SC_PAGESIZE
#define _SC_IOV_MAX           56
#define _SC_NPROCESSORS_CONF  57
#define _SC_NPROCESSORS_ONLN  58
#define _SC_GETGR_R_SIZE_MAX  70
#define _SC_GETPW_R_SIZE_MAX  71
#define _SC_HOST_NAME_MAX     72
#define _SC_LOGIN_NAME_MAX    73
#define _SC_MONOTONIC_CLOCK   74
#define _SC_THREADS           96
#define _SC_TTY_NAME_MAX      101
#define _SC_SYMLOOP_MAX       120
#define _SC_PHYS_PAGES        200

#define _PC_LINK_MAX         1
#define _PC_MAX_CANON        2
#define _PC_MAX_INPUT        3
#define _PC_NAME_MAX         4
#define _PC_PATH_MAX         5
#define _PC_PIPE_BUF         6
#define _PC_CHOWN_RESTRICTED 7
#define _PC_NO_TRUNC         8
#define _PC_VDISABLE         9

extern char **environ;
extern char *optarg;
extern int optind;
extern int opterr;
extern int optopt;
extern int optreset;

ssize_t read(int fd, void *buf, size_t count);
ssize_t write(int fd, const void *buf, size_t count);
ssize_t pread(int fd, void *buf, size_t count, off_t offset);
ssize_t pwrite(int fd, const void *buf, size_t count, off_t offset);
int close(int fd);
off_t lseek(int fd, off_t offset, int whence);
int ftruncate(int fd, off_t length);
int truncate(const char *path, off_t length);
int fsync(int fd);
void sync(void);
int lockf(int fd, int function, off_t size);

int pipe(int fds[2]);
int dup(int fd);
int dup2(int from, int to);
int isatty(int fd);
char *ttyname(int fd);
int ttyname_r(int fd, char *buf, size_t size);

int access(const char *path, int mode);
int faccessat(int dirfd, const char *path, int mode, int flags);
int chdir(const char *path);
int fchdir(int fd);
int chroot(const char *path);
char *getcwd(char *buf, size_t size);
int chown(const char *path, uid_t owner, gid_t group);
int fchown(int fd, uid_t owner, gid_t group);
int lchown(const char *path, uid_t owner, gid_t group);

int unlink(const char *path);
int unlinkat(int dirfd, const char *path, int flags);
int rmdir(const char *path);
int link(const char *from, const char *to);
int linkat(int fromfd, const char *from, int tofd, const char *to, int flags);
int symlink(const char *target, const char *path);
int symlinkat(const char *target, int dirfd, const char *path);
ssize_t readlink(const char *restrict path, char *restrict buf, size_t size);
ssize_t readlinkat(int dirfd, const char *path, char *buf, size_t size);

pid_t getpid(void);
pid_t getppid(void);
pid_t getpgrp(void);
pid_t getpgid(pid_t pid);
pid_t getsid(pid_t pid);
int setpgid(pid_t pid, pid_t group);
pid_t setsid(void);
pid_t tcgetpgrp(int fd);
int tcsetpgrp(int fd, pid_t group);
uid_t getuid(void);
uid_t geteuid(void);
gid_t getgid(void);
gid_t getegid(void);
int setuid(uid_t uid);
int seteuid(uid_t uid);
int setgid(gid_t gid);
int setegid(gid_t gid);
int getgroups(int count, gid_t groups[]);
char *getlogin(void);
int getlogin_r(char *buf, size_t size);

pid_t fork(void);
int execl(const char *path, const char *arg, ...);
int execle(const char *path, const char *arg, ...);
int execlp(const char *file, const char *arg, ...);
int execv(const char *path, char *const argv[]);
int execve(const char *path, char *const argv[], char *const envp[]);
int execvp(const char *file, char *const argv[]);
_Noreturn void _exit(int status);

unsigned int alarm(unsigned int seconds);
unsigned int sleep(unsigned int seconds);
int usleep(useconds_t microseconds);
int pause(void);
int nice(int increment);

long sysconf(int name);
long pathconf(const char *path, int name);
long fpathconf(int fd, int name);
size_t confstr(int name, char *buf, size_t size);
int gethostname(char *name, size_t size);
int sethostname(const char *name, int size);
int getpagesize(void);
int getdtablesize(void);
int getentropy(void *buf, size_t size);
int getopt(int argc, char *const argv[], const char *options);
int mkstemp(char *template);
char *mkdtemp(char *template);
char *mktemp(char *template);
void swab(const void *restrict from, void *restrict to, ssize_t count);

#endif
