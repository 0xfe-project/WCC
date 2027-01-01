#ifndef _WCC_DARWIN_NETINET_IN_H
#define _WCC_DARWIN_NETINET_IN_H

#include <stdint.h>
#include <sys/socket.h>
#include <machine/endian.h>

typedef uint32_t in_addr_t;
typedef uint16_t in_port_t;

#define IPPROTO_IP       0
#define IPPROTO_HOPOPTS  0
#define IPPROTO_ICMP     1
#define IPPROTO_IGMP     2
#define IPPROTO_IPV4     4
#define IPPROTO_IPIP     IPPROTO_IPV4
#define IPPROTO_TCP      6
#define IPPROTO_EGP      8
#define IPPROTO_PUP      12
#define IPPROTO_UDP      17
#define IPPROTO_IDP      22
#define IPPROTO_IPV6     41
#define IPPROTO_ROUTING  43
#define IPPROTO_FRAGMENT 44
#define IPPROTO_RSVP     46
#define IPPROTO_GRE      47
#define IPPROTO_ESP      50
#define IPPROTO_AH       51
#define IPPROTO_ICMPV6   58
#define IPPROTO_NONE     59
#define IPPROTO_DSTOPTS  60
#define IPPROTO_ENCAP    98
#define IPPROTO_PIM      103
#define IPPROTO_SCTP     132
#define IPPROTO_RAW      255
#define IPPROTO_MAX      256

#define IPPORT_RESERVED     1024
#define IPPORT_USERRESERVED 5000

struct in_addr {
  in_addr_t s_addr;
};

struct sockaddr_in {
  uint8_t sin_len;
  sa_family_t sin_family;
  in_port_t sin_port;
  struct in_addr sin_addr;
  char sin_zero[8];
};

#define INET_ADDRSTRLEN 16

#define INADDR_ANY             ((uint32_t)0x00000000)
#define INADDR_LOOPBACK        ((uint32_t)0x7f000001)
#define INADDR_BROADCAST       ((uint32_t)0xffffffff)
#define INADDR_NONE            0xffffffff
#define INADDR_UNSPEC_GROUP    ((uint32_t)0xe0000000)
#define INADDR_ALLHOSTS_GROUP  ((uint32_t)0xe0000001)
#define INADDR_ALLRTRS_GROUP   ((uint32_t)0xe0000002)
#define INADDR_MAX_LOCAL_GROUP ((uint32_t)0xe00000ff)
#define IN_LOOPBACKNET         127

#define IN_CLASSA_NET    0xff000000
#define IN_CLASSA_NSHIFT 24
#define IN_CLASSA_HOST   0x00ffffff
#define IN_CLASSB_NET    0xffff0000
#define IN_CLASSB_NSHIFT 16
#define IN_CLASSB_HOST   0x0000ffff
#define IN_CLASSC_NET    0xffffff00
#define IN_CLASSC_NSHIFT 8
#define IN_CLASSC_HOST   0x000000ff

#define IN_CLASSA(address)    ((uint32_t)(address) >> 31 == 0)
#define IN_CLASSB(address)    ((uint32_t)(address) >> 30 == 2)
#define IN_CLASSC(address)    ((uint32_t)(address) >> 29 == 6)
#define IN_CLASSD(address)    ((uint32_t)(address) >> 28 == 14)
#define IN_MULTICAST(address) IN_CLASSD(address)
#define IN_LOOPBACK(address)  ((uint32_t)(address) >> 24 == IN_LOOPBACKNET)

#define IP_OPTIONS                1
#define IP_HDRINCL                2
#define IP_TOS                    3
#define IP_TTL                    4
#define IP_RECVOPTS               5
#define IP_RECVRETOPTS            6
#define IP_RECVDSTADDR            7
#define IP_RETOPTS                8
#define IP_MULTICAST_IF           9
#define IP_MULTICAST_TTL          10
#define IP_MULTICAST_LOOP         11
#define IP_ADD_MEMBERSHIP         12
#define IP_DROP_MEMBERSHIP        13
#define IP_PORTRANGE              19
#define IP_RECVIF                 20
#define IP_RECVTTL                24
#define IP_BOUND_IF               25
#define IP_PKTINFO                26
#define IP_RECVPKTINFO            IP_PKTINFO
#define IP_RECVTOS                27
#define IP_DONTFRAG               28
#define IP_MULTICAST_IFINDEX      66
#define IP_ADD_SOURCE_MEMBERSHIP  70
#define IP_DROP_SOURCE_MEMBERSHIP 71
#define IP_BLOCK_SOURCE           72
#define IP_UNBLOCK_SOURCE         73
#define IP_DEFAULT_MULTICAST_TTL  1
#define IP_DEFAULT_MULTICAST_LOOP 1
#define IP_MAX_MEMBERSHIPS        4095

#define MCAST_JOIN_GROUP         80
#define MCAST_LEAVE_GROUP        81
#define MCAST_JOIN_SOURCE_GROUP  82
#define MCAST_LEAVE_SOURCE_GROUP 83
#define MCAST_BLOCK_SOURCE       84
#define MCAST_UNBLOCK_SOURCE     85

struct ip_mreq {
  struct in_addr imr_multiaddr;
  struct in_addr imr_interface;
};

struct ip_mreqn {
  struct in_addr imr_multiaddr;
  struct in_addr imr_address;
  int imr_ifindex;
};

struct ip_mreq_source {
  struct in_addr imr_multiaddr;
  struct in_addr imr_sourceaddr;
  struct in_addr imr_interface;
};

struct in_pktinfo {
  unsigned int ipi_ifindex;
  struct in_addr ipi_spec_dst;
  struct in_addr ipi_addr;
};

#pragma pack(push, 4)
struct group_req {
  uint32_t gr_interface;
  struct sockaddr_storage gr_group;
};

struct group_source_req {
  uint32_t gsr_interface;
  struct sockaddr_storage gsr_group;
  struct sockaddr_storage gsr_source;
};
#pragma pack(pop)

typedef struct in6_addr {
  union {
    uint8_t __u6_addr8[16];
    uint16_t __u6_addr16[8];
    uint32_t __u6_addr32[4];
  } __u6_addr;
} in6_addr_t;

#define s6_addr __u6_addr.__u6_addr8

struct sockaddr_in6 {
  uint8_t sin6_len;
  sa_family_t sin6_family;
  in_port_t sin6_port;
  uint32_t sin6_flowinfo;
  struct in6_addr sin6_addr;
  uint32_t sin6_scope_id;
};

#define SIN6_LEN
#define INET6_ADDRSTRLEN 46

#define IN6ADDR_ANY_INIT      {{{0}}}
#define IN6ADDR_LOOPBACK_INIT {{{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1}}}

extern const struct in6_addr in6addr_any;
extern const struct in6_addr in6addr_loopback;
extern const struct in6_addr in6addr_nodelocal_allnodes;
extern const struct in6_addr in6addr_linklocal_allnodes;
extern const struct in6_addr in6addr_linklocal_allrouters;

#define _WCC_IN6_WORD(address, index) ((address)->__u6_addr.__u6_addr32[index])
#define _WCC_IN6_STARTS_WITH_ZEROS(address) \
  (_WCC_IN6_WORD(address, 0) == 0 && _WCC_IN6_WORD(address, 1) == 0)
#define _WCC_IN6_MULTICAST_SCOPE_IS(address, scope) \
  (IN6_IS_ADDR_MULTICAST(address) && ((address)->s6_addr[1] & 0x0f) == (scope))
#define _WCC_IN6_MULTICAST_PREFIX_IS_UNICAST(address) (((address)->s6_addr[1] & 0xf0) == 0x30)

#define IN6_ARE_ADDR_EQUAL(a, b) \
  (_WCC_IN6_WORD(a, 0) == _WCC_IN6_WORD(b, 0) && _WCC_IN6_WORD(a, 1) == _WCC_IN6_WORD(b, 1) \
   && _WCC_IN6_WORD(a, 2) == _WCC_IN6_WORD(b, 2) && _WCC_IN6_WORD(a, 3) == _WCC_IN6_WORD(b, 3))
#define IN6_IS_ADDR_UNSPECIFIED(address) \
  (_WCC_IN6_STARTS_WITH_ZEROS(address) && _WCC_IN6_WORD(address, 2) == 0 && _WCC_IN6_WORD(address, 3) == 0)
#define IN6_IS_ADDR_LOOPBACK(address) \
  (_WCC_IN6_STARTS_WITH_ZEROS(address) && _WCC_IN6_WORD(address, 2) == 0 \
   && _WCC_IN6_WORD(address, 3) == ntohl(1))
#define IN6_IS_ADDR_V4COMPAT(address) \
  (_WCC_IN6_STARTS_WITH_ZEROS(address) && _WCC_IN6_WORD(address, 2) == 0 \
   && _WCC_IN6_WORD(address, 3) != 0 && _WCC_IN6_WORD(address, 3) != ntohl(1))
#define IN6_IS_ADDR_V4MAPPED(address) \
  (_WCC_IN6_STARTS_WITH_ZEROS(address) && _WCC_IN6_WORD(address, 2) == ntohl(0x0000ffff))
#define IN6_IS_ADDR_MULTICAST(address) ((address)->s6_addr[0] == 0xff)
#define IN6_IS_ADDR_LINKLOCAL(address) \
  ((address)->s6_addr[0] == 0xfe && ((address)->s6_addr[1] & 0xc0) == 0x80)
#define IN6_IS_ADDR_SITELOCAL(address) \
  ((address)->s6_addr[0] == 0xfe && ((address)->s6_addr[1] & 0xc0) == 0xc0)
#define IN6_IS_ADDR_UNIQUE_LOCAL(address) (((address)->s6_addr[0] & 0xfe) == 0xfc)
#define IN6_IS_ADDR_MC_NODELOCAL(address) _WCC_IN6_MULTICAST_SCOPE_IS(address, 0x1)
#define IN6_IS_ADDR_MC_LINKLOCAL(address) \
  (_WCC_IN6_MULTICAST_SCOPE_IS(address, 0x2) && !_WCC_IN6_MULTICAST_PREFIX_IS_UNICAST(address))
#define IN6_IS_ADDR_MC_SITELOCAL(address) _WCC_IN6_MULTICAST_SCOPE_IS(address, 0x5)
#define IN6_IS_ADDR_MC_ORGLOCAL(address)  _WCC_IN6_MULTICAST_SCOPE_IS(address, 0x8)
#define IN6_IS_ADDR_MC_GLOBAL(address)    _WCC_IN6_MULTICAST_SCOPE_IS(address, 0xe)

#define IPV6_UNICAST_HOPS   4
#define IPV6_MULTICAST_IF   9
#define IPV6_MULTICAST_HOPS 10
#define IPV6_MULTICAST_LOOP 11
#define IPV6_JOIN_GROUP     12
#define IPV6_LEAVE_GROUP    13
#define IPV6_PORTRANGE      14
#define IPV6_CHECKSUM       26
#define IPV6_V6ONLY         27
#define IPV6_BINDV6ONLY     IPV6_V6ONLY
#define IPV6_RECVTCLASS     35
#define IPV6_TCLASS         36
#define IPV6_BOUND_IF       125

#if defined(__APPLE_USE_RFC_3542)
#define IPV6_RECVHOPLIMIT 37
#define IPV6_RECVRTHDR    38
#define IPV6_RECVHOPOPTS  39
#define IPV6_RECVDSTOPTS  40
#define IPV6_USE_MIN_MTU  42
#define IPV6_RECVPATHMTU  43
#define IPV6_PATHMTU      44
#define IPV6_PKTINFO      46
#define IPV6_HOPLIMIT     47
#define IPV6_NEXTHOP      48
#define IPV6_HOPOPTS      49
#define IPV6_DSTOPTS      50
#define IPV6_RTHDR        51
#define IPV6_RTHDRDSTOPTS 57
#define IPV6_RECVPKTINFO  61
#define IPV6_DONTFRAG     62
#endif

struct ipv6_mreq {
  struct in6_addr ipv6mr_multiaddr;
  unsigned int ipv6mr_interface;
};

struct in6_pktinfo {
  struct in6_addr ipi6_addr;
  unsigned int ipi6_ifindex;
};

struct ip6_mtuinfo {
  struct sockaddr_in6 ip6m_addr;
  uint32_t ip6m_mtu;
};

int bindresvport(int fd, struct sockaddr_in *address);
int bindresvport_sa(int fd, struct sockaddr *address);

#endif
