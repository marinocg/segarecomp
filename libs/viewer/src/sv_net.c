/* ADR 0427: the UDP endpoint of online play. See sv_net.h. */
#if defined(_WIN32)
#define _CRT_RAND_S 1   /* rand_s: the system's random numbers */
#else
#define _DEFAULT_SOURCE 1   /* getaddrinfo and clock_gettime under -std=c11 */
#if defined(__APPLE__)
#define _DARWIN_C_SOURCE 1
#endif
#endif

#include "sv_net.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
typedef SOCKET NetSocket;
typedef int NetLength;
#define NET_NO_SOCKET INVALID_SOCKET
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
typedef int NetSocket;
typedef socklen_t NetLength;
#define NET_NO_SOCKET (-1)
#endif

struct SvNet {
  NetSocket socket;
  uint16_t port;
  int have_peer;
  struct sockaddr_storage peer, from;
  NetLength peer_len, from_len;
#if defined(_WIN32)
  int started;
#endif
};

static void say(char *error, size_t cap, const char *text) {
  if (error != NULL && cap > 0U) snprintf(error, cap, "%s", text);
}

static void close_socket(NetSocket s) {
  if (s == NET_NO_SOCKET) return;
#if defined(_WIN32)
  (void)closesocket(s);
#else
  (void)close(s);
#endif
}

static int set_nonblocking(NetSocket s) {
#if defined(_WIN32)
  u_long on = 1UL;
  return ioctlsocket(s, (long)FIONBIO, &on) == 0 ? 0 : -1;
#else
  const int flags = fcntl(s, F_GETFL, 0);
  return flags >= 0 && fcntl(s, F_SETFL, flags | O_NONBLOCK) == 0 ? 0 : -1;
#endif
}

static SvNet *net_new(char *error, size_t cap) {
  SvNet *n = (SvNet *)calloc(1U, sizeof *n);
  if (n == NULL) { say(error, cap, "not enough memory"); return NULL; }
  n->socket = NET_NO_SOCKET;
#if defined(_WIN32)
  {
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) { free(n); say(error, cap, "the network of this computer could not be started"); return NULL; }
    n->started = 1;
  }
#endif
  return n;
}

void sv_net_close(SvNet *n) {
  if (n == NULL) return;
  close_socket(n->socket);
#if defined(_WIN32)
  if (n->started) (void)WSACleanup();
#endif
  free(n);
}

uint16_t sv_net_port(const SvNet *n) { return n != NULL ? n->port : 0U; }

/* 0, or -1 with `*taken` set when somebody has the port already. Windows would let a second program share it, or open it for IPv4 beside a socket that
   serves both families, and hand the datagrams to either: the port is asked for alone there. */
static int bind_alone(NetSocket s, const struct sockaddr *address, NetLength length, int *taken) {
#if defined(_WIN32)
  const BOOL alone = TRUE;
  int reason;
  if (setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&alone, (NetLength)sizeof alone) != 0) return -1;
  if (bind(s, address, length) == 0) return 0;
  reason = WSAGetLastError();
  *taken = reason == WSAEADDRINUSE || reason == WSAEACCES;
#else
  if (bind(s, address, length) == 0) return 0;
  *taken = errno == EADDRINUSE;
#endif
  return -1;
}

SvNet *sv_net_host(uint16_t port, char *error, size_t cap) {
  SvNet *n = net_new(error, cap);
  int taken = 0;
  if (n == NULL) return NULL;
  n->port = port != 0U ? port : (uint16_t)SV_NET_DEFAULT_PORT;
  {   /* one socket for both families where the system allows it */
    struct sockaddr_in6 any6;
    int off = 0;
    memset(&any6, 0, sizeof any6);
    any6.sin6_family = AF_INET6;
    any6.sin6_port = htons(n->port);
    any6.sin6_addr = in6addr_any;
    n->socket = socket(AF_INET6, SOCK_DGRAM, 0);
    if (n->socket != NET_NO_SOCKET && (setsockopt(n->socket, IPPROTO_IPV6, IPV6_V6ONLY, (const char *)&off, (NetLength)sizeof off) != 0 ||
                                       bind_alone(n->socket, (const struct sockaddr *)&any6, (NetLength)sizeof any6, &taken) != 0)) {
      close_socket(n->socket);
      n->socket = NET_NO_SOCKET;
    }
  }
  if (n->socket == NET_NO_SOCKET && !taken) {   /* a computer without IPv6; a port that is taken is not tried again */
    struct sockaddr_in any4;
    memset(&any4, 0, sizeof any4);
    any4.sin_family = AF_INET;
    any4.sin_port = htons(n->port);
    any4.sin_addr.s_addr = htonl(INADDR_ANY);
    n->socket = socket(AF_INET, SOCK_DGRAM, 0);
    if (n->socket != NET_NO_SOCKET && bind_alone(n->socket, (const struct sockaddr *)&any4, (NetLength)sizeof any4, &taken) != 0) {
      close_socket(n->socket);
      n->socket = NET_NO_SOCKET;
    }
  }
  if (n->socket == NET_NO_SOCKET || set_nonblocking(n->socket) != 0) {
    if (error != NULL && cap > 0U) snprintf(error, cap, "port %u of this computer could not be opened (another program or another game may be using it)", (unsigned)n->port);
    sv_net_close(n);
    return NULL;
  }
  return n;
}

int sv_net_split_address(const char *address, char *name, size_t cap, uint16_t *port) {
  const char *begin = address, *end, *colon = NULL;
  size_t length;
  if (address == NULL || name == NULL || port == NULL || cap == 0U) return -1;
  *port = (uint16_t)SV_NET_DEFAULT_PORT;
  if (*address == '[') {
    begin = address + 1;
    end = strchr(begin, ']');
    if (end == NULL || (end[1] != '\0' && end[1] != ':')) return -1;
    if (end[1] == ':') colon = end + 1;
  } else {
    const char *first = strchr(address, ':');
    end = address + strlen(address);
    if (first != NULL && strchr(first + 1, ':') == NULL) { colon = first; end = first; }   /* two colons without brackets: a bare IPv6 address, no port */
  }
  length = (size_t)(end - begin);
  if (length == 0U || length >= cap) return -1;
  if (colon != NULL) {
    unsigned long value = 0UL;
    const char *p = colon + 1;
    if (*p == '\0') return -1;
    for (; *p != '\0'; ++p) {
      if (*p < '0' || *p > '9') return -1;
      value = value * 10UL + (unsigned long)(*p - '0');
      if (value > 65535UL) return -1;
    }
    if (value == 0UL) return -1;
    *port = (uint16_t)value;
  }
  memcpy(name, begin, length);
  name[length] = '\0';
  return 0;
}

SvNet *sv_net_join(const char *address, char *error, size_t cap) {
  char name[256], service[8];
  uint16_t port = 0U;
  struct addrinfo hints, *list = NULL, *pick = NULL, *a;
  SvNet *n;
  if (sv_net_split_address(address, name, sizeof name, &port) != 0) { say(error, cap, "the address is not of the form name:port"); return NULL; }
  n = net_new(error, cap);
  if (n == NULL) return NULL;
  snprintf(service, sizeof service, "%u", (unsigned)port);
  memset(&hints, 0, sizeof hints);
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_DGRAM;
  if (getaddrinfo(name, service, &hints, &list) != 0 || list == NULL) {
    if (error != NULL && cap > 0U) snprintf(error, cap, "the address %.120s was not found", name);
    sv_net_close(n);
    return NULL;
  }
  for (a = list; a != NULL; a = a->ai_next)   /* IPv4 first: a port forwarded on a home router is nearly always that */
    if (a->ai_family == AF_INET && (size_t)a->ai_addrlen <= sizeof n->peer) { pick = a; break; }
  for (a = list; a != NULL && pick == NULL; a = a->ai_next)
    if (a->ai_family == AF_INET6 && (size_t)a->ai_addrlen <= sizeof n->peer) pick = a;
  if (pick != NULL) {
    memcpy(&n->peer, pick->ai_addr, (size_t)pick->ai_addrlen);
    n->peer_len = (NetLength)pick->ai_addrlen;
    n->have_peer = 1;
    n->port = port;
    n->socket = socket(pick->ai_family, SOCK_DGRAM, 0);
  }
  freeaddrinfo(list);
  if (n->socket == NET_NO_SOCKET || set_nonblocking(n->socket) != 0) {
    say(error, cap, "the network of this computer could not be used");
    sv_net_close(n);
    return NULL;
  }
  return n;
}

static int same_address(const struct sockaddr_storage *a, const struct sockaddr_storage *b) {
  if (a->ss_family != b->ss_family) return 0;
  if (a->ss_family == AF_INET) {
    struct sockaddr_in x, y;
    memcpy(&x, a, sizeof x);
    memcpy(&y, b, sizeof y);
    return x.sin_port == y.sin_port && x.sin_addr.s_addr == y.sin_addr.s_addr;
  }
  if (a->ss_family == AF_INET6) {
    struct sockaddr_in6 x, y;
    memcpy(&x, a, sizeof x);
    memcpy(&y, b, sizeof y);
    return x.sin6_port == y.sin6_port && memcmp(&x.sin6_addr, &y.sin6_addr, sizeof x.sin6_addr) == 0;
  }
  return 0;
}

static void send_to(SvNet *n, const struct sockaddr_storage *to, NetLength length, const uint8_t *data, size_t size) {
  /* a datagram that cannot be sent now is a lost one: the protocol sends again */
#if defined(_WIN32)
  (void)sendto(n->socket, (const char *)data, (int)size, 0, (const struct sockaddr *)to, length);
#else
  (void)!sendto(n->socket, data, size, 0, (const struct sockaddr *)to, length);
#endif
}

static void link_send(void *ctx, const uint8_t *data, size_t size, int to_sender) {
  SvNet *n = (SvNet *)ctx;
  if (to_sender) { if (n->from_len != 0) send_to(n, &n->from, n->from_len, data, size); }
  else if (n->have_peer) send_to(n, &n->peer, n->peer_len, data, size);
}

static size_t link_receive(void *ctx, uint8_t *data, size_t cap, int *from_peer) {
  SvNet *n = (SvNet *)ctx;
  int tries;
  for (tries = 0; tries < 64; ++tries) {
    long got;
    n->from_len = (NetLength)sizeof n->from;
#if defined(_WIN32)
    got = (long)recvfrom(n->socket, (char *)data, (int)cap, 0, (struct sockaddr *)&n->from, &n->from_len);
    if (got < 0) {
      if (WSAGetLastError() == WSAECONNRESET) continue;   /* an earlier datagram of ours found nobody: says nothing about the next */
      n->from_len = 0;
      return 0U;
    }
#else
    got = (long)recvfrom(n->socket, data, cap, 0, (struct sockaddr *)&n->from, &n->from_len);
    if (got < 0) {
      if (errno == EINTR || errno == ECONNREFUSED) continue;
      n->from_len = 0;
      return 0U;
    }
#endif
    if (got == 0) continue;
    *from_peer = n->have_peer && same_address(&n->from, &n->peer);
    return (size_t)got;
  }
  return 0U;
}

static void link_keep_sender(void *ctx, int keep) {
  SvNet *n = (SvNet *)ctx;
  if (keep) { n->peer = n->from; n->peer_len = n->from_len; }
  n->have_peer = keep != 0;
}

static uint64_t link_now_ms(void *ctx) {
  (void)ctx;
#if defined(_WIN32)
  return (uint64_t)GetTickCount64();
#else
  struct timespec t;
  if (clock_gettime(CLOCK_MONOTONIC, &t) != 0) return 0U;
  return (uint64_t)t.tv_sec * 1000U + (uint64_t)t.tv_nsec / 1000000U;
#endif
}

static int link_random(void *ctx, uint8_t *out, size_t size) {
  (void)ctx;
#if defined(_WIN32)
  size_t i;
  for (i = 0U; i < size; ++i) {
    unsigned int value = 0U;
    if (rand_s(&value) != 0) return -1;
    out[i] = (uint8_t)(value >> 8);
  }
  return 0;
#else
  FILE *f = fopen("/dev/urandom", "rb");
  const int ok = f != NULL && fread(out, 1U, size, f) == size;
  if (f != NULL) (void)fclose(f);
  return ok ? 0 : -1;
#endif
}

void sv_net_link(SvNet *n, SvNetplayLink *out) {
  out->ctx = n;
  out->send = link_send;
  out->receive = link_receive;
  out->keep_sender = link_keep_sender;
  out->now_ms = link_now_ms;
  out->random = link_random;
}
