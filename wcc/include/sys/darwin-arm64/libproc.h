#ifndef _WCC_DARWIN_LIBPROC_H
#define _WCC_DARWIN_LIBPROC_H

#include <stdint.h>
#include <sys/param.h>
#include <sys/resource.h>

#define PROC_PIDPATHINFO_MAXSIZE (4 * MAXPATHLEN)

int proc_name(int pid, void *buf, uint32_t size);
int proc_pidpath(int pid, void *buf, uint32_t size);
int proc_pid_rusage(int pid, int flavor, rusage_info_t *usage);

#endif
