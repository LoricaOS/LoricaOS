#ifndef INSTALLER_MUSIC_H
#define INSTALLER_MUSIC_H

/* Called on the UI thread. Stop before closing Setup or entering login. */
void installer_music_start(void);
void installer_music_toggle(void);
void installer_music_stop(void);
int installer_music_state(void);   /* 1 playing, 0 muted, -1 unavailable */

int installer_music_channel(int channel); /* 1 left, 2 right, while muted */
int installer_music_test(void); /* requested channel, completed = 3/4, error = -1 */
#endif
