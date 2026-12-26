/* Decode the first block while Bastion loads the scene. Only a presentation
 * cue on stdin releases audio. A failed launch or closed pipe stays silent. */
#include "audio.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

static int play(void *context, int16_t *stereo, int frames)
{
    int *fd = context;
    if (*fd < 0) {
        char cue;
        ssize_t n;
        do n = read(STDIN_FILENO, &cue, 1); while (n < 0 && errno == EINTR);
        if (n != 1 || cue != 'R') return -1;
        *fd = open("/dev/audio", O_WRONLY);
        if (*fd < 0) return -1;
    }
    const char *p = (const char *)stereo;
    for (int left = frames * 4; left;) {
        ssize_t n = write(*fd, p, left);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        left -= n;
        p += n;
    }
    return 0;
}

int main(void)
{
    int fd = -1;
    int rc = audio_stream_file("/usr/share/startup.mp3", play, &fd);
    if (fd < 0) return 0;
    if (close(fd) || rc) {
        dprintf(2, "[BASTION] startup audio unavailable\n");
        return 1;
    }
    dprintf(2, "[BASTION] startup chime queued\n");
    return 0;
}
