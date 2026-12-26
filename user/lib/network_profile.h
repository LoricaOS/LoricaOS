/* LoricaOS IPv4 settings for a single adapter. No credentials. */
#ifndef LORICA_NETWORK_PROFILE_H
#define LORICA_NETWORK_PROFILE_H

#include <stdint.h>

enum { PROFILE_DHCP = 0, PROFILE_STATIC = 1, PROFILE_OFF = 2 };

typedef struct {
    int mode;
    uint32_t ip, mask, gateway, dns; /* network byte order; zero = unset */
    uint16_t metric; /* host order; zero means default (100) */
} network_profile_t;

/* All functions return 0 or -1 with errno, leaving outputs intact on error.
 * Only static mode takes an address, decimal CIDR prefix (1..32) and optional
 * gateway. Use dotted decimal for addresses and NULL or "" for omitted fields.
 * DHCP and static take an optional DNS override ("0" also means automatic). */
int network_profile_parse(int mode, const char *ip, const char *prefix,
                          const char *gateway, const char *dns, network_profile_t *p);
int network_profile_validate(const network_profile_t *p);

/* Only a missing profile defaults to DHCP. Saving requires installer authority.
 * A failed directory sync can leave the renamed profile visible: reload it
 * before deciding whether to retry. */
/* The one station currently exposed by Aegis randomizes its MAC on boot.
 * Use a distinct logical slot for it; never match another NIC by name. */
int network_profile_load_for(const uint8_t mac[6], int wireless, network_profile_t *p);
int network_profile_save_for(const uint8_t mac[6], int wireless, const network_profile_t *p);

#endif
