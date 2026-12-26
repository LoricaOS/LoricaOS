/* Apply the user's media level to decoded stereo, never to system audio
 * or source files. A worker owns its counter and samples the preference
 * at most four times per second of 48 kHz playback. */
#ifndef LORICA_MEDIA_GAIN_H
#define LORICA_MEDIA_GAIN_H
#include <stdint.h>
#include "glyph_theme.h"
/* One decoder per playback child or video audio thread. */
static inline void media_gain_apply(int16_t *pcm, int frames)
{
    static _Thread_local int remaining, percent;
    if (remaining <= 0) {
        percent = glyph_media_volume();
        remaining = 12000;
    }
    remaining -= frames;
    if (percent == 100) return;
    for (int i=0; i<frames*2; ++i) pcm[i] = (int16_t)(pcm[i]*percent/100);
}
#endif
