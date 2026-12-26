/* audio.c — WAV/MP3 playback to a 48 kHz/16-bit/stereo PCM sink. See audio.h.
 *
 * Extracted from bastion's startup-sound code and generalized: it now reads
 * the WAV sample rate (bastion assumed 48 kHz) and resamples anything that
 * isn't 48 kHz, and it gained MP3 support via minimp3. The resampler is a
 * streaming linear interpolator with state carried across input chunks.
 */
#define _GNU_SOURCE
#include "audio.h"

#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include <sys/stat.h>
#include <errno.h>

#define MINIMP3_IMPLEMENTATION
#define MINIMP3_NO_SIMD              /* portable scalar build, plenty fast for playback */
#include "minimp3.h"

#define SINK_RATE   48000
#define MP3_MAX     (32 * 1024 * 1024)   /* refuse absurd files */

/* ── Streaming linear resampler → 48 kHz stereo ──────────────────────────── */

typedef struct {
    audio_sink_t sink;
    void    *context;
    int      failed;
    int      channels;          /* source channels (1 or 2) */
    uint32_t step;              /* input frames per output frame, Q16.16 */
    uint32_t acc;               /* fractional position prev→cur, Q16.16 */
    int16_t  pl, pr;            /* previous input frame (stereo) */
    int      primed;            /* pl/pr valid */
    int16_t  out[512 * 2];      /* staged stereo output */
    int      n;                 /* frames staged */
} resamp_t;

static void rs_init(resamp_t *r, audio_sink_t sink, void *context, int src_hz, int channels)
{
    memset(r, 0, sizeof(*r));
    r->sink = sink;
    r->context = context;
    r->channels = (channels == 1) ? 1 : 2;
    if (src_hz <= 0) src_hz = SINK_RATE;
    r->step = (uint32_t)(((uint64_t)src_hz << 16) / SINK_RATE);
}

static void rs_flush(resamp_t *r)
{
    if (r->n > 0 && !r->failed) {
        r->failed = r->sink(r->context,r->out,r->n);
        r->n = 0;
    }
}

/* Emit one output frame: linear-interpolate prev→cur at fractional pos acc. */
static void rs_emit(resamp_t *r, int cl, int cr)
{
    r->out[r->n * 2]     = (int16_t)(r->pl + (int)(((long long)(cl - r->pl) * r->acc) >> 16));
    r->out[r->n * 2 + 1] = (int16_t)(r->pr + (int)(((long long)(cr - r->pr) * r->acc) >> 16));
    if (++r->n == 512) rs_flush(r);
}

/* Push `frames` interleaved 16-bit input frames. */
static void rs_push(resamp_t *r, const int16_t *pcm, int frames)
{
    for (int i = 0; i < frames && !r->failed; i++) {
        int16_t cl, cr;
        if (r->channels == 1) {
            cl = cr = pcm[i];
        } else {
            cl = pcm[i * 2];
            cr = pcm[i * 2 + 1];
        }
        if (!r->primed) { r->pl = cl; r->pr = cr; r->primed = 1; continue; }
        /* Emit every output frame whose source position lies in [prev, cur). */
        while (r->acc < 0x10000u && !r->failed) {
            rs_emit(r, cl, cr);
            r->acc += r->step;
        }
        r->acc -= 0x10000u;
        r->pl = cl; r->pr = cr;
    }
}

/* ── WAV ─────────────────────────────────────────────────────────────────── */

static void skip_bytes(int fd, long n)
{
    unsigned char tmp[256];
    while (n > 0) {
        int want = n > (long)sizeof(tmp) ? (int)sizeof(tmp) : (int)n;
        int got = (int)read(fd, tmp, want);
        if (got <= 0) break;
        n -= got;
    }
}

/* One parser for duration and playback. Leave the descriptor at the PCM. */
static int wav_header(int wf, int *rate, int *channels, long *size)
{
    unsigned char id[12];
    if (read(wf, id, 12) != 12 ||
        memcmp(id, "RIFF", 4) != 0 || memcmp(id + 8, "WAVE", 4) != 0)
        return -1;

    *channels = 0;
    for (;;) {
        unsigned char ch[8];
        if (read(wf, ch, 8) != 8) return -1;
        unsigned sz = ch[4] | (ch[5] << 8) | (ch[6] << 16) | ((unsigned)ch[7] << 24);
        if (memcmp(ch, "fmt ", 4) == 0) {
            unsigned char fmt[16];
            if (sz < 16 || read(wf,fmt,16) != 16 || fmt[0] != 1 || fmt[1] ||
                fmt[14] != 16 || fmt[15]) return -1;
            *channels = fmt[2] | (fmt[3] << 8);
            *rate = fmt[4] | (fmt[5] << 8) | (fmt[6] << 16) | ((unsigned)fmt[7] << 24);
            if (*rate <= 0 || *rate > 768000 || (*channels != 1 && *channels != 2)) return -1;
            skip_bytes(wf,(long)sz-16+(sz&1));
        } else if (memcmp(ch, "data", 4) == 0) {
            if (!*channels || !sz || sz % (2 * *channels)) return -1;
            *size = sz;
            return 0;
        } else {
            skip_bytes(wf, (long)sz + (sz & 1));    /* chunks are word-aligned */
        }
    }
}

static int stream_wav(const char *path, audio_sink_t sink, void *context)
{
    int wf = open(path,O_RDONLY), rate, channels;
    long left;
    if (wf < 0) return -1;
    if (wav_header(wf,&rate,&channels,&left)) {
        close(wf);
        return -1;
    }

    resamp_t rs;
    rs_init(&rs,sink,context,rate,channels);
    int16_t rb[2048];
    while (left > 0 && !rs.failed) {
        int want = left > (long)sizeof(rb) ? (int)sizeof(rb) : (int)left;
        int n = 0;
        while (n < want) {
            ssize_t got = read(wf,(char *)rb+n,want-n);
            if (got < 0 && errno == EINTR) continue;
            if (got <= 0) { close(wf); return -1; }
            n += (int)got;
        }
        left -= n;
        rs_push(&rs,rb,n/(2*channels));
    }
    int16_t last[] = {rs.pl,rs.pr};
    rs_push(&rs,last,1);
    rs_flush(&rs);
    close(wf);
    return rs.failed ? -1 : 0;
}

/* ── MP3 ─────────────────────────────────────────────────────────────────── */

static int stream_mp3(const char *path, audio_sink_t sink, void *context)
{
    int mf = open(path, O_RDONLY);
    if (mf < 0) return -1;

    /* minimp3 wants the encoded stream in memory; MP3s are small. Grow-read. */
    size_t cap = 1 << 20, len = 0;
    unsigned char *buf = malloc(cap);
    if (!buf) { close(mf); return -1; }
    for (;;) {
        if (len == cap) {
            if (cap >= MP3_MAX) { free(buf); close(mf); return -1; }
            cap *= 2;
            unsigned char *nb = realloc(buf, cap);
            if (!nb) { free(buf); close(mf); return -1; }
            buf = nb;
        }
        int got = (int)read(mf, buf + len, cap - len);
        if (got < 0 && errno == EINTR) continue;
        if (got < 0) { free(buf); close(mf); return -1; }
        if (!got) break;
        len += (size_t)got;
    }
    close(mf);
    if (len == 0) { free(buf); return -1; }

    mp3dec_t dec;
    mp3dec_init(&dec);
    mp3dec_frame_info_t info;
    short pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];

    resamp_t rs;
    int inited = 0, ok = 0;
    unsigned char *p = buf;
    int avail = (int)len;
    while (avail > 0) {
        int samples = mp3dec_decode_frame(&dec, p, avail, pcm, &info);
        if (info.frame_bytes == 0) break;       /* no sync / done */
        p += info.frame_bytes;
        avail -= info.frame_bytes;
        if (samples > 0) {
            if (!inited) { rs_init(&rs,sink,context,info.hz,info.channels); inited = 1; }
            if (info.channels != rs.channels) { rs.failed = 1; break; }
            rs_push(&rs, pcm, samples);
            if (rs.failed) break;
            ok = 1;
        }
    }
    if (inited) {
        int16_t last[] = {rs.pl,rs.pr};
        rs_push(&rs,last,1);
        rs_flush(&rs);
    }
    free(buf);
    return ok && !rs.failed ? 0 : -1;
}

/* ── Dispatch ────────────────────────────────────────────────────────────── */

static int ends_with_ci(const char *s, const char *suf)
{
    size_t ls = strlen(s), lf = strlen(suf);
    if (ls < lf) return 0;
    const char *t = s + ls - lf;
    for (size_t i = 0; i < lf; i++) {
        char a = t[i], b = suf[i];
        if (a >= 'A' && a <= 'Z') a += 32;
        if (b >= 'A' && b <= 'Z') b += 32;
        if (a != b) return 0;
    }
    return 1;
}

int audio_stream_file(const char *path, audio_sink_t sink, void *context)
{
    if (!path || !sink) return -1;
    return ends_with_ci(path,".mp3") ? stream_mp3(path,sink,context) :
                                      stream_wav(path,sink,context);
}

typedef struct { int fd; audio_filter_t filter; } output_t;
static int emit(void *context, int16_t *samples, int frames)
{
    output_t *o = context;
    if (o->filter) o->filter(samples,frames);
    char *p = (char *)samples;
    for (int left = frames*4; left;) {
        ssize_t n = write(o->fd,p,left);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        p += n;
        left -= (int)n;
    }
    return 0;
}

int audio_play_wav(int fd, const char *path)
{
    return stream_wav(path,emit,&(output_t){fd,NULL});
}

int audio_play_mp3(int fd, const char *path)
{
    return stream_mp3(path,emit,&(output_t){fd,NULL});
}

int audio_play_file(int fd, const char *path)
{
    return audio_stream_file(path,emit,&(output_t){fd,NULL});
}

int audio_duration_ms(const char *path)
{
    if (ends_with_ci(path, ".mp3")) {
        /* Accurate: read the file and count decoded samples (a CPU-only pass,
         * no audio output). The file-size/bitrate heuristic is wrong for VBR. */
        int mf = open(path, O_RDONLY);
        if (mf < 0) return 0;
        size_t cap = 1 << 20, len = 0;
        unsigned char *buf = malloc(cap);
        if (!buf) { close(mf); return 0; }
        for (;;) {
            if (len == cap) {
                if (cap >= MP3_MAX) { free(buf); close(mf); return 0; }
                cap *= 2;
                unsigned char *nb = realloc(buf, cap);
                if (!nb) { free(buf); close(mf); return 0; }
                buf = nb;
            }
            int got = (int)read(mf, buf + len, cap - len);
            if (got <= 0) break;
            len += (size_t)got;
        }
        close(mf);
        mp3dec_t dec; mp3dec_init(&dec);
        mp3dec_frame_info_t info;
        short pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
        unsigned char *p = buf;
        int avail = (int)len, hz = 0;
        long long frames = 0;
        while (avail > 0) {
            int samples = mp3dec_decode_frame(&dec, p, avail, pcm, &info);
            if (info.frame_bytes == 0) break;
            if (samples > 0) { frames += samples; if (!hz) hz = info.hz; }
            p += info.frame_bytes;
            avail -= info.frame_bytes;
        }
        free(buf);
        return hz > 0 ? (int)(frames * 1000 / hz) : 0;
    }

    int wf = open(path, O_RDONLY);
    if (wf < 0) return 0;
    int rate, channels;
    long data_size;
    int rc = wav_header(wf,&rate,&channels,&data_size);
    close(wf);
    return rc ? 0 : (int)((long long)data_size * 1000 / ((long long)rate * channels * 2));
}

pid_t audio_play_file_async(const char *path)
{
    return audio_play_filtered_async(path,NULL);
}

pid_t audio_play_filtered_async(const char *path, audio_filter_t filter)
{
    pid_t pid = fork();
    if (pid != 0)
        return pid;                      /* parent, or -1 on fork failure */
    int fd = open("/dev/audio", O_WRONLY);
    if (fd < 0) _exit(1);
    int rc = audio_stream_file(path,emit,&(output_t){fd,filter});
    _exit(close(fd) || rc ? 1 : 0);
}
