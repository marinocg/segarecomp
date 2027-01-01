#ifndef SEGARECOMP_VIEWER_SV_NET_H
#define SEGARECOMP_VIEWER_SV_NET_H

/*
 * The UDP endpoint of online play (ADR 0427): one socket, one peer, never blocking. It moves datagrams and knows nothing of what is in them;
 * sv_rollback.h is the protocol. IPv4 and IPv6. Plain C11; Windows, macOS and Linux.
 *
 * Nothing here is used unless the player asked to host or to join: no socket is opened and nothing is sent otherwise.
 */
#include <stddef.h>
#include <stdint.h>

#include "sv_rollback.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SV_NET_DEFAULT_PORT 41976U

typedef struct SvNet SvNet;

/* Listens on `port` (0 = the default) on every interface. NULL: `error` says why in words a player understands. */
SvNet *sv_net_host(uint16_t port, char *error, size_t cap);
/* Prepares to talk to `address`: `name`, `name:port`, `1.2.3.4:port` or `[ipv6]:port`. Looks the name up (this may take a moment). */
SvNet *sv_net_join(const char *address, char *error, size_t cap);
void sv_net_close(SvNet *net);
/* The port a host listens on. */
uint16_t sv_net_port(const SvNet *net);
/* The link the protocol talks through (valid for the life of `net`). */
void sv_net_link(SvNet *net, SvNetplayLink *out);

/* `name[:port]` / `[v6]:port` -> name and port (the default when absent). 0 = ok. Pure; exposed for tests. */
int sv_net_split_address(const char *address, char *name, size_t cap, uint16_t *port);

#ifdef __cplusplus
}
#endif
#endif
