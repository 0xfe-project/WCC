#ifndef _WCC_DARWIN_REGEX_H
#define _WCC_DARWIN_REGEX_H

#include <sys/types.h>

typedef off_t regoff_t;

typedef struct {
  int re_magic;
  size_t re_nsub;
  const char *re_endp;
  struct re_guts *re_g;
} regex_t;

typedef struct {
  regoff_t rm_so;
  regoff_t rm_eo;
} regmatch_t;

#define REG_BASIC    0000
#define REG_EXTENDED 0001
#define REG_ICASE    0002
#define REG_NOSUB    0004
#define REG_NEWLINE  0010
#define REG_NOSPEC   0020
#define REG_LITERAL  REG_NOSPEC
#define REG_PEND     0040
#define REG_MINIMAL  0100
#define REG_UNGREEDY REG_MINIMAL
#define REG_ENHANCED 0400

#define REG_NOTBOL   00001
#define REG_NOTEOL   00002
#define REG_STARTEND 00004

#define REG_ENOSYS   (-1)
#define REG_NOMATCH  1
#define REG_BADPAT   2
#define REG_ECOLLATE 3
#define REG_ECTYPE   4
#define REG_EESCAPE  5
#define REG_ESUBREG  6
#define REG_EBRACK   7
#define REG_EPAREN   8
#define REG_EBRACE   9
#define REG_BADBR    10
#define REG_ERANGE   11
#define REG_ESPACE   12
#define REG_BADRPT   13
#define REG_EMPTY    14
#define REG_ASSERT   15
#define REG_INVARG   16
#define REG_ILLSEQ   17

int regcomp(regex_t *restrict regex, const char *restrict pattern, int flags);
int regexec(const regex_t *restrict regex, const char *restrict text, size_t count,
            regmatch_t matches[restrict], int flags);
size_t regerror(int error, const regex_t *restrict regex, char *restrict buf, size_t size);
void regfree(regex_t *regex);

#endif
