#ifndef _WCC_DARWIN_MACH_O_DYLD_H
#define _WCC_DARWIN_MACH_O_DYLD_H

#include <stdint.h>
#include <mach-o/loader.h>

uint32_t _dyld_image_count(void);
const struct mach_header *_dyld_get_image_header(uint32_t index);
intptr_t _dyld_get_image_vmaddr_slide(uint32_t index);
const char *_dyld_get_image_name(uint32_t index);
int _NSGetExecutablePath(char *buf, uint32_t *size);

#endif
