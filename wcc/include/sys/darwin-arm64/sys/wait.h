#ifndef _WCC_DARWIN_SYS_WAIT_H
#define _WCC_DARWIN_SYS_WAIT_H

#include <sys/types.h>
#include <signal.h>
#include <sys/resource.h>

typedef enum { P_ALL, P_PID, P_PGID } idtype_t;

#define WNOHANG    0x01
#define WUNTRACED  0x02
#define WEXITED    0x04
#define WSTOPPED   0x08
#define WCONTINUED 0x10
#define WNOWAIT    0x20
#define WCOREFLAG  0x80

#define _WCC_WSTATUS(s) ((s) & 0x7f)

#define WEXITSTATUS(s)  (((s) >> 8) & 0xff)
#define WSTOPSIG(s)     ((int)((unsigned int)(s) >> 8))
#define WTERMSIG(s)     _WCC_WSTATUS(s)
#define WIFEXITED(s)    (_WCC_WSTATUS(s) == 0)
#define WIFCONTINUED(s) (_WCC_WSTATUS(s) == 0x7f && WSTOPSIG(s) == SIGCONT)
#define WIFSTOPPED(s)   (_WCC_WSTATUS(s) == 0x7f && WSTOPSIG(s) != SIGCONT)
#define WIFSIGNALED(s)  (_WCC_WSTATUS(s) != 0x7f && _WCC_WSTATUS(s) != 0)
#define WCOREDUMP(s)    ((s) & WCOREFLAG)

pid_t wait(int *status);
pid_t waitpid(pid_t pid, int *status, int options);
int waitid(idtype_t type, id_t id, siginfo_t *info, int options);
pid_t wait3(int *status, int options, struct rusage *usage);
pid_t wait4(pid_t pid, int *status, int options, struct rusage *usage);

#endif
