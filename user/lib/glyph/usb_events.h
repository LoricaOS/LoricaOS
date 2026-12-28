#ifndef GLYPH_USB_EVENTS_H
#define GLYPH_USB_EVENTS_H
/* Physical USB storage presence only. Filesystem publication is separate
 * (/proc/volumes), and all actions are confirmed inside Disk Utility. */
#include <stdio.h>
#include <string.h>

static inline int glyph_usb_snapshot(unsigned slots[8],unsigned *ejected)
{
    FILE *f=fopen("/proc/usb-events","r");
    if (!f) return -1;
    unsigned pending[8]={0}, mask=0, ix, event;
    int ok=1;
    for (unsigned i=0;i<8;++i) {
        if (fscanf(f,"%u %u",&ix,&event)!=2 || ix!=i) { ok=0; break; }
        if (event&1) pending[i]=event;
        else if (event&2) mask|=1u<<i;
    }
    fclose(f);
    if (!ok) return -1;
    memcpy(slots,pending,sizeof(pending));
    if (ejected) *ejected=mask;
    return 0;
}
static inline int glyph_usb_events(unsigned slots[8])
{
    return glyph_usb_snapshot(slots,NULL);
}
#endif
