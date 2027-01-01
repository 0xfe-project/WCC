#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static void require(int condition, const char *what) {
  if (condition) return;
  printf("%s: %s\n", what, strerror(errno));
  exit(1);
}

static void *echo_until_closed(void *listener) {
  int fd = accept(*(int *)listener, NULL, NULL);
  char buf[64];
  ssize_t count;
  while ((count = recv(fd, buf, sizeof buf, 0)) > 0)
    send(fd, buf, count, 0);
  close(fd);
  return NULL;
}

static void echo_over_loopback(void) {
  int listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  int on = 1;
  require(setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on) == 0, "SO_REUSEADDR");
  struct sockaddr_in address = {.sin_family = AF_INET};
  address.sin_len = sizeof address;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  require(bind(listener, (struct sockaddr *)&address, sizeof address) == 0, "bind");
  require(listen(listener, SOMAXCONN) == 0, "listen");
  socklen_t size = sizeof address;
  require(getsockname(listener, (struct sockaddr *)&address, &size) == 0, "getsockname");
  printf("bound family %d size %d len %d port given %d\n", address.sin_family, (int)size, address.sin_len,
         ntohs(address.sin_port) != 0);

  pthread_t server;
  pthread_create(&server, NULL, echo_until_closed, &listener);

  char service[NI_MAXSERV], host[NI_MAXHOST];
  snprintf(service, sizeof service, "%d", ntohs(address.sin_port));
  struct addrinfo hints = {.ai_flags = AI_NUMERICHOST | AI_NUMERICSERV, .ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM};
  struct addrinfo *found;
  require(getaddrinfo("127.0.0.1", service, &hints, &found) == 0, "getaddrinfo");
  printf("found family %d type %d protocol %d size %d next %d\n", found->ai_family, found->ai_socktype,
         found->ai_protocol, (int)found->ai_addrlen, found->ai_next != NULL);
  require(getnameinfo(found->ai_addr, found->ai_addrlen, host, sizeof host, NULL, 0, NI_NUMERICHOST) == 0, "getnameinfo");
  printf("host %s\n", host);

  int client = socket(found->ai_family, found->ai_socktype, found->ai_protocol);
  require(connect(client, found->ai_addr, found->ai_addrlen) == 0, "connect");
  freeaddrinfo(found);
  require(setsockopt(client, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on) == 0, "TCP_NODELAY");
  struct linger linger = {.l_onoff = 1, .l_linger = 3}, lingering;
  size = sizeof lingering;
  setsockopt(client, SOL_SOCKET, SO_LINGER_SEC, &linger, sizeof linger);
  getsockopt(client, SOL_SOCKET, SO_LINGER_SEC, &lingering, &size);
  printf("linger %d %d\n", lingering.l_onoff, lingering.l_linger);

  struct tcp_connection_info info;
  size = sizeof info;
  require(getsockopt(client, IPPROTO_TCP, TCP_CONNECTION_INFO, &info, &size) == 0, "TCP_CONNECTION_INFO");
  printf("info size %d state %d\n", (int)size, info.tcpi_state);

  struct pollfd waiting = {.fd = client, .events = POLLIN};
  printf("idle poll %d\n", poll(&waiting, 1, 0));
  require(send(client, "over poll", 9, 0) == 9, "send");
  int ready = poll(&waiting, 1, 5000);
  printf("poll %d in %d\n", ready, (waiting.revents & POLLIN) != 0);
  char buf[64] = {0};
  printf("received %d %s\n", (int)recv(client, buf, sizeof buf, MSG_PEEK), buf);
  recv(client, buf, sizeof buf, 0);

  fd_set readable;
  FD_ZERO(&readable);
  FD_SET(client, &readable);
  struct timeval nothing = {0}, patience = {.tv_sec = 5};
  printf("idle select %d set %d\n", select(client + 1, &readable, NULL, NULL, &nothing), FD_ISSET(client, &readable));
  send(client, "over select", 11, 0);
  FD_SET(client, &readable);
  ready = select(client + 1, &readable, NULL, NULL, &patience);
  printf("select %d set %d\n", ready, FD_ISSET(client, &readable) != 0);
  memset(buf, 0, sizeof buf);
  require(recv(client, buf, sizeof buf, 0) == 11, "recv");
  printf("received %s\n", buf);

  shutdown(client, SHUT_WR);
  printf("end %d\n", (int)recv(client, buf, sizeof buf, 0));
  pthread_join(server, NULL);
  close(client);
  close(listener);
}

static void pass_descriptors(void) {
  int pair[2], pipes[2];
  require(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0, "socketpair");
  require(pipe(pipes) == 0, "pipe");
  int level = 7;
  _Alignas(struct cmsghdr) char control[CMSG_SPACE(sizeof pipes) + CMSG_SPACE(sizeof level)];
  memset(control, 0, sizeof control);
  struct iovec parts[2] = {{.iov_base = "two ", .iov_len = 4}, {.iov_base = "pipes", .iov_len = 5}};
  struct msghdr message = {.msg_iov = parts, .msg_iovlen = 2, .msg_control = control, .msg_controllen = CMSG_SPACE(sizeof pipes)};
  struct cmsghdr *header = CMSG_FIRSTHDR(&message);
  header->cmsg_len = CMSG_LEN(sizeof pipes);
  header->cmsg_level = SOL_SOCKET;
  header->cmsg_type = SCM_RIGHTS;
  memcpy(CMSG_DATA(header), pipes, sizeof pipes);
  require(sendmsg(pair[0], &message, 0) == 9, "sendmsg");

  char text[16] = {0};
  struct iovec whole = {.iov_base = text, .iov_len = sizeof text};
  memset(control, 0, sizeof control);
  message = (struct msghdr){.msg_iov = &whole, .msg_iovlen = 1, .msg_control = control, .msg_controllen = sizeof control};
  require(recvmsg(pair[1], &message, 0) == 9, "recvmsg");
  printf("message %s flags %d\n", text, message.msg_flags);
  for (header = CMSG_FIRSTHDR(&message); header; header = CMSG_NXTHDR(&message, header)) {
    int received[2];
    memcpy(received, CMSG_DATA(header), sizeof received);
    printf("rights %d count %d\n", header->cmsg_type == SCM_RIGHTS, (int)((header->cmsg_len - CMSG_LEN(0)) / sizeof(int)));
    require(write(received[1], "passed", 6) == 6, "write");
    memset(text, 0, sizeof text);
    require(read(pipes[0], text, sizeof text) == 6, "read");
    printf("read %s\n", text);
    close(received[0]);
    close(received[1]);
  }

  message.msg_controllen = CMSG_SPACE(1) + CMSG_SPACE(5);
  header = CMSG_FIRSTHDR(&message);
  header->cmsg_len = CMSG_LEN(1);
  struct cmsghdr *second = CMSG_NXTHDR(&message, header);
  printf("second at %d space %d\n", (int)((char *)second - control), (int)CMSG_SPACE(5));
  second->cmsg_len = CMSG_LEN(5);
  printf("third %d\n", CMSG_NXTHDR(&message, second) != NULL);
  message.msg_controllen = 4;
  printf("too small %d\n", CMSG_FIRSTHDR(&message) != NULL);
  close(pair[0]);
  close(pair[1]);
  close(pipes[0]);
  close(pipes[1]);
}

static void exchange_datagrams_by_path(void) {
  char directory[] = "/tmp/wcc-socket-XXXXXX";
  require(mkdtemp(directory) != NULL, "mkdtemp");
  struct sockaddr_un address = {.sun_family = AF_LOCAL};
  snprintf(address.sun_path, sizeof address.sun_path, "%s/s", directory);
  address.sun_len = SUN_LEN(&address);
  int receiver = socket(AF_UNIX, SOCK_DGRAM, 0), sender = socket(AF_UNIX, SOCK_DGRAM, 0);
  require(bind(receiver, (struct sockaddr *)&address, SUN_LEN(&address)) == 0, "bind path");
  require(sendto(sender, "datagram", 8, 0, (struct sockaddr *)&address, sizeof address) == 8, "sendto");
  int waiting = 0;
  require(ioctl(receiver, FIONREAD, &waiting) == 0, "FIONREAD");
  char text[32] = {0};
  struct sockaddr_storage from;
  socklen_t size = sizeof from;
  printf("datagram waiting %d size %d ", waiting > 0, (int)recvfrom(receiver, text, sizeof text, 0, (struct sockaddr *)&from, &size));
  printf("%s name size %d\n", text, address.sun_len);
  unlink(address.sun_path);
  rmdir(directory);
  close(receiver);
  close(sender);
}

static void classify(const char *text) {
  struct in6_addr address, copy;
  char back[INET6_ADDRSTRLEN];
  require(inet_pton(AF_INET6, text, &address) == 1, text);
  copy = address;
  printf("%s %s: %d%d%d%d%d%d%d%d %d%d%d%d%d %d%d\n", text, inet_ntop(AF_INET6, &address, back, sizeof back),
         !!IN6_IS_ADDR_UNSPECIFIED(&address), !!IN6_IS_ADDR_LOOPBACK(&address), !!IN6_IS_ADDR_V4COMPAT(&address),
         !!IN6_IS_ADDR_V4MAPPED(&address), !!IN6_IS_ADDR_MULTICAST(&address), !!IN6_IS_ADDR_LINKLOCAL(&address),
         !!IN6_IS_ADDR_SITELOCAL(&address), !!IN6_IS_ADDR_UNIQUE_LOCAL(&address),
         !!IN6_IS_ADDR_MC_NODELOCAL(&address), !!IN6_IS_ADDR_MC_LINKLOCAL(&address), !!IN6_IS_ADDR_MC_SITELOCAL(&address),
         !!IN6_IS_ADDR_MC_ORGLOCAL(&address), !!IN6_IS_ADDR_MC_GLOBAL(&address),
         !!IN6_ARE_ADDR_EQUAL(&address, &copy), !!IN6_ARE_ADDR_EQUAL(&address, &in6addr_loopback));
}

static void name_addresses(void) {
  static const char *const texts[] = {
      "::", "::1", "::2", "::1.2.3.4", "::ffff:1.2.3.4", "::fffe:1.2.3.4", "fe80::1", "fec0::1", "fc00::1", "fd00::1",
      "ff01::1", "ff02::1", "ff32::1", "ff05::1", "ff08::1", "ff0e::1", "ff12::1", "2001:db8::1", "1::", "0:1::", "::1:0:0"};
  for (int i = 0; i < (int)(sizeof texts / sizeof *texts); i++) classify(texts[i]);
  static const struct in6_addr any = IN6ADDR_ANY_INIT, loopback = IN6ADDR_LOOPBACK_INIT;
  printf("initialized %d %d\n", !!IN6_ARE_ADDR_EQUAL(&any, &in6addr_any), !!IN6_ARE_ADDR_EQUAL(&loopback, &in6addr_loopback));

  static const char *const dotted[] = {"10.1.2.3", "127.0.0.1", "172.16.0.1", "192.168.1.1", "224.0.0.1", "240.0.0.1", "255.255.255.255"};
  for (int i = 0; i < (int)(sizeof dotted / sizeof *dotted); i++) {
    struct in_addr address;
    inet_aton(dotted[i], &address);
    in_addr_t host = ntohl(address.s_addr);
    printf("%s %08x %d%d%d%d%d %08x %08x\n", inet_ntoa(address), host, !!IN_CLASSA(host), !!IN_CLASSB(host), !!IN_CLASSC(host),
           !!IN_CLASSD(host), !!IN_MULTICAST(host), inet_netof(address), inet_lnaof(address));
  }
  struct in_addr made = inet_makeaddr(10, 0x010203);
  printf("made %s none %d\n", inet_ntoa(made), inet_addr("nowhere") == INADDR_NONE);
  printf("order %04x %08x %016llx\n", htons(0x1234), htonl(0x12345678), (unsigned long long)htonll(0x123456789abcdef0ULL));
}

static struct sockaddr_in configured = {.sin_family = AF_INET, .sin_port = htons(80), .sin_addr = {htonl(INADDR_LOOPBACK)}};

static void use_constant_orders(void) {
  _Static_assert(ntohs(htons(0x1234)) == 0x1234 && ntohl(htonl(1)) == 1, "there and back");
  printf("configured %s %d\n", inet_ntoa(configured.sin_addr), ntohs(configured.sin_port));
  switch (configured.sin_port) {
  case htons(5): printf("rje\n"); break;
  case htons(80): printf("http\n"); break;
  }
}

static void look_up_local_databases(void) {
  struct protoent *protocol = getprotobyname("tcp");
  printf("protocol %s %d\n", protocol->p_name, protocol->p_proto);
  struct servent *service = getservbyname("http", "tcp");
  printf("service %s %d %s\n", service->s_name, ntohs(service->s_port), service->s_proto);
  struct hostent *host = gethostbyname("127.0.0.1");
  struct in_addr address;
  memcpy(&address, host->h_addr, sizeof address);
  printf("host %d %d %s\n", host->h_addrtype, host->h_length, inet_ntoa(address));
  printf("error %s\n", gai_strerror(EAI_NONAME));

  char name[IF_NAMESIZE];
  unsigned int index = if_nametoindex("lo0");
  printf("interface %u %s\n", index, if_indextoname(index, name));
  struct ifreq request = {.ifr_name = "lo0"};
  int fd = socket(AF_INET, SOCK_DGRAM, 0);
  require(ioctl(fd, SIOCGIFFLAGS, &request) == 0, "SIOCGIFFLAGS");
  printf("loopback %d up %d\n", (request.ifr_flags & IFF_LOOPBACK) != 0, (request.ifr_flags & IFF_UP) != 0);
  require(ioctl(fd, SIOCGIFADDR, &request) == 0, "SIOCGIFADDR");
  printf("address %s\n", inet_ntoa(((struct sockaddr_in *)&request.ifr_addr)->sin_addr));
  close(fd);
}

int main(void) {
  echo_over_loopback();
  pass_descriptors();
  exchange_datagrams_by_path();
  name_addresses();
  use_constant_orders();
  look_up_local_databases();
  return 0;
}
