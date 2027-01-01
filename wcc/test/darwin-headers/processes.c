#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;

static volatile sig_atomic_t last_signal;
static sigjmp_buf recovery;
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t recursive = PTHREAD_RECURSIVE_MUTEX_INITIALIZER;
static pthread_cond_t ready = PTHREAD_COND_INITIALIZER;
static pthread_rwlock_t readers = PTHREAD_RWLOCK_INITIALIZER;
static pthread_once_t once = PTHREAD_ONCE_INIT;
static pthread_key_t key;
static int arrived, total, initialized;

static void note(int sig) { last_signal = sig; }

static void note_details(int sig, siginfo_t *info, void *context) {
  last_signal = info->si_signo == sig && info->si_pid == getpid() && context != NULL ? sig : -1;
}

static void recover(int sig) { siglongjmp(recovery, sig); }

static void initialize(void) {
  initialized++;
  pthread_key_create(&key, NULL);
}

static void *work(void *argument) {
  pthread_once(&once, initialize);
  pthread_setspecific(key, argument);
  pthread_rwlock_rdlock(&readers);
  pthread_rwlock_unlock(&readers);
  for (int i = 0; i < 1000; i++) {
    pthread_mutex_lock(&mutex);
    total++;
    pthread_mutex_unlock(&mutex);
  }
  pthread_mutex_lock(&mutex);
  arrived++;
  pthread_cond_signal(&ready);
  pthread_mutex_unlock(&mutex);
  return pthread_getspecific(key);
}

static void threads(void) {
  pthread_t pool[4];
  for (long i = 0; i < 4; i++)
    assert(pthread_create(&pool[i], NULL, work, (void *)(i + 1)) == 0);
  pthread_mutex_lock(&mutex);
  while (arrived < 4)
    pthread_cond_wait(&ready, &mutex);
  pthread_mutex_unlock(&mutex);
  long sum = 0;
  for (int i = 0; i < 4; i++) {
    void *result;
    pthread_join(pool[i], &result);
    sum += (long)result;
  }
  printf("threads %d %ld %d\n", total, sum, initialized);

  printf("recursive %d", pthread_mutex_lock(&recursive));
  printf(" %d\n", pthread_mutex_trylock(&recursive));
  struct timespec deadline;
  clock_gettime(CLOCK_REALTIME, &deadline);
  pthread_mutex_lock(&mutex);
  printf("timeout %d\n", pthread_cond_timedwait(&ready, &mutex, &deadline) == ETIMEDOUT);
  pthread_mutex_unlock(&mutex);

  pthread_attr_t attributes;
  size_t size;
  pthread_attr_init(&attributes);
  pthread_attr_setstacksize(&attributes, 1 << 20);
  pthread_attr_getstacksize(&attributes, &size);
  printf("stack %zu\n", size);
  pthread_attr_destroy(&attributes);
}

static void signals(void) {
  signal(SIGUSR1, note);
  raise(SIGUSR1);
  printf("signal %d\n", last_signal);

  struct sigaction action = {.sa_sigaction = note_details, .sa_flags = SA_SIGINFO | SA_RESTART};
  sigemptyset(&action.sa_mask);
  sigaction(SIGUSR2, &action, NULL);
  kill(getpid(), SIGUSR2);
  printf("siginfo %d\n", last_signal);

  sigset_t blocked, pending;
  sigemptyset(&blocked);
  sigaddset(&blocked, SIGUSR1);
  sigprocmask(SIG_BLOCK, &blocked, NULL);
  raise(SIGUSR1);
  sigpending(&pending);
  printf("pending %d %d\n", sigismember(&pending, SIGUSR1), last_signal == SIGUSR2);
  sigprocmask(SIG_UNBLOCK, &blocked, NULL);
  printf("delivered %d\n", last_signal == SIGUSR1);

  signal(SIGSEGV, recover);
  signal(SIGBUS, recover);
  if (sigsetjmp(recovery, 1) == 0)
    *(volatile int *)16 = 1;
  else
    printf("recovered\n");
}

static void children(void) {
  int ends[2], status;
  pipe(ends);
  fflush(stdout);
  pid_t child = fork();
  if (child == 0) {
    dup2(ends[1], STDOUT_FILENO);
    close(ends[0]);
    execl("/bin/echo", "echo", "from", "child", (char *)NULL);
    _exit(127);
  }
  close(ends[1]);
  FILE *output = fdopen(ends[0], "r");
  char line[64];
  printf("%s", fgets(line, sizeof line, output));
  waitpid(child, &status, 0);
  printf("exited %d %d\n", WIFEXITED(status), WEXITSTATUS(status));

  fflush(stdout);
  child = fork();
  if (child == 0) {
    signal(SIGTERM, SIG_DFL);
    raise(SIGTERM);
    _exit(0);
  }
  struct rusage usage;
  wait4(child, &status, 0, &usage);
  printf("signaled %d %d usage %d\n", WIFSIGNALED(status), WTERMSIG(status), usage.ru_maxrss > 0);

  FILE *pipe_stream = popen("echo popen; exit 3", "r");
  printf("%s", fgets(line, sizeof line, pipe_stream));
  status = pclose(pipe_stream);
  printf("pclose %d\n", WEXITSTATUS(status));
  status = system("exit 4");
  printf("system %d\n", WEXITSTATUS(status));
}

static void clocks(void) {
  struct timespec before, after, pause = {0, 2000000};
  clock_gettime(CLOCK_MONOTONIC, &before);
  nanosleep(&pause, NULL);
  clock_gettime(CLOCK_MONOTONIC, &after);
  long long elapsed = (after.tv_sec - before.tv_sec) * 1000000000LL + after.tv_nsec - before.tv_nsec;
  printf("slept %d\n", elapsed >= 2000000);
  time_t moment = 1700000000;
  struct tm parts;
  char text[64];
  gmtime_r(&moment, &parts);
  strftime(text, sizeof text, "%Y-%m-%d %H:%M:%S %j %Z", &parts);
  printf("%s %ld %ld\n", text, timegm(&parts), parts.tm_gmtoff);
}

int main(int argc, char **argv) {
  setvbuf(stdout, NULL, _IOFBF, BUFSIZ);
  opterr = 0;
  char *arguments[] = {"program", "-a", "-b", "value", "rest", NULL};
  for (int option; (option = getopt(5, arguments, "ab:")) != -1;)
    printf("option %c %s\n", option, optarg ? optarg : "-");
  printf("optind %d\n", optind);

  jmp_buf jump;
  volatile int attempts = 0;
  int returned = setjmp(jump);
  if (returned < 3) {
    attempts++;
    longjmp(jump, returned + 1);
  }
  printf("setjmp %d %d\n", returned, attempts);

  threads();
  signals();
  children();
  clocks();
  struct rlimit limit;
  printf("rlimit %d %d\n", getrlimit(RLIMIT_NOFILE, &limit), limit.rlim_cur <= limit.rlim_max);
  printf("page %ld %d cpus %d\n", sysconf(_SC_PAGESIZE), getpagesize(), sysconf(_SC_NPROCESSORS_ONLN) > 0);
  setenv("WCC_HEADER_TEST", "set", 1);
  printf("environment %s %d\n", getenv("WCC_HEADER_TEST"), environ != NULL);
  fflush(stdout);
  if (argc > 1)
    return 0;
  signal(SIGABRT, SIG_DFL);
  pid_t child = fork();
  if (child == 0) {
    freopen("/dev/null", "w", stderr);
    assert(argv == NULL);
    _exit(0);
  }
  int status;
  waitpid(child, &status, 0);
  printf("assert %d\n", WTERMSIG(status));
  return 0;
}
