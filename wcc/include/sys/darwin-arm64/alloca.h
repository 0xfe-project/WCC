#ifndef _WCC_DARWIN_ALLOCA_H
#define _WCC_DARWIN_ALLOCA_H

#include <stddef.h>
#define alloca(size) __builtin_alloca(size)

#endif
