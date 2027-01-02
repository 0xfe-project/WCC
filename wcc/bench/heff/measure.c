#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifdef __APPLE__
#define RSS_UNITS_PER_KILOBYTE 1024
#else
#define RSS_UNITS_PER_KILOBYTE 1
#endif

static double seconds(struct timeval t) {
  return t.tv_sec + t.tv_usec / 1e6;
}

static double now(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec + t.tv_nsec / 1e9;
}

int main(int argc, char **argv) {
  if (argc < 3) {
    fprintf(stderr, "usage: measure LOG COMMAND [ARGUMENT...]\n");
    return 2;
  }
  double begun = now();
  pid_t child = fork();
  if (child == 0) {
    execvp(argv[2], argv + 2);
    perror(argv[2]);
    _exit(127);
  }
  int status;
  struct rusage used;
  if (child < 0 || waitpid(child, &status, 0) < 0 ||
      getrusage(RUSAGE_CHILDREN, &used) < 0) {
    perror("measure");
    return 2;
  }
  char line[128];
  int length = snprintf(line, sizeof line, "%.6f %.6f %ld\n",
                        seconds(used.ru_utime) + seconds(used.ru_stime), now() - begun,
                        used.ru_maxrss / RSS_UNITS_PER_KILOBYTE);
  int log = open(argv[1], O_WRONLY | O_APPEND | O_CREAT, 0644);
  if (log < 0 || write(log, line, length) != length) {
    perror(argv[1]);
    return 2;
  }
  return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}
