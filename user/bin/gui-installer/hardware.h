#ifndef SETUP_HARDWARE_H
#define SETUP_HARDWARE_H
#include <lumen_client.h>
#include <controls.h>
enum { HW_OPEN=100, HW_LEFT, HW_RIGHT, HW_REFRESH, HW_EXPORT, HW_CLOSE };
void hardware_enter(void);
void hardware_leave(void);
void hardware_view(glyph_ui_t *u);
void hardware_input(glyph_ui_t *u,const lumen_event_t *event,int x,int y);
int hardware_tick(void);
int hardware_action(int control);
#endif
