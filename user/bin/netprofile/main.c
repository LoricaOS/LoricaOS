/* The sole profile writer. Neither the desktop nor this helper configures
 * sockets or restarts services: the DHCP service reconciles the saved policy. */
#define _GNU_SOURCE
#include "admin_targets.h"
#include "install_elevate.h"
#include "../../lib/netcfg.h"
#include "../../lib/network_profile.h"
#include <arpa/inet.h>
#include <stdio.h>
#include <string.h>

static int usage(void)
{
    fprintf(stderr,"usage: netprofile [dev ethN] [show]\n"
                   "       netprofile [dev ethN] dhcp [DNS]\n"
                   "       netprofile [dev ethN] manual ADDRESS PREFIX [GATEWAY [DNS]]\n"
                   "       netprofile [dev ethN] off\n"
                   "       netprofile [dev ethN] metric 1..65535 (lower wins)\n"
                   "Use - for no gateway. Changes require administrator approval.\n");
    return 2;
}

static int adapter(netcfg_adapter_t *row, unsigned index, const char *expected)
{
    if (netcfg_adapter(index,row)) {
        perror("netprofile: cannot read adapter");
        return -1;
    }
    const uint8_t *m=row->info.mac;
    if (expected) {
        char id[13];
        snprintf(id,sizeof id,"%02x%02x%02x%02x%02x%02x",m[0],m[1],m[2],m[3],m[4],m[5]);
        if (strcmp(id,expected)) {
            fprintf(stderr,"netprofile: adapter changed; reopen IPv4 Preferences\n");
            return -1;
        }
    }
    return 0;
}

static void describe(const network_profile_t *p, const netcfg_adapter_t *row)
{
    char text[INET_ADDRSTRLEN];
    printf("%s: %s\n",netcfg_name(row->index),p->mode==PROFILE_OFF ? "IPv4 disabled" :
                         p->mode==PROFILE_DHCP ? "Automatic (DHCP)" : "Manual");
    printf("Route metric: %u%s\n",p->metric ? p->metric : NETCFG_METRIC,
           row->wireless ? " (Wi-Fi station)" : "");
    if (p->mode==PROFILE_STATIC) {
        printf("Address: %s/%d\n",inet_ntop(AF_INET,&p->ip,text,sizeof text),
               __builtin_popcount(p->mask));
        printf("Gateway: %s\n",p->gateway ? inet_ntop(AF_INET,&p->gateway,text,sizeof text) : "None");
    }
    if (p->mode!=PROFILE_OFF)
        printf("DNS: %s\n",p->dns ? inet_ntop(AF_INET,&p->dns,text,sizeof text) :
               p->mode==PROFILE_DHCP ? "Automatic" : "None");
}

int main(int argc, char **argv)
{
    netcfg_adapter_t row;
    network_profile_t profile;
    int i=1+(argc>1 && !strcmp(argv[1],ADMIN_READY_MARKER));
    unsigned index=1; /* Bare commands keep targeting eth0, including when off. */
    if (i<argc && !strcmp(argv[i],"dev")) {
        if (i+1>=argc || !(index=netcfg_index(argv[i+1]))) return usage();
        i+=2;
    }
    if (i==argc || (i+1==argc && !strcmp(argv[i],"show"))) {
        if (adapter(&row,index,NULL)) return 1;
        if (network_profile_load_for(row.info.mac,row.wireless,&profile)) {
            perror("netprofile: cannot read saved settings");
            return 1;
        }
        puts("Saved configuration (not live status):");
        describe(&profile,&row);
        return 0;
    }
    /* Parse before prompting, but always re-parse after the fixed login
     * reexec. The marker and adapter argument are not authorization. */
    const char *expected=NULL;
    if (i<argc && !strcmp(argv[i],"--adapter")) {
        if (i+2>=argc) return usage();
        expected=argv[i+1];
        i+=2;
    }
    if (i>=argc) return usage();
    const char *mode=argv[i++];
    int rc=0;
    unsigned metric=0;
    if (!strcmp(mode,"metric") && i+1==argc) {
        const char *p=argv[i];
        if (!*p || *p=='0') return usage();
        for (; *p; ++p) {
            if (*p<'0' || *p>'9') return usage();
            metric=metric*10+(*p-'0');
            if (metric>65535) return usage();
        }
    } else if (!strcmp(mode,"dhcp") && argc-i<=1)
        rc=network_profile_parse(PROFILE_DHCP,NULL,NULL,NULL,argv[i],&profile);
    else if (!strcmp(mode,"off") && i==argc)
        rc=network_profile_parse(PROFILE_OFF,NULL,NULL,NULL,NULL,&profile);
    else if (!strcmp(mode,"manual") && argc-i>=2 && argc-i<=4) {
        const char *gateway=argv[i+2];
        rc=network_profile_parse(PROFILE_STATIC,argv[i],argv[i+1],
            gateway && strcmp(gateway,"-") ? gateway : NULL,
            argc-i==4 ? argv[i+3] : NULL,&profile);
    } else return usage();
    if (rc) {
        fprintf(stderr,"netprofile: invalid IPv4 settings; use a prefix of 1–32 and an on-link gateway\n");
        return 2;
    }
    if (install_admin_enter(ADMIN_NETWORK_TARGET,&argc,&argv,NULL) ||
        install_admin_ready(ADMIN_NETWORK_TARGET)!=1 || adapter(&row,index,expected)) return 1;
    network_profile_t saved;
    int loaded=network_profile_load_for(row.info.mac,row.wireless,&saved);
    if (metric) {
        if (loaded || !row.index) {
            fprintf(stderr,"netprofile: metrics require a readable profile and indexed network support\n");
            return 1;
        }
        profile=saved;
        profile.metric=metric==NETCFG_METRIC ? 0 : metric;
    } else if (!loaded) profile.metric=saved.metric;
    if (network_profile_save_for(row.info.mac,row.wireless,&profile)) {
        perror("netprofile: could not save settings");
        return 1;
    }
    puts("Saved. The network service will apply these settings.");
    return 0;
}
