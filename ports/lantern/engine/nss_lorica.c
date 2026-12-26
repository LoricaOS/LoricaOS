/* IPv4 host lookups for glibc applications on LoricaOS. Keep libc's
 * resolv.conf handling and libresolv's wire format, but send with ordinary
 * UDP sockets. Linux's IP_RECVERR error queue is unavailable on Aegis. */
#include <arpa/nameser.h>
#include <errno.h>
#include <limits.h>
#include <netdb.h>
#include <netinet/in.h>
#include <nss.h>
#include <poll.h>
#include <resolv.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

#ifdef NSS_DECLARE_MODULE_FUNCTIONS
NSS_DECLARE_MODULE_FUNCTIONS(lorica)
#endif

enum { MAX_ADDRS = 32, MAX_ALIASES = 16 };

struct answer {
    char *aliases[1], *list[MAX_ADDRS + 1];
    struct in_addr ips[MAX_ADDRS];
    char name[NS_MAXCDNAME + 1];
    int32_t ttl;
};

/* Follow only CNAMEs owned by the question, with a bounded chain. */
static int parse(const unsigned char *packet, int len, const unsigned char *query,
                 const char *host, struct answer *out)
{
    ns_msg msg;
    ns_rr rr;
    if (len < NS_HFIXEDSZ || memcmp(packet, query, 2) ||
        ns_initparse(packet, len, &msg) || !ns_msg_getflag(msg, ns_f_qr) ||
        ns_msg_getflag(msg, ns_f_opcode) != ns_o_query ||
        ns_msg_count(msg, ns_s_qd) != 1 || ns_parserr(&msg, ns_s_qd, 0, &rr) ||
        ns_rr_type(rr) != ns_t_a || ns_rr_class(rr) != ns_c_in ||
        strcasecmp(ns_rr_name(rr), host))
        return TRY_AGAIN;
    if (ns_msg_getflag(msg, ns_f_tc)) return TRY_AGAIN;
    int code = ns_msg_getflag(msg, ns_f_rcode);
    if (code == ns_r_nxdomain) return HOST_NOT_FOUND;
    if (code != ns_r_noerror) return TRY_AGAIN;

    strcpy(out->name, host);
    out->ttl = INT32_MAX;
    int count = ns_msg_count(msg, ns_s_an);
    for (int depth = 0; depth <= MAX_ALIASES; depth++) {
        int n = 0, alias = 0;
        for (int i = 0; i < count; i++) {
            if (ns_parserr(&msg, ns_s_an, i, &rr)) return TRY_AGAIN;
            if (ns_rr_class(rr) != ns_c_in || strcasecmp(ns_rr_name(rr), out->name))
                continue;
            if (ns_rr_type(rr) != ns_t_cname && ns_rr_type(rr) != ns_t_a) continue;
            uint32_t ttl = ns_rr_ttl(rr);
            if (ttl > INT32_MAX) ttl = 0; /* RFC 2181 section 8 */
            if (ttl < (uint32_t)out->ttl) out->ttl = (int32_t)ttl;
            if (ns_rr_type(rr) == ns_t_cname) {
                int used = ns_name_uncompress(packet, packet + len, ns_rr_rdata(rr),
                                              out->name, sizeof(out->name));
                if (used < 0 || used != ns_rr_rdlen(rr)) return TRY_AGAIN;
                alias = 1;
                break;
            }
            if (ns_rr_rdlen(rr) != sizeof(struct in_addr)) return TRY_AGAIN;
            if (n < MAX_ADDRS) {
                memcpy(&out->ips[n], ns_rr_rdata(rr), sizeof(struct in_addr));
                out->list[n] = (char *)&out->ips[n];
                n++;
            }
        }
        if (alias) continue;
        out->list[n] = NULL;
        return n ? 0 : NO_DATA;
    }
    return NO_RECOVERY;
}

static int lookup(res_state state, const char *host, struct answer *out)
{
    unsigned char query[NS_PACKETSZ], reply[NS_PACKETSZ];
    int len = res_nmkquery(state, ns_o_query, host, ns_c_in, ns_t_a, NULL, 0,
                           NULL, query, sizeof(query));
    if (len < 0) return NO_RECOVERY;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < state->nscount; i++) {
            const struct sockaddr_in *ns = &state->nsaddr_list[i];
            if (ns->sin_family != AF_INET) continue;
            int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, IPPROTO_UDP);
            if (fd < 0) return TRY_AGAIN;
            struct pollfd pfd = { .fd = fd, .events = POLLIN };
            struct sockaddr_in from = {0};
            socklen_t size = sizeof(from);
            ssize_t got = -1;
            if (sendto(fd, query, len, 0, (const struct sockaddr *)ns, sizeof(*ns)) == len &&
                poll(&pfd, 1, 1500) > 0 && (pfd.revents & POLLIN))
                got = recvfrom(fd, reply, sizeof(reply), MSG_DONTWAIT,
                               (struct sockaddr *)&from, &size);
            close(fd);
            if (got < 0 || size != sizeof(from) || from.sin_family != AF_INET ||
                from.sin_port != ns->sin_port || from.sin_addr.s_addr != ns->sin_addr.s_addr)
                continue;
            int result = parse(reply, (int)got, query, host, out);
            if (result != TRY_AGAIN) return result;
        }
    }
    return TRY_AGAIN;
}

enum nss_status
_nss_lorica_gethostbyname3_r(const char *name, int family, struct hostent *result,
                             char *buffer, size_t size, int *err, int *herr,
                             int32_t *ttl, char **canonical)
{
    if (family != AF_INET && family != AF_UNSPEC) {
        *herr = NO_DATA;
        *err = ENOENT;
        return NSS_STATUS_NOTFOUND;
    }
    size_t pad = -(uintptr_t)buffer % _Alignof(struct answer);
    if (size < pad + sizeof(struct answer)) {
        *err = ERANGE;
        *herr = NETDB_INTERNAL;
        return NSS_STATUS_TRYAGAIN;
    }
    struct answer *out = (void *)(buffer + pad);
    char host[sizeof(out->name)];
    size_t n = strlen(name);
    if (n && name[n-1] == '.') n--;
    if (!n || n >= sizeof(host)) {
        *err = EINVAL;
        *herr = NO_RECOVERY;
        return NSS_STATUS_UNAVAIL;
    }
    memcpy(host, name, n);
    host[n] = 0;
    struct __res_state state = {0};
    int rc = TRY_AGAIN;
    if (!res_ninit(&state)) {
        rc = lookup(&state, host, out);
        res_nclose(&state);
    }
    *herr = rc;
    if (rc == TRY_AGAIN) { *err = EAGAIN; return NSS_STATUS_TRYAGAIN; }
    if (rc == NO_RECOVERY) { *err = EINVAL; return NSS_STATUS_UNAVAIL; }
    if (rc) { *err = ENOENT; return NSS_STATUS_NOTFOUND; }

    *err = 0;
    out->aliases[0] = NULL;
    *result = (struct hostent){ .h_name = out->name, .h_aliases = out->aliases,
        .h_addrtype = AF_INET, .h_length = sizeof(struct in_addr), .h_addr_list = out->list };
    if (ttl) *ttl = out->ttl;
    if (canonical) *canonical = out->name;
    return NSS_STATUS_SUCCESS;
}

enum nss_status
_nss_lorica_gethostbyname2_r(const char *name, int family, struct hostent *result,
                             char *buffer, size_t size, int *err, int *herr)
{
    return _nss_lorica_gethostbyname3_r(name, family, result, buffer, size, err, herr, NULL, NULL);
}

enum nss_status
_nss_lorica_gethostbyname_r(const char *name, struct hostent *result,
                            char *buffer, size_t size, int *err, int *herr)
{
    return _nss_lorica_gethostbyname2_r(name, AF_INET, result, buffer, size, err, herr);
}
