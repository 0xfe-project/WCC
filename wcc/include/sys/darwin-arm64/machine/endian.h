#ifndef _WCC_DARWIN_MACHINE_ENDIAN_H
#define _WCC_DARWIN_MACHINE_ENDIAN_H

#define LITTLE_ENDIAN 1234
#define BIG_ENDIAN    4321
#define PDP_ENDIAN    3412
#define BYTE_ORDER    LITTLE_ENDIAN

#define htons(x)  __builtin_bswap16(x)
#define ntohs(x)  __builtin_bswap16(x)
#define htonl(x)  __builtin_bswap32(x)
#define ntohl(x)  __builtin_bswap32(x)
#define htonll(x) __builtin_bswap64(x)
#define ntohll(x) __builtin_bswap64(x)

#endif
