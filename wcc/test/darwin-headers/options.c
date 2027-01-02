#include <getopt.h>
#include <stdio.h>
#include <string.h>

static int verbose;

static const struct option long_options[] = {
    {"help", no_argument, NULL, 'h'},
    {"output", required_argument, NULL, 'o'},
    {"color", optional_argument, NULL, 'c'},
    {"verbose", no_argument, &verbose, 1},
    {"quiet", no_argument, &verbose, -1},
    {NULL, 0, NULL, 0},
};

typedef int (*Parser)(int, char **, int *);

static int parse_short(int argc, char **argv, int *index) {
  (void)index;
  return getopt(argc, argv, ":ho:c::");
}
static int parse_long(int argc, char **argv, int *index) {
  return getopt_long(argc, argv, ":ho:c::", long_options, index);
}
static int parse_long_only(int argc, char **argv, int *index) {
  return getopt_long_only(argc, argv, ":ho:c::", long_options, index);
}

static void parse(const char *name, Parser next, const char *line) {
  char words[128], *argv[16] = {"options"};
  int argc = 1, option, index = -1;
  strcpy(words, line);
  for (char *word = strtok(words, " "); word; word = strtok(NULL, " ")) argv[argc++] = word;
  argv[argc] = NULL;
  verbose = 0;
  optarg = NULL;
  optind = optreset = 1;
  printf("%s [%s]:", name, line);
  while ((option = next(argc, argv, &index)) != -1) {
    printf(" %d(%s", option, optarg ? optarg : "");
    if (option == '?' || option == ':') printf(" bad %d", optopt);
    printf(")@%d", index);
    index = -1;
    optarg = NULL;
  }
  printf(" verbose %d rest", verbose);
  for (int i = optind; i < argc; i++) printf(" %s", argv[i]);
  printf("\n");
}

int main(void) {
  static const char *const short_lines[] = {"", "-h a b", "-ofile -hh x", "-o file -- -h", "-o", "-x -h", "-c -cred y", "a -h", "- -h"};
  static const char *const long_lines[] = {
      "--help", "--output=f --output g h", "--color --color=red blue", "--verbose", "--quiet --verbose", "--out f", "--nothing",
      "--output", "--help=no", "a --help b -o f", "-h -- --help", "--c", "--verb --hel"};
  opterr = 0;
  for (int i = 0; i < (int)(sizeof short_lines / sizeof *short_lines); i++) {
    parse("getopt", parse_short, short_lines[i]);
    parse("getopt_long", parse_long, short_lines[i]);
  }
  for (int i = 0; i < (int)(sizeof long_lines / sizeof *long_lines); i++) {
    parse("getopt_long", parse_long, long_lines[i]);
    parse("getopt_long_only", parse_long_only, long_lines[i]);
  }
  parse("getopt_long_only", parse_long_only, "-help -output f -color=x -hh");
  return 0;
}
