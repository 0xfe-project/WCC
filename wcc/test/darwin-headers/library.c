#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <ftw.h>
#include <glob.h>
#include <grp.h>
#include <langinfo.h>
#include <pwd.h>
#include <regex.h>
#include <search.h>
#include <semaphore.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/sem.h>
#include <sys/shm.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/times.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <syslog.h>
#include <unistd.h>
#include <utime.h>
#include <wordexp.h>

static void require(int condition, const char *what) {
  if (condition) return;
  printf("%s: %s\n", what, strerror(errno));
  exit(1);
}

static int files_seen, directories_seen, deepest;
static long bytes_seen;

static int count_entry(const char *path, const struct stat *info, int kind, struct FTW *place) {
  (void)path;
  files_seen += kind == FTW_F;
  directories_seen += kind == FTW_DP;
  if (kind == FTW_F) bytes_seen += info->st_size;
  if (place->level > deepest) deepest = place->level;
  return 0;
}

static int remove_entry(const char *path, const struct stat *info, int kind, struct FTW *place) {
  (void)info, (void)kind, (void)place;
  return remove(path);
}

static void walk_files(void) {
  char directory[] = "/tmp/wcc-library-XXXXXX";
  require(mkdtemp(directory) != NULL && chdir(directory) == 0, "mkdtemp");
  require(mkdir("inner", 0755) == 0, "mkdir");
  static const char *const names[] = {"one.c", "two.c", "three.h", "inner/four.c"};
  for (int i = 0; i < 4; i++) {
    FILE *file = fopen(names[i], "w");
    fprintf(file, "%*s", i + 1, "");
    fclose(file);
  }

  glob_t found;
  require(glob("*.c", 0, NULL, &found) == 0, "glob");
  require(glob("*/*.c", GLOB_APPEND, NULL, &found) == 0, "glob");
  for (size_t i = 0; i < found.gl_pathc; i++) printf("glob %s\n", found.gl_pathv[i]);
  globfree(&found);
  printf("glob nothing %d\n", glob("*.none", GLOB_NOSORT, NULL, &found) == GLOB_NOMATCH);
  require(glob("{one,three}.*", GLOB_BRACE, NULL, &found) == 0, "GLOB_BRACE");
  printf("glob braces %d %d %s\n", (int)found.gl_pathc, found.gl_matchc, found.gl_pathv[1]);
  globfree(&found);

  require(nftw(".", count_entry, 8, FTW_PHYS | FTW_DEPTH) == 0, "nftw");
  printf("walked %d files %d directories %ld bytes depth %d\n", files_seen, directories_seen, bytes_seen, deepest);

  struct utimbuf times = {.actime = 1000000, .modtime = 2000000};
  struct stat info;
  require(utime("one.c", &times) == 0 && stat("one.c", &info) == 0, "utime");
  printf("times %ld %ld\n", (long)info.st_atime, (long)info.st_mtime);

  struct statvfs volume;
  require(statvfs(".", &volume) == 0, "statvfs");
  printf("volume %lu %d read only %d\n", volume.f_namemax, volume.f_blocks >= volume.f_bfree, (volume.f_flag & ST_RDONLY) != 0);

  key_t key = ftok("one.c", 'w');
  printf("key %d %d\n", key != -1, key == ftok("one.c", 'w'));
  require(chdir("/") == 0 && nftw(directory, remove_entry, 8, FTW_PHYS | FTW_DEPTH) == 0, "remove");
}

static void match_text(void) {
  printf("fnmatch %d %d %d %d\n", fnmatch("*.[ch]", "a.c", 0), fnmatch("*.[ch]", "a.o", 0), fnmatch("*", "a/b", FNM_PATHNAME),
         fnmatch("A*", "abc", FNM_CASEFOLD));
  regex_t regex;
  regmatch_t groups[3];
  require(regcomp(&regex, "([a-z]+)=([0-9]*)", REG_EXTENDED | REG_ICASE) == 0, "regcomp");
  printf("groups %d\n", (int)regex.re_nsub);
  int status = regexec(&regex, "set Width=120;", 3, groups, 0);
  for (int i = 0; i < 3; i++) printf("match %d %lld-%lld\n", status, groups[i].rm_so, groups[i].rm_eo);
  char message[64];
  status = regexec(&regex, "nothing", 0, NULL, REG_NOTBOL);
  regerror(status, &regex, message, sizeof message);
  printf("no match %d %s\n", status == REG_NOMATCH, message);
  regfree(&regex);
  printf("bad %d %d\n", regcomp(&regex, "(a", REG_EXTENDED) == REG_EPAREN, regcomp(&regex, "a[", 0) == REG_EBRACK);

  wordexp_t words;
  setenv("WCC_WORD", "value", 1);
  require(wordexp("a '$WCC_WORD b' $WCC_WORD", &words, WRDE_NOCMD) == 0, "wordexp");
  for (size_t i = 0; i < words.we_wordc; i++) printf("word %s\n", words.we_wordv[i]);
  wordfree(&words);
  printf("day %s month %s radix %s\n", nl_langinfo(DAY_1), nl_langinfo(ABMON_12), nl_langinfo(RADIXCHAR));
}

static int compare_text(const void *a, const void *b) { return strcmp(a, b); }
static int compare_numbers(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }
static void show_node(const void *node, VISIT visit, int depth) {
  if (visit == postorder || visit == leaf) printf("node %s at %d\n", *(char *const *)node, depth);
}

static void search_memory(void) {
  void *root = NULL;
  static char *const keys[] = {"pear", "apple", "quince", "fig"};
  for (int i = 0; i < 4; i++) tsearch(keys[i], &root, compare_text);
  printf("found %s missing %d\n", *(char **)tfind("fig", &root, compare_text), tfind("plum", &root, compare_text) == NULL);
  tdelete("pear", &root, compare_text);
  twalk(root, show_node);
  require(hcreate(16) != 0, "hcreate");
  hsearch((ENTRY){.key = strdup("three"), .data = (void *)3}, ENTER);
  ENTRY *entry = hsearch((ENTRY){.key = "three"}, FIND);
  printf("hash %s %ld %d\n", entry->key, (long)entry->data, hsearch((ENTRY){.key = "four"}, FIND) == NULL);
  int numbers[8] = {5, 3}, wanted = 9;
  size_t count = 2;
  lsearch(&wanted, numbers, &count, sizeof *numbers, compare_numbers);
  printf("linear %d %d\n", (int)count, *(int *)lfind(&wanted, numbers, &count, sizeof *numbers, compare_numbers));
}

static void name_the_system(void) {
  struct passwd *user = getpwuid(0), entry, *result;
  printf("user %s %d %d %s %s\n", user->pw_name, (int)user->pw_uid, (int)user->pw_gid, user->pw_dir, user->pw_shell);
  char buf[4096];
  require(getpwnam_r("daemon", &entry, buf, sizeof buf, &result) == 0 && result == &entry, "getpwnam_r");
  printf("user %s %d %s\n", entry.pw_name, (int)entry.pw_uid, entry.pw_gecos);
  struct group *group = getgrnam("wheel");
  printf("group %s %d %s\n", group->gr_name, (int)group->gr_gid, group->gr_mem[0]);
  struct utsname name;
  require(uname(&name) == 0, "uname");
  printf("system %s %s %s\n", name.sysname, name.release, name.machine);
  struct tms spent;
  printf("times %d\n", times(&spent) != (clock_t)-1 && spent.tms_cutime < 100);
  unsigned char random[16] = {0}, zeros[16] = {0};
  printf("random %d %d\n", getentropy(random, sizeof random), memcmp(random, zeros, sizeof zeros) != 0);
  openlog("wcc", LOG_PID | LOG_NDELAY, LOG_USER);
  setlogmask(LOG_UPTO(LOG_ERR));
  printf("log mask %x %x %x\n", setlogmask(LOG_MASK(LOG_INFO)), LOG_PRI(LOG_MAIL | LOG_ERR), LOG_FAC(LOG_MAIL | LOG_ERR));
  closelog();
}

static void share_between_processes(void) {
  extern char **environ;
  int output[2];
  require(pipe(output) == 0, "pipe");
  posix_spawn_file_actions_t actions;
  posix_spawnattr_t attributes;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_adddup2(&actions, output[1], STDOUT_FILENO);
  posix_spawn_file_actions_addclose(&actions, output[0]);
  posix_spawnattr_init(&attributes);
  posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
  posix_spawnattr_setpgroup(&attributes, 0);
  pid_t child;
  char *arguments[] = {"sh", "-c", "echo spawned; exit 6", NULL};
  require(posix_spawnp(&child, "sh", &actions, &attributes, arguments, environ) == 0, "posix_spawnp");
  printf("group %d\n", getpgid(child) == child);
  posix_spawn_file_actions_destroy(&actions);
  posix_spawnattr_destroy(&attributes);
  close(output[1]);
  char text[32] = {0};
  require(read(output[0], text, sizeof text - 1) > 0, "read");
  int status;
  waitpid(child, &status, 0);
  printf("%sexit %d\n", text, WEXITSTATUS(status));

  int memory = shmget(IPC_PRIVATE, 4096, IPC_CREAT | SHM_R | SHM_W);
  int semaphores = semget(IPC_PRIVATE, 2, IPC_CREAT | SEM_A | SEM_R);
  require(memory >= 0 && semaphores >= 0, "shmget");
  int *shared = shmat(memory, NULL, 0);
  require(semctl(semaphores, 1, SETVAL, (union semun){.val = 0}) == 0, "semctl");
  char semaphore_name[32];
  snprintf(semaphore_name, sizeof semaphore_name, "/wcc-%d", (int)getpid());
  sem_t *named = sem_open(semaphore_name, O_CREAT | O_EXCL, 0600, 0);
  require(named != SEM_FAILED, "sem_open");
  sem_unlink(semaphore_name);
  fflush(stdout);
  child = fork();
  if (child == 0) {
    *shared = 42;
    semop(semaphores, &(struct sembuf){.sem_num = 1, .sem_op = 1}, 1);
    sem_post(named);
    _exit(0);
  }
  semop(semaphores, &(struct sembuf){.sem_num = 1, .sem_op = -1}, 1);
  sem_wait(named);
  waitpid(child, &status, 0);
  printf("again %d\n", sem_trywait(named) == -1 && errno == EAGAIN);
  struct shmid_ds segment;
  require(shmctl(memory, IPC_STAT, &segment) == 0, "IPC_STAT");
  printf("shared %d size %d attached %d mode %o mine %d\n", *shared, (int)segment.shm_segsz, segment.shm_nattch,
         segment.shm_perm.mode & 0777, segment.shm_cpid == getpid());
  struct semid_ds set;
  require(semctl(semaphores, 0, IPC_STAT, (union semun){.buf = &set}) == 0, "IPC_STAT");
  printf("semaphores %d\n", set.sem_nsems);
  shmdt(shared);
  shmctl(memory, IPC_RMID, NULL);
  semctl(semaphores, 0, IPC_RMID);
  sem_close(named);
}

int main(void) {
  walk_files();
  match_text();
  search_memory();
  name_the_system();
  share_between_processes();
  return 0;
}
