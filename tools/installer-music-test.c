/* Run from the repo root. Link with user/lib/glyph/audio/audio.c and
 * -pthread -Iuser/lib/glyph -Iuser/lib/glyph/audio. */
#define _GNU_SOURCE
#include <assert.h>
#include <audio.h>
#include <media_gain.h>
#include <errno.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int no_codec, fail_write, frozen;
static atomic_int opens, closes, writes, loops, clock_reads, audible;
static long bytes;
static atomic_int diagnostic;
static long energy[2];

static FILE *probe(const char *path, const char *mode)
{
    assert(!strcmp(path, "/proc/hda"));
    static char codec[] = "codec 0 afg 1\n", absent[] = "no HDA codec\n";
    char *line = no_codec ? absent : codec;
    return fmemopen(line, strlen(line), mode);
}

static int device(const char *path, int flags)
{
    assert(!strcmp(path, "/dev/audio") && flags == (O_WRONLY | O_CLOEXEC));
    assert(opens == closes);
    ++opens;
    bytes = 0;
    return 42;
}

static int release(int fd)
{
    assert(fd == 42 && opens == closes + 1);
    ++closes;
    return 0;
}

static ssize_t emit(int fd, const void *data, size_t size)
{
    assert(fd == 42 && opens == closes + 1 && size);
    if (fail_write) { errno = EIO; return -1; }
    if (++writes % 17 == 1) { errno = EINTR; return -1; }
    if (size > 500) size = 500;   /* Force short writes. */
    if (diagnostic) {
        assert(size%4==0);
        const int16_t *pcm=data;
        for (size_t i=0;i<size/2;++i) energy[i%2]+=pcm[i]<0 ? -(int)pcm[i] : pcm[i];
    }
    const unsigned char *p = data;
    if (!audible) for (size_t i = 0; i < size; ++i) if (p[i]) { audible = 1; break; }
    bytes += size;
    return size;
}

static long position(int number)
{
    assert(number == 505);
    ++clock_reads;
    return frozen ? 0 : bytes / 192;
}

int glyph_media_volume(void) { return 100; }

static int decode(const char *path, audio_sink_t sink, void *context)
{
    assert(!strcmp(path, "/usr/share/loricaos/The-Far-Shore.mp3"));
    ++loops;
    return audio_stream_file("rootfs-desktop/usr/share/loricaos/The-Far-Shore.mp3", sink, context);
}

#define open device
#define close release
#define fopen probe
#define syscall position
#define write emit
#define audio_stream_file decode
#include "../user/bin/gui-installer/music.c"

#define WAIT_FOR(test) do { for (int i = 0; i < 3000 && !(test); ++i) usleep(2000); assert(test); } while (0)

static void unavailable(void)
{
    installer_music_start();
    WAIT_FOR(installer_music_state() == -1);
    installer_music_toggle();
    assert(installer_music_state() == -1);
    installer_music_stop();
    assert(opens == closes);
}

int main(void)
{
    alarm(20);   /* A stalled sink or a muted worker must never block exit. */
    no_codec = 1; unavailable();
    assert(!opens && !loops);
    no_codec = 0;
    fail_write = 1; unavailable();
    fail_write = 0;
    frozen = 1; unavailable();
    clock_reads = 0;
    installer_music_start();
    WAIT_FOR(clock_reads && audible);
    installer_music_toggle();
    WAIT_FOR(opens == closes);
    assert(installer_music_state() == 0);
    assert(!installer_music_channel(0) && !installer_music_channel(3));
    diagnostic=1;
    for (int ch=1;ch<=2;ch++) {
        energy[0]=energy[1]=0;
        assert(installer_music_channel(ch));
        assert(!installer_music_channel(3-ch));
        WAIT_FOR(installer_music_test()==ch+2);
        assert(bytes==48000*36/100*4 && energy[ch-1]>0 && !energy[2-ch]);
        assert(opens==closes && installer_music_state()==0);
    }
    fail_write=1;
    assert(installer_music_channel(1));
    WAIT_FOR(installer_music_test()==-1);
    assert(opens==closes);
    fail_write=0;
    diagnostic=0;
    int before = writes;
    installer_music_toggle();
    WAIT_FOR(writes > before && opens == closes + 1);
    assert(installer_music_state() == 1 && !installer_music_channel(1));
    installer_music_toggle();
    WAIT_FOR(opens == closes);
    installer_music_stop();
    frozen = loops = audible = 0;
    installer_music_start();
    WAIT_FOR(loops >= 2);
    installer_music_stop();
    assert(audible && opens == closes && installer_music_state() == -1);
    puts("Setup music passed (decode, loop, errors, stereo isolation, mute, resume, shutdown)");
}
