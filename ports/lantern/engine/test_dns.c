/* Run the actual NSS API against a local DNS responder. Override only the
 * configured nameserver so no request can go to the host's DNS service. */
#include <assert.h>
#include <arpa/inet.h>
#include <resolv.h>
#include <stdlib.h>

static uint16_t port;

static int test_init(res_state state)
{
    if (res_ninit(state)) return -1;
    state->nscount = 1;
    state->nsaddr_list[0] = (struct sockaddr_in){
        .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK),
        .sin_port = htons(port)
    };
    return 0;
}

#undef res_ninit
#define res_ninit test_init
#include "nss_lorica.c"

int main(int argc, char **argv)
{
    assert(argc == 2);
    port = atoi(argv[1]);
    struct hostent host;
    char buf[1025], *canonical;
    int err, herr;
    int32_t ttl;
    enum nss_status rc;

    rc = _nss_lorica_gethostbyname2_r("a.test", AF_INET6, &host, buf, sizeof(buf), &err, &herr);
    assert(rc == NSS_STATUS_NOTFOUND && herr == NO_DATA);
    rc = _nss_lorica_gethostbyname_r("a.test", &host, buf, 16, &err, &herr);
    assert(rc == NSS_STATUS_TRYAGAIN && err == ERANGE && herr == NETDB_INTERNAL);

    rc = _nss_lorica_gethostbyname3_r("a.test.", AF_INET, &host, buf + 1, sizeof(buf)-1,
                                     &err, &herr, &ttl, &canonical);
    assert(rc == NSS_STATUS_SUCCESS && !err && !herr);
    assert(host.h_addrtype == AF_INET && host.h_length == 4 && !host.h_aliases[0]);
    assert(!strcmp(canonical, "b.test") && !strcmp(canonical, host.h_name) && ttl == 13);
    assert(!memcmp(host.h_addr_list[0], "\300\000\002\001", 4));
    assert(!memcmp(host.h_addr_list[1], "\300\000\002\002", 4));
    assert(!host.h_addr_list[2]);

    rc = _nss_lorica_gethostbyname3_r("ttl.test", AF_INET, &host, buf, sizeof(buf),
                                     &err, &herr, &ttl, NULL);
    assert(rc == NSS_STATUS_SUCCESS && ttl == 0);
    rc = _nss_lorica_gethostbyname_r("missing.test", &host, buf, sizeof(buf), &err, &herr);
    assert(rc == NSS_STATUS_NOTFOUND && herr == HOST_NOT_FOUND);
    rc = _nss_lorica_gethostbyname_r("empty.test", &host, buf, sizeof(buf), &err, &herr);
    assert(rc == NSS_STATUS_NOTFOUND && herr == NO_DATA);
    rc = _nss_lorica_gethostbyname_r("failed.test", &host, buf, sizeof(buf), &err, &herr);
    assert(rc == NSS_STATUS_TRYAGAIN && herr == TRY_AGAIN && err == EAGAIN);
    rc = _nss_lorica_gethostbyname_r("short.test", &host, buf, sizeof(buf), &err, &herr);
    assert(rc == NSS_STATUS_TRYAGAIN && herr == TRY_AGAIN && err == EAGAIN);
    return 0;
}
