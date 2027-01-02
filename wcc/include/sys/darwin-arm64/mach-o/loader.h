#ifndef _WCC_DARWIN_MACH_O_LOADER_H
#define _WCC_DARWIN_MACH_O_LOADER_H

#include <stdint.h>

#define MH_MAGIC    0xfeedface
#define MH_MAGIC_64 0xfeedfacf

struct mach_header {
  uint32_t magic;
  int32_t cputype;
  int32_t cpusubtype;
  uint32_t filetype;
  uint32_t ncmds;
  uint32_t sizeofcmds;
  uint32_t flags;
};

struct mach_header_64 {
  uint32_t magic;
  int32_t cputype;
  int32_t cpusubtype;
  uint32_t filetype;
  uint32_t ncmds;
  uint32_t sizeofcmds;
  uint32_t flags;
  uint32_t reserved;
};

#endif
