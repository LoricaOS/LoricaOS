#ifndef LANTERN_BROWSER_H
#define LANTERN_BROWSER_H

#include <wpe/webkit.h>
#include <stdint.h>

/* WebKit returns FALSE when asked to resize a toplevel to its current
 * size. That is a valid request after a coalesced maximize/restore. */
static inline gboolean resize_viewport(WPEView *view, int width, int height)
{
    WPEToplevel *window = view ? wpe_view_get_toplevel(view) : NULL;
    return window && ((wpe_view_get_width(view) == width && wpe_view_get_height(view) == height)
                   || wpe_toplevel_resize(window, width, height));
}

int run_browser(WebKitWebView *view, GMainLoop *loop, const char *url, int fd, uint32_t *pixels);

#endif
