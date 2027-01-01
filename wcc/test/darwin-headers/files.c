#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <libgen.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/uio.h>
#include <unistd.h>

static int format(char *out, size_t size, const char *pattern, ...) {
  va_list ap;
  va_start(ap, pattern);
  int written = vsnprintf(out, size, pattern, ap);
  va_end(ap);
  return written;
}

static int is_part(const struct dirent *entry) {
  return strncmp(entry->d_name, "part", 4) == 0;
}

static void streams(const char *path) {
  FILE *file = fopen(path, "w+");
  assert(file != NULL);
  for (int i = 0; i < 5; i++)
    fprintf(file, "%d %s %.3f %c %" PRId64 " %zu\n", i, "line", i / 3.0, 'a' + i, (int64_t)i << 40, sizeof(i));
  fflush(file);
  printf("length %lld\n", (long long)ftello(file));

  fpos_t start;
  rewind(file);
  fgetpos(file, &start);
  char *line = NULL;
  size_t capacity = 0;
  ssize_t length;
  while ((length = getline(&line, &capacity, file)) > 0)
    printf("%zd: %s", length, line);
  printf("eof %d error %d\n", feof(file) != 0, ferror(file) != 0);
  free(line);

  fsetpos(file, &start);
  int number;
  char word[16], letter;
  double fraction;
  int64_t big;
  printf("fields %d", fscanf(file, "%d %15s %lf %c %" SCNd64, &number, word, &fraction, &letter, &big));
  printf(" %d %s %.3f %c %" PRId64 "\n", number, word, fraction, letter, big);
  ungetc('!', file);
  printf("ungetc %c\n", getc(file));
  fseek(file, -3, SEEK_END);
  printf("tail %d\n", fgetc(file));
  fclose(file);
}

static void descriptors(const char *path) {
  int fd = open(path, O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0640);
  assert(fd >= 0);
  struct iovec parts[2] = {{"hello ", 6}, {"vector\n", 7}};
  printf("writev %zd\n", writev(fd, parts, 2));
  printf("cloexec %d flags %d\n", fcntl(fd, F_GETFD), fcntl(fd, F_GETFL) & O_ACCMODE);

  struct stat status;
  fstat(fd, &status);
  printf("mode %o size %lld links %d regular %d fresh %d\n", status.st_mode & 0777, (long long)status.st_size,
         status.st_nlink, S_ISREG(status.st_mode), time(NULL) - status.st_mtime < 60);

  struct flock lock = {.l_type = F_WRLCK, .l_whence = SEEK_SET, .l_start = 0, .l_len = 4};
  printf("lock %d\n", fcntl(fd, F_SETLK, &lock));

  char *mapped = mmap(NULL, 13, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  assert(mapped != MAP_FAILED);
  mapped[0] = 'J';
  printf("msync %d munmap %d\n", msync(mapped, 13, MS_SYNC), munmap(mapped, 13));
  char back[14] = {0};
  printf("pread %zd %s", pread(fd, back, 13, 0), back);

  struct timeval times[2] = {{1000000000, 0}, {1000000001, 500000}};
  printf("utimes %d\n", utimes(path, times));
  stat(path, &status);
  printf("times %ld %ld.%09ld\n", status.st_atime, status.st_mtimespec.tv_sec, status.st_mtimespec.tv_nsec);
  close(fd);
}

static void directories(void) {
  mkdir("tree", 0755);
  close(creat("tree/part1", 0600));
  close(creat("tree/part2", 0600));
  symlink("part1", "tree/link");
  struct stat status;
  lstat("tree/link", &status);
  printf("link %d target size %lld\n", S_ISLNK(status.st_mode), (long long)status.st_size);

  DIR *directory = opendir("tree");
  int count = 0, links = 0;
  for (struct dirent *entry; (entry = readdir(directory));) {
    count++;
    links += entry->d_type == DT_LNK;
    assert(entry->d_namlen == strlen(entry->d_name));
  }
  closedir(directory);
  printf("entries %d links %d\n", count, links);

  struct dirent **parts;
  int found = scandir("tree", &parts, is_part, alphasort);
  for (int i = 0; i < found; i++) {
    printf("scandir %s\n", parts[i]->d_name);
    free(parts[i]);
  }
  free(parts);

  char *resolved = realpath("tree/link", NULL);
  assert(resolved != NULL);
  printf("realpath %s\n", basename(resolved));
  free(resolved);
  unlinkat(AT_FDCWD, "tree/link", 0);
  unlink("tree/part1");
  unlink("tree/part2");
  printf("rmdir %d\n", rmdir("tree"));
}

static void failures(void) {
  errno = 0;
  printf("open %d", open("absent/file", O_RDONLY));
  printf(" %d %s\n", errno == ENOENT, strerror(errno));
  printf("mkdir %d", mkdir("/", 0755));
  printf(" %s\n", errno == EISDIR || errno == EEXIST ? "exists" : strerror(errno));
}

static void readiness(void) {
  int ends[2], waiting = -1;
  pipe(ends);
  write(ends[1], "ready", 5);
  struct pollfd watched = {.fd = ends[0], .events = POLLIN};
  printf("poll %d %d\n", poll(&watched, 1, 1000), watched.revents & POLLIN);
  printf("ioctl %d", ioctl(ends[0], FIONREAD, &waiting));
  printf(" %d\n", waiting);

  fd_set readable;
  FD_ZERO(&readable);
  FD_SET(ends[0], &readable);
  struct timeval timeout = {1, 0};
  printf("select %d", select(ends[0] + 1, &readable, NULL, NULL, &timeout));
  printf(" %d %d\n", FD_ISSET(ends[0], &readable) != 0, FD_ISSET(ends[1], &readable) != 0);
}

int main(void) {
  char buffer[32];
  printf("%d %s\n", format(buffer, sizeof buffer, "%s-%d-%.1Lf", "v", 7, 2.5L), buffer);
  streams("streams.txt");
  descriptors("descriptors.txt");
  directories();
  failures();
  readiness();
  remove("streams.txt");
  remove("descriptors.txt");
  fprintf(stderr, "stderr %d\n", fileno(stderr));
  return 0;
}
