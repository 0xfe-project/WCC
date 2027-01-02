#ifndef _WCC_DARWIN_MACH_O_LDSYMS_H
#define _WCC_DARWIN_MACH_O_LDSYMS_H

#include <mach-o/loader.h>

extern const struct mach_header_64 _mh_execute_header;
extern const struct mach_header_64 _mh_dylib_header;
extern const struct mach_header_64 _mh_bundle_header;

#endif
