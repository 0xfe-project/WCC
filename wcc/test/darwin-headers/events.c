#include <errno.h>
#include <libproc.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <mach-o/getsect.h>
#include <mach-o/ldsyms.h>
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/event.h>
#include <sys/ucontext.h>
#include <sys/wait.h>
#include <unistd.h>

static void require(int condition, const char *what) {
  if (condition) return;
  printf("%s: %s\n", what, strerror(errno));
  exit(1);
}

static void wait_for_events(void) {
  int queue = kqueue(), wide_queue = kqueue(), pipes[2];
  require(queue >= 0 && wide_queue >= 0 && pipe(pipes) == 0, "kqueue");
  fflush(stdout);
  pid_t child = fork();
  if (child == 0) {
    char go;
    _exit(read(pipes[0], &go, 1) == 1 ? 3 : 4);
  }
  int marker;
  struct kevent changes[3], event = {0};
  EV_SET(&changes[0], child, EVFILT_PROC, EV_ADD | EV_ONESHOT, NOTE_EXIT | NOTE_EXITSTATUS, 0, &marker);
  EV_SET(&changes[1], 77, EVFILT_USER, EV_ADD | EV_CLEAR, 0, 0, NULL);
  EV_SET(&changes[2], 77, EVFILT_USER, 0, NOTE_TRIGGER | NOTE_FFCOPY | 5, 0, NULL);
  struct timespec patience = {.tv_sec = 5};
  require(kevent(queue, changes, 3, &event, 1, &patience) == 1, "kevent");
  printf("user %d %d flags %x\n", (int)event.ident, event.filter == EVFILT_USER, event.fflags);
  write(pipes[1], "g", 1);
  require(kevent(queue, NULL, 0, &event, 1, &patience) == 1, "kevent");
  int status = (int)event.data;
  printf("exited %d status %d marked %d\n", event.ident == (uintptr_t)child, WEXITSTATUS(status), event.udata == &marker);
  waitpid(child, NULL, 0);

  write(pipes[1], "four", 4);
  struct kevent64_s wide[2];
  EV_SET64(&wide[0], pipes[0], EVFILT_READ, EV_ADD, 0, 0, 11, 12, 13);
  EV_SET(&changes[0], 999, EVFILT_READ, EV_ADD | EV_RECEIPT, 0, 0, NULL);
  require(kevent64(wide_queue, wide, 1, &wide[1], 1, KEVENT_FLAG_NONE, &patience) == 1, "kevent64");
  printf("readable %d bytes %d user %d\n", wide[1].ident == (uint64_t)pipes[0], (int)wide[1].data, (int)wide[1].udata);
  require(kevent(queue, changes, 1, &event, 1, &patience) == 1, "kevent");
  printf("refused %d %d\n", (event.flags & EV_ERROR) != 0, event.data == EBADF);
  close(queue);
  close(wide_queue);
}

static sigjmp_buf recovered;
static volatile uintptr_t faulting_code;

static void continue_after_fault(void) { siglongjmp(recovered, 1); }

static void redirect_fault(int signal, siginfo_t *info, void *context) {
  ucontext_t *user = context;
  (void)signal, (void)info;
#if defined(__aarch64__)
  faulting_code = __darwin_arm_thread_state64_get_pc(user->uc_mcontext->__ss);
  __darwin_arm_thread_state64_set_pc_fptr(user->uc_mcontext->__ss, continue_after_fault);
  __darwin_arm_thread_state64_set_sp(user->uc_mcontext->__ss, __darwin_arm_thread_state64_get_sp(user->uc_mcontext->__ss) & ~(uintptr_t)15);
#else
  faulting_code = user->uc_mcontext->__ss.__rip;
  user->uc_mcontext->__ss.__rip = (uintptr_t)continue_after_fault;
  user->uc_mcontext->__ss.__rsp = (user->uc_mcontext->__ss.__rsp & ~(uintptr_t)15) - 8;
#endif
}

static void redirect_a_fault(void) {
  unsigned long size = 0;
  uintptr_t code = (uintptr_t)getsegmentdata(&_mh_execute_header, "__TEXT", &size);
  struct sigaction action = {.sa_sigaction = redirect_fault, .sa_flags = SA_SIGINFO};
  sigaction(SIGSEGV, &action, NULL);
  sigaction(SIGBUS, &action, NULL);
  if (sigsetjmp(recovered, 1) == 0) {
    *(volatile int *)16 = 1;
    printf("no fault\n");
  }
  printf("redirected from the program %d\n", faulting_code - code < size);
}

static void describe_the_program(void) {
  char path[PATH_MAX], real[PATH_MAX], reported[PROC_PIDPATHINFO_MAXSIZE];
  uint32_t size = sizeof path;
  require(_NSGetExecutablePath(path, &size) == 0 && realpath(path, real) != NULL, "_NSGetExecutablePath");
  require(proc_pidpath(getpid(), reported, sizeof reported) > 0, "proc_pidpath");
  printf("path %d\n", strcmp(real, reported) == 0);
  size = 1;
  printf("too small %d\n", _NSGetExecutablePath(path, &size) == -1 && size > 1);
  printf("header %x %d\n", _mh_execute_header.magic, _dyld_get_image_header(0) == (const struct mach_header *)&_mh_execute_header);
  struct rusage_info_v4 usage;
  require(proc_pid_rusage(getpid(), RUSAGE_INFO_V4, (rusage_info_t *)&usage) == 0, "proc_pid_rusage");
  printf("usage %d %d\n", usage.ri_resident_size > 0, usage.ri_proc_start_abstime > 0);
}

int main(void) {
  wait_for_events();
  redirect_a_fault();
  describe_the_program();
  return 0;
}
