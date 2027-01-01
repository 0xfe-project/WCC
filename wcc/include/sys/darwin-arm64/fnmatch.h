#ifndef _WCC_DARWIN_FNMATCH_H
#define _WCC_DARWIN_FNMATCH_H

#define FNM_NOMATCH     1
#define FNM_NOSYS       (-1)
#define FNM_NOESCAPE    0x01
#define FNM_PATHNAME    0x02
#define FNM_FILE_NAME   FNM_PATHNAME
#define FNM_PERIOD      0x04
#define FNM_LEADING_DIR 0x08
#define FNM_CASEFOLD    0x10

int fnmatch(const char *pattern, const char *text, int flags);

#endif
