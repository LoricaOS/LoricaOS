/* Decode the first block while Bastion loads the scene. Only a presentation
 * cue on stdin releases audio. A failed launch or closed pipe stays silent. */
#include "audio.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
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

/* Desktop events run in their own short-lived player. Aegis has one
 * output stream, so leave an active movie, Setup or boot chime alone. */
static int play_event(const char *event)
{
    static const char *const names[] = {
        "sign-in", "lock", "unlock", "sign-out", "screenshot", "error", NULL
    };
    int i = 0;
    while (names[i] && strcmp(event, names[i])) ++i;
    if (!names[i]) return 1;

    FILE *hda = fopen("/proc/hda", "r");
    if (!hda) return 0;
    char line[256];
    int idle = 0;
    while (fgets(line, sizeof line, hda))
        if (!strncmp(line, "idle played_ms=", 15)) { idle = 1; break; }
    fclose(hda);
    if (!idle) return 0;

    char path[128];
    snprintf(path, sizeof path, "/usr/share/loricaos/alpenglow/%s.mp3", event);
    int fd = open("/dev/audio", O_WRONLY);
    if (fd < 0) return 0;
    int rc = audio_play_file(fd, path);
    if (close(fd) || rc) return 1;
    dprintf(2, "[LUMEN] %s sound queued\n", event);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 2) return play_event(argv[1]);
    if (argc != 1) return 1;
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
