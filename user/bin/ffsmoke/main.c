/* ffsmoke [file] — threaded video decode, one RGB32 conversion and, when
 * present, audio decode and playback against the Aegis audio clock. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
#include <libavutil/imgutils.h>

static long now_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) < 0) return -1;
    return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>

/* -probe: raw kernel-read check, no FFmpeg. Reads the file twice — big 128K
 * reads vs 1K reads — and compares checksums + prints the head bytes. Splits
 * "ext2/read-path bug" from "FFmpeg-layer bug" in one boot. */
static int probe(const char *path)
{
    /* Read the head BEFORE any printf: if it still comes back as console
     * text, the corruption predates this process (sticky, at mount/boot);
     * if it's clean here but dirty after prints, reads leak console writes. */
    static unsigned char head[32];
    int fd = open(path, O_RDONLY);
    if (fd < 0) { printf("[FFSMOKE] probe: open FAIL\n"); return 1; }
    int hr = (int)read(fd, head, sizeof(head));
    close(fd);

    struct stat st;
    if (stat(path, &st) != 0) { printf("[FFSMOKE] probe: stat FAIL\n"); return 1; }
    fprintf(stderr, "[FFSMOKE] probe: st_size=%ld\n", (long)st.st_size);
    fprintf(stderr, "[FFSMOKE] probe: pre-print head(%d):", hr);
    for (int i = 0; i < 16; i++) printf(" %02x", head[i]);
    printf("\n");

    static unsigned char buf[64 * 1024];
    int r;

    /* Per-64K-chunk sums — compare against the host's to localize where the
     * data diverges (first block only? every N? everywhere?). */
    fd = open(path, O_RDONLY);
    unsigned long n = 0;
    int chunk = 0;
    while ((r = (int)read(fd, buf, sizeof(buf))) > 0) {
        unsigned long s = 0;
        for (int i = 0; i < r; i++) s += buf[i];
        fprintf(stderr, "[FFSMOKE] probe: chunk %2d n=%d sum=%lu\n", chunk++, r, s);
        n += (unsigned long)r;
    }
    close(fd);

    /* Re-read the head now, after lots of console writes. */
    fd = open(path, O_RDONLY);
    hr = (int)read(fd, head, sizeof(head));
    close(fd);
    fprintf(stderr, "[FFSMOKE] probe: post-print head(%d):", hr);
    for (int i = 0; i < 16; i++) printf(" %02x", head[i]);
    printf("\n[FFSMOKE] probe: total n=%lu\n", n);
    return 0;
}

/* Ask for more input only once all output from the last packet is consumed.
 * At demux EOF, send one flush packet so delayed frames take the same path. */
static int next_frame(AVFormatContext *fmt, int stream, AVCodecContext *ctx,
                      AVPacket *pkt, AVFrame *frm)
{
    int rc;
    while ((rc = avcodec_receive_frame(ctx, frm)) == AVERROR(EAGAIN)) {
        while ((rc = av_read_frame(fmt, pkt)) >= 0 && pkt->stream_index != stream)
            av_packet_unref(pkt);
        if (rc < 0 && rc != AVERROR_EOF) return rc;
        rc = avcodec_send_packet(ctx, rc == AVERROR_EOF ? NULL : pkt);
        av_packet_unref(pkt);
        if (rc < 0) return rc;
    }
    return rc;
}

/* -audio: decode the AUDIO stream, resample to 48k/s16/stereo (swresample —
 * the same path the video player uses), feed /dev/audio, and sample the kernel
 * A/V clock (syscall 505). Proves decode→resample→sink→clock end to end.
 * PASS = the clock reaches the duration of the audio actually fed. Needs
 * QEMU `-device intel-hda -device hda-duplex`. */
#include <sys/syscall.h>
#include <libswresample/swresample.h>
#include <libavutil/opt.h>
#include <libavutil/channel_layout.h>
#define SYS_AUDIO_POSITION 505
/* Aegis 1.6 reports raw DMA position, including silence until the 100 Hz
 * poll stops HDA. Allow two ticks for a delayed poll under emulation. */
#define HDA_TAIL_MS 20

static int audio_clock_test(const char *path)
{
    AVFormatContext *fmt = NULL;
    if (avformat_open_input(&fmt, path, NULL, NULL) < 0 ||
        avformat_find_stream_info(fmt, NULL) < 0) {
        fprintf(stderr, "[FFSMOKE] audio: FAIL open\n"); return 1;
    }
    int aidx = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
    if (aidx < 0) { fprintf(stderr, "[FFSMOKE] audio: SKIP no audio stream\n"); return 2; }

    const AVCodec *dec = avcodec_find_decoder(fmt->streams[aidx]->codecpar->codec_id);
    AVCodecContext *ctx = avcodec_alloc_context3(dec);
    avcodec_parameters_to_context(ctx, fmt->streams[aidx]->codecpar);
    if (avcodec_open2(ctx, dec, NULL) < 0) {
        fprintf(stderr, "[FFSMOKE] audio: FAIL codec open\n"); return 1;
    }

    /* Resampler → 48 kHz / s16 / stereo (the /dev/audio sink format). */
    AVChannelLayout out_ch = AV_CHANNEL_LAYOUT_STEREO;
    SwrContext *swr = NULL;
    if (swr_alloc_set_opts2(&swr, &out_ch, AV_SAMPLE_FMT_S16, 48000,
                            &ctx->ch_layout, ctx->sample_fmt, ctx->sample_rate,
                            0, NULL) < 0 || swr_init(swr) < 0) {
        fprintf(stderr, "[FFSMOKE] audio: FAIL swr init\n"); return 1;
    }

    int fd = open("/dev/audio", O_WRONLY);
    if (fd < 0) { fprintf(stderr, "[FFSMOKE] audio: FAIL open /dev/audio\n"); return 1; }

    AVPacket *pkt = av_packet_alloc();
    AVFrame  *frm = av_frame_alloc();
    static short obuf[48000 * 2];         /* up to 1 s of stereo per convert */
    long fed_frames = 0, last_pos = 0;

    int rc = 0;
    for (;;) {
        if (rc != AVERROR_EOF) rc = next_frame(fmt, aidx, ctx, pkt, frm);
        if (rc < 0 && rc != AVERROR_EOF) {
            fprintf(stderr, "[FFSMOKE] audio: FAIL decode\n"); return 1;
        }
        /* After the decoder, flush the resampler's own delayed samples. */
        uint8_t *out = (uint8_t *)obuf;
        int got = swr_convert(swr, &out, 48000,
                              rc == AVERROR_EOF ? NULL : (const uint8_t **)frm->extended_data,
                              rc == AVERROR_EOF ? 0 : frm->nb_samples);
        if (got < 0) { fprintf(stderr, "[FFSMOKE] audio: FAIL resample\n"); return 1; }
        if (!got && rc == AVERROR_EOF) break;
        if (!got) continue;
        size_t want = (size_t)got * 4, done = 0;
        while (done < want) {
            ssize_t n = write(fd, (char *)obuf + done, want - done);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) { fprintf(stderr, "[FFSMOKE] audio: FAIL write\n"); return 1; }
            done += (size_t)n;
        }
        fed_frames += got;
        long pos = (long)syscall(SYS_AUDIO_POSITION);
        if (pos < last_pos || pos > fed_frames / 48) {
            fprintf(stderr, "[FFSMOKE] audio: FAIL invalid clock during write\n"); return 1;
        }
        last_pos = pos;
    }
    if (close(fd) < 0) { fprintf(stderr, "[FFSMOKE] audio: FAIL close\n"); return 1; }

    long fed_ms = fed_frames * 1000 / 48000;
    /* HDA close starts an asynchronous drain. Short clips may not even
     * start DMA until close. Allow three seconds without progress, with a
     * total limit based on the amount of audio still queued. */
    long now = now_ms(), stall = now + 3000;
    long deadline = stall + 2 * (fed_ms - last_pos);
    long final_pos = last_pos;
    const struct timespec delay = { .tv_nsec = 20000000 };
    while (now >= 0 && now < deadline && now < stall) {
        long pos = (long)syscall(SYS_AUDIO_POSITION);
        if (pos < final_pos || pos > fed_ms + HDA_TAIL_MS) {
            fprintf(stderr, "[FFSMOKE] audio: FAIL invalid clock (previous=%ld now=%ld fed=%ld)\n",
                    final_pos, pos, fed_ms);
            return 1;
        }
        if (pos > final_pos) stall = now + 3000;
        if (!last_pos) last_pos = pos;
        final_pos = pos;
        if (final_pos >= fed_ms) break;
        if (nanosleep(&delay, NULL) < 0 && errno != EINTR) break;
        now = now_ms();
    }
    fprintf(stderr, "[FFSMOKE] audio: codec=%s fed_ms=%ld clock_mid=%ld clock_final=%ld\n",
            dec->name, fed_ms, last_pos, final_pos);
    if (fed_ms < 500) { fprintf(stderr, "[FFSMOKE] audio: FAIL too little audio\n"); return 1; }
    if (last_pos <= 0) { fprintf(stderr, "[FFSMOKE] audio: FAIL clock never advanced\n"); return 1; }
    if (final_pos < fed_ms) {
        fprintf(stderr, "[FFSMOKE] audio: FAIL clock lagged (%ld < %ld)\n",
                final_pos, fed_ms);
        return 1;
    }
    fprintf(stderr, "[FFSMOKE] audio: PASS\n");
    return 0;
}

#define DEFAULT_MEDIA "/usr/share/ffsmoke/clip.mp4"

static int video_decode_test(const char *path);

int main(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "-probe") == 0)
        return probe(argc > 2 ? argv[2] : DEFAULT_MEDIA);
    if (argc > 1 && strcmp(argv[1], "-audio") == 0)
        return audio_clock_test(argc > 2 ? argv[2] : DEFAULT_MEDIA);

    /* No arg = the vigil-service invocation. Run BOTH stages on the staged
     * clip: video decode, then the A/V-clock test (skipped if the clip has no
     * audio track or there's no HDA). The harness boots with -device
     * intel-hda so the audio stage exercises the real sink + syscall 505. */
    const char *path = argc > 1 ? argv[1] : DEFAULT_MEDIA;
    int vrc = video_decode_test(path);
    if (vrc != 0) return vrc;
    int arc = audio_clock_test(path);
    return arc == 2 ? 0 : arc;            /* SKIP (no audio) is not a failure */
}

static int video_decode_test(const char *path)
{
    long t0 = now_ms();

    AVFormatContext *fmt = NULL;
    if (avformat_open_input(&fmt, path, NULL, NULL) < 0) {
        fprintf(stderr, "[FFSMOKE] FAIL: open_input\n"); return 1;
    }
    if (avformat_find_stream_info(fmt, NULL) < 0) {
        fprintf(stderr, "[FFSMOKE] FAIL: stream_info\n"); return 1;
    }
    int vidx = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
    if (vidx < 0) { fprintf(stderr, "[FFSMOKE] FAIL: no video stream\n"); return 1; }

    const AVCodec *dec = avcodec_find_decoder(fmt->streams[vidx]->codecpar->codec_id);
    AVCodecContext *ctx = avcodec_alloc_context3(dec);
    avcodec_parameters_to_context(ctx, fmt->streams[vidx]->codecpar);
    ctx->thread_count = 4;                    /* exercise pthread decode */
    if (avcodec_open2(ctx, dec, NULL) < 0) {
        fprintf(stderr, "[FFSMOKE] FAIL: codec open (%s)\n", dec ? dec->name : "?"); return 1;
    }

    AVPacket *pkt = av_packet_alloc();
    AVFrame  *frm = av_frame_alloc();
    long frames = 0;
    unsigned long rgbsum = 0;

    AVFrame *sample = av_frame_alloc();
    if (!sample) { fprintf(stderr, "[FFSMOKE] FAIL: sample allocation\n"); return 1; }
    int rc;
    while ((rc = next_frame(fmt, vidx, ctx, pkt, frm)) == 0) {
        /* Keep frame 30, or the last frame of a shorter clip. */
        if (++frames <= 30) {
            av_frame_unref(sample);
            av_frame_move_ref(sample, frm);
        }
    }
    if (rc != AVERROR_EOF) { fprintf(stderr, "[FFSMOKE] FAIL: video decode\n"); return 1; }
    if (frames == 0) { fprintf(stderr, "[FFSMOKE] FAIL: 0 frames\n"); return 1; }

    int w = sample->width, h = sample->height;
    struct SwsContext *sws = sws_getContext(w, h, sample->format, w, h,
                                            AV_PIX_FMT_BGRA, SWS_BILINEAR, NULL, NULL, NULL);
    uint8_t *dst[4];
    int ls[4];
    if (!sws || av_image_alloc(dst, ls, w, h, AV_PIX_FMT_BGRA, 32) < 0 ||
        sws_scale(sws, (const uint8_t *const *)sample->data, sample->linesize,
                  0, h, dst, ls) != h) {
        fprintf(stderr, "[FFSMOKE] FAIL: RGB conversion\n"); return 1;
    }
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w * 4; x++)
            rgbsum += dst[0][(long)y * ls[0] + x];
    av_freep(&dst[0]);
    sws_freeContext(sws);
    av_frame_free(&sample);
    av_frame_free(&frm);
    av_packet_free(&pkt);
    avcodec_free_context(&ctx);
    avformat_close_input(&fmt);

    fprintf(stderr, "[FFSMOKE] codec=%s %dx%d frames=%ld rgbsum=%lu decode_ms=%ld\n",
           dec->name, w, h, frames, rgbsum, now_ms() - t0);
    fprintf(stderr, "[FFSMOKE] PASS\n");
    return 0;
}
