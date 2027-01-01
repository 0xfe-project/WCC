#ifndef _WCC_DARWIN_MACH_O_GETSECT_H
#define _WCC_DARWIN_MACH_O_GETSECT_H

#include <mach-o/loader.h>

uint8_t *getsectiondata(const struct mach_header_64 *header, const char *segment, const char *section,
                        unsigned long *size);
uint8_t *getsegmentdata(const struct mach_header_64 *header, const char *segment, unsigned long *size);

#endif
