/* Setup's own stream. Keep decoding while the UI is busy installing, and
 * never change another program's device volume or stop its playback. */
#define _GNU_SOURCE
#include "music.h"
#include <audio.h>
#include <media_gain.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static const char track[] = "/usr/share/loricaos/The-Far-Shore.mp3";
static pthread_t worker;
static int started;
static atomic_int state = -1, sample;

int installer_music_channel(int channel)
{
    if (state || (channel!=1 && channel!=2)) return 0;
    int current=sample;
    if (current==1 || current==2) return 0;
    return atomic_compare_exchange_strong(&sample,&current,channel);
}

int installer_music_test(void) { return sample; }

/* A short, soft 500 Hz diagnostic tone. Silence is exact on the other
 * channel. This uses Setup's existing audio worker and never blocks input. */
static int channel_test(int channel)
{
    int fd=open("/dev/audio",O_WRONLY|O_CLOEXEC);
    if (fd<0) return -1;
    int16_t pcm[480*2]={0};
    int ok=1;
    for (int block=0;block<36 && state>=0 && ok;block++) {
        for (int i=0;i<480;i++) {
            int phase=i%96;
            int triangle=phase<48 ? phase-24 : 72-phase;
            int level=block==0 ? i : block==35 ? 479-i : 480;
            pcm[i*2+channel-1]=(int16_t)(triangle*level/3);
        }
        for (size_t done=0;done<sizeof(pcm);) {
            ssize_t n=write(fd,(char *)pcm+done,sizeof(pcm)-done);
            if (n<0 && errno==EINTR) continue;
            if (n<=0) { ok=0; break; }
            done+=(size_t)n;
        }
    }
    if (close(fd) || !ok) return -1;
    /* No new writes while the short buffer drains. */
    for (int i=0;i<20 && state>=0;i++) usleep(20000);
    return channel+2;
}

typedef struct {
    int fd;
    long frames;
} output_t;

static int output(void *context, int16_t *pcm, int frames)
{
    output_t *out = context;
    /* HDA starts after buffering 128 KiB. Once primed, leave
     * only a short tail to drain on mute or exit. Bound the wait even if
     * the playback clock (Aegis syscall 505, milliseconds) stalls. */
    for (int i = 0; out->frames >= 32768 && state > 0; ++i) {
        long played = syscall(505);
        if (played < 0 || i >= 100) return -1;
        if (out->frames / 48 <= played + 200) break;
        usleep(10000);
    }
    while (state == 0) {
        if (out->fd >= 0) {
            close(out->fd);
            out->fd = -1;
            out->frames = 0;
        }
        int channel=sample;
        if (channel==1 || channel==2) sample=channel_test(channel);
        else usleep(20000);
    }
    if (state < 0) return -1;
    if (out->fd < 0) {
        out->fd = open("/dev/audio", O_WRONLY | O_CLOEXEC);
        if (out->fd < 0) return -1;
    }
    media_gain_apply(pcm, frames);
    char *p = (char *)pcm;
    for (int left = frames * 4; left;) {
        if (state < 0) return -1;
        ssize_t n = write(out->fd, p, left);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        p += n;
        left -= n;
    }
    out->frames += frames;
    return 0;
}

static void *play(void *unused)
{
    (void)unused;
    /* As in Tunes, check for a codec. Some kernels accept and silently
     * discard /dev/audio writes on machines without a playback device. */
    FILE *f = fopen("/proc/hda", "r");
    char line[80];
    int available = f && fgets(line, sizeof(line), f) && !strncmp(line, "codec ", 6);
    if (f) fclose(f);
    output_t out = { .fd = -1 };
    /* The live desktop can open Setup before its startup cue finishes.
     * Both feed a single PCM stream. Give any moving playback clock a
     * chance to settle before our first write, including the DMA tail.
     * Bound the wait to five seconds on this worker, never the UI. */
    long previous = syscall(505);
    for (int i = 0; available && state >= 0 && previous >= 0 && i < 50; ++i) {
        usleep(100000);
        long played = syscall(505);
        if (played == previous) break;
        previous = played;
    }
    while (available && state >= 0) {
        if (audio_stream_file(track, output, &out)) break;
    }
    if (out.fd >= 0) close(out.fd);
    state = -1;
    return NULL;
}

void installer_music_start(void)
{
    if (started) return;
    state = 1;
    started = !pthread_create(&worker, NULL, play, NULL);
    if (!started) state = -1;
}

void installer_music_toggle(void)
{
    int current = state;
    /* A concurrent device error must leave the control unavailable. */
    if (current >= 0) atomic_compare_exchange_strong(&state, &current, !current);
}

void installer_music_stop(void)
{
    if (!started) return;
    state = -1;
    pthread_join(worker, NULL);
    started = 0;
}

int installer_music_state(void)
{
    return state;
}
