/* Diskless desktop test only. Two windows of one ordinary service-tier
 * client, deliberately indistinguishable by title across launches. */
#include <lumen_client.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static lumen_window_t *windows[2];
static char edits[3] = "--";

static void paint(int i)
{
    lumen_window_t *w = windows[i];
    memset(w->backbuf, edits[i] == '-' ? 0x50 + i*32 : 0xb0 + i*32,
           (size_t)w->h * w->stride * sizeof(uint32_t));
    lumen_window_present(w);
}

static void report(const char *event, int i)
{
    dprintf(2,"[ACTION] pid=%d %s window=%d open=%d edits=%s\n",getpid(),event,i,
            !!windows[0] + !!windows[1],edits);
}

int main(void)
{
    signal(SIGPIPE,SIG_IGN);
    int fd = lumen_connect_retry();
    if (fd < 0) return 2;
    for (int i = 0; i < 2; ++i) {
        windows[i] = lumen_window_create(fd,"Draft",340,180);
        if (!windows[i]) return 3;
        paint(i);
    }
    report("ready",1);
    int mode = 0, reviewing = -1;
    while (windows[0] || windows[1]) {
        lumen_event_t ev;
        if (lumen_wait_event(fd,&ev,-1) != 1) return 4;
        if (ev.type != LUMEN_EV_CLOSE_REQUEST && ev.type != LUMEN_EV_KEY) continue;
        int i = windows[0] && windows[0]->id == ev.window_id ? 0 : 1;
        if (!windows[i] || windows[i]->id != ev.window_id) return 5;
        if (ev.type == LUMEN_EV_CLOSE_REQUEST) {
            if (reviewing >= 0) return 6; /* second close behind a prompt */
            if (edits[i] != '-') {
                reviewing = i;
                report("review",i);
                paint(i);
            } else if (mode == 'h') {
                report("stalled",i);
                for (;;) sleep(60);
            } else if (mode) {
                /* Only the first requested window delays. Both stay open
                 * unless the test explicitly asks for replacement. */
                report("waiting",i);
                sleep(mode == 's' ? 1 : 8);
                if (mode == 'x') {
                    lumen_window_destroy(windows[1]);
                    windows[1] = lumen_window_create(fd,"Draft",340,180);
                    if (!windows[1]) return 7;
                    paint(1);
                    report("replaced",1);
                } else {
                    paint(i);
                    report("recovered",i);
                }
                mode = 0;
                /* Consume the second close from the same request. */
                if (lumen_wait_event(fd,&ev,1500) != 1 ||
                    ev.type != LUMEN_EV_CLOSE_REQUEST || ev.window_id == windows[i]->id)
                    return 8;
            } else {
                lumen_window_destroy(windows[i]);
                windows[i] = NULL;
                report("closed",i);
            }
            continue;
        }
        int key = ev.key.keycode;
        if (key == 27 && reviewing == i) {
            reviewing = -1;
            report("cancelled",i);
        } else if (key == 'p') {
            report("pong",i);
        } else if (key == 'd' || key == 'c') {
            strcpy(edits,key == 'd' ? "ab" : "--");
            for (int j = 0; j < 2; ++j) {
                if (!windows[j] || lumen_window_modified(windows[j],key == 'd')) return 9;
                paint(j);
            }
            report("edited",i);
        } else if (key == 's' || key == 'r' || key == 'x' || key == 'h') {
            mode = key;
            report("armed",i);
        }
    }
    close(fd);
    report("exit",-1);
    return 0;
}
