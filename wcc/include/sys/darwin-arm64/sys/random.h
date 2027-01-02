#ifndef _WCC_DARWIN_SYS_RANDOM_H
#define _WCC_DARWIN_SYS_RANDOM_H

#include <stddef.h>

int getentropy(void *buf, size_t size);

#endif
