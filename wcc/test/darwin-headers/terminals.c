#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

static void require(int condition, const char *what) {
  if (condition) return;
  printf("%s: %s\n", what, strerror(errno));
  exit(1);
}

static void show(const char *when, int fd) {
  struct termios settings;
  require(tcgetattr(fd, &settings) == 0, "tcgetattr");
  printf("%s: input %lx output %lx control %lx local %lx speed %lu %lu characters", when, settings.c_iflag, settings.c_oflag,
         settings.c_cflag, settings.c_lflag, cfgetispeed(&settings), cfgetospeed(&settings));
  for (int i = 0; i < NCCS; i++) printf(" %02x", settings.c_cc[i]);
  printf("\n");
}

static void show_arriving(const char *what, int fd) {
  struct pollfd waiting = {.fd = fd, .events = POLLIN};
  char buf[64];
  int count = poll(&waiting, 1, 200) > 0 ? (int)read(fd, buf, sizeof buf) : 0;
  printf("%s %d:", what, count);
  for (int i = 0; i < count; i++) printf(" %02x", (unsigned char)buf[i]);
  printf("\n");
}

static int run_in_a_session_of(const char *terminal, int started) {
  signal(SIGINT, SIG_DFL);
  setsid();
  int fd = open(terminal, O_RDWR);
  if (ioctl(fd, TIOCSCTTY, 0) != 0) return 2;
  if (tcgetsid(fd) != getpid()) return 3;
  if (tcgetpgrp(fd) != getpgrp()) return 4;
  write(started, "s", 1);
  pause();
  return 5;
}

int main(void) {
  int master = posix_openpt(O_RDWR | O_NOCTTY);
  require(master >= 0 && grantpt(master) == 0 && unlockpt(master) == 0, "posix_openpt");
  char *name = ptsname(master);
  int terminal = open(name, O_RDWR | O_NOCTTY);
  require(terminal >= 0 && isatty(terminal), "open");
  show("new", terminal);

  struct winsize size = {.ws_row = 24, .ws_col = 80}, seen = {0};
  require(ioctl(master, TIOCSWINSZ, &size) == 0, "TIOCSWINSZ");
  require(ioctl(terminal, TIOCGWINSZ, &seen) == 0, "TIOCGWINSZ");
  printf("size %d %d\n", seen.ws_row, seen.ws_col);

  struct termios original, settings;
  tcgetattr(terminal, &original);
  settings = original;
  settings.c_lflag &= ~(tcflag_t)(ECHO | ECHOE | ECHOK | ECHONL);
  settings.c_cc[VEOL] = ';';
  settings.c_cc[VERASE] = _POSIX_VDISABLE;
  cfsetspeed(&settings, B38400);
  require(tcsetattr(terminal, TCSANOW, &settings) == 0, "tcsetattr");
  show("lines without echo", terminal);
  write(master, "no end", 6);
  show_arriving("before the end of a line", terminal);
  write(master, ";", 1);
  show_arriving("after it", terminal);
  show_arriving("echoed", master);

  require(tcsetattr(terminal, TCSAFLUSH, &original) == 0, "tcsetattr");
  write(master, "a\r", 2);
  show_arriving("line", terminal);
  show_arriving("echoed", master);

  settings = original;
  cfmakeraw(&settings);
  settings.c_cc[VMIN] = 1;
  settings.c_cc[VTIME] = 0;
  require(tcsetattr(terminal, TCSADRAIN, &settings) == 0, "tcsetattr");
  show("raw", terminal);
  write(master, "\003\r", 2);
  show_arriving("typed", terminal);
  write(terminal, "\n", 1);
  show_arriving("drawn", master);
  write(master, "lost", 4);
  require(tcflush(terminal, TCIFLUSH) == 0, "tcflush");
  show_arriving("flushed", terminal);

  require(tcsetattr(terminal, TCSANOW, &original) == 0, "tcsetattr");
  fflush(stdout);
  int started[2];
  char byte;
  require(pipe(started) == 0, "pipe");
  pid_t child = fork();
  if (child == 0) _exit(run_in_a_session_of(name, started[1]));
  close(started[1]);
  if (read(started[0], &byte, 1) == 1) write(master, "\003", 1);
  show_arriving("echoed", master);
  int status;
  waitpid(child, &status, 0);
  printf("interrupted %d by %d exit %d\n", WIFSIGNALED(status), WTERMSIG(status), WEXITSTATUS(status));
  close(terminal);
  close(master);
  return 0;
}
