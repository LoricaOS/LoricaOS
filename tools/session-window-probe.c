/* Test-image only. Build against the same development Glyph as Lumen.
 * Present two same-title windows after a pause, then exit once. */
#define _GNU_SOURCE
#include <lumen_client.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static void paint(lumen_window_t *window, int shade)
{
    memset(window->backbuf, shade, (size_t)window->h * window->stride * sizeof(uint32_t));
    lumen_window_present(window);
}

int main(void)
{
    signal(SIGPIPE,SIG_IGN);
    int fd = lumen_connect_retry();
    if (fd < 0) return 2;
    lumen_window_t *a = lumen_window_create(fd,"Probe",240,150);
    if (!a) return 3;
    dprintf(2,"[WINDOW-PROBE] created\n");
    sleep(1);
    paint(a,0x50);
    lumen_window_t *b = lumen_window_create(fd,"Probe",240,150);
    if (!b) return 4;
    paint(b,0x70);
    usleep(500000);
    lumen_window_destroy(b);
    lumen_window_destroy(a);
    close(fd);
    dprintf(2,"[WINDOW-PROBE] clean exit\n");
    return 0;
}
