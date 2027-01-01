#ifndef _WCC_DARWIN_ARPA_INET_H
#define _WCC_DARWIN_ARPA_INET_H

#include <netinet/in.h>

in_addr_t inet_addr(const char *text);
in_addr_t inet_network(const char *text);
char *inet_ntoa(struct in_addr address);
int inet_aton(const char *text, struct in_addr *address);
const char *inet_ntop(int family, const void *address, char *buf, socklen_t size);
int inet_pton(int family, const char *text, void *address);
in_addr_t inet_lnaof(struct in_addr address);
in_addr_t inet_netof(struct in_addr address);
struct in_addr inet_makeaddr(in_addr_t network, in_addr_t local);

#endif
