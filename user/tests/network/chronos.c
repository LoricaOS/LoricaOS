/* Exercise only the response parser; never open sockets or set a host clock. */
#define _GNU_SOURCE
#include <assert.h>
#include <unistd.h>
static long no_syscall(long number, ...)
{
    (void)number;
    assert(0 && "unexpected syscall");
    return -1;
}
#define syscall no_syscall
#define main chronos_main
#include "../../bin/chronos/main.c"
#undef main

int main(void)
{
    unsigned char nonce[8]={1,2,3,4,5,6,7,8}, packet[48]={0x24,2};
    struct sockaddr_in server={.sin_family=AF_INET,.sin_port=htons(123)};
    server.sin_addr.s_addr=inet_addr("192.0.2.123");
    struct sockaddr_in from=server;
    memcpy(packet+24,nonce,8);
    time_t value=0;
    assert(reply_time(packet,nonce,&from,&server,&value)<0);
    const uint32_t dates[]={1577836800u,1924992000u,2208988800u,4102444799u};
    for (unsigned i=0;i<sizeof dates/sizeof dates[0];++i) {
        uint32_t ntp=htonl(dates[i]+(uint32_t)NTP_EPOCH_DIFF);
        memcpy(packet+40,&ntp,4);
        assert(!reply_time(packet,nonce,&from,&server,&value) && value==dates[i]);
    }
    from.sin_port=htons(124);
    assert(reply_time(packet,nonce,&from,&server,&value)<0);
    from=server;
    from.sin_addr.s_addr++;
    assert(reply_time(packet,nonce,&from,&server,&value)<0);
    from=server;
    const uint8_t invalid[][2]={{0,0x23},{0,0xe4},{0,0x14},{1,0},{1,16},{24,3}};
    for (unsigned i=0;i<sizeof invalid/sizeof invalid[0];++i) {
        int pos=invalid[i][0];
        unsigned char saved=packet[pos];
        packet[pos]=invalid[i][1];
        assert(reply_time(packet,nonce,&from,&server,&value)<0);
        packet[pos]=saved;
    }
    puts("Chronos: PASS (source, nonce, mode, version, stratum, alarm and era rollover)");
}
