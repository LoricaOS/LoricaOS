/* WPE headless viewport for interactive browsing or a one-shot snapshot. */
#include "../interactive.h"
#include "browser.h"
#include "frame.h"

#include <wpe/webkit.h>
#include <wpe/headless/wpe-headless.h>

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static GMainLoop *loop;
static int width = L_WIDTH, height = L_HEIGHT;
static int channel = -1;
static int done, result = EXIT_FAILURE;

/* Aegis x86-64, matching the restricted launch in qa/native.c. Query only
 * our own table. Every expected right must occur exactly once. */
static int baseline_caps(void)
{
    enum { CAP_QUERY = 362, READ = 1, WRITE = 2, VFS_OPEN = 1,
           VFS_WRITE = 2, VFS_READ = 3, THREAD_CREATE = 9, IPC = 15 };
    struct { uint32_t kind, rights; } slots[64] = {0};
    unsigned expected[] = {
        [VFS_OPEN] = READ, [VFS_WRITE] = WRITE, [VFS_READ] = READ,
        [THREAD_CREATE] = READ, [IPC] = READ
    };
    if (syscall(CAP_QUERY, 0L, slots, sizeof slots) != 64)
        return 0;
    unsigned count = 0;
    for (unsigned i = 0; i < 64; ++i) {
        unsigned kind = slots[i].kind;
        if (!kind && !slots[i].rights) continue;
        if (kind >= G_N_ELEMENTS(expected) || !expected[kind] || slots[i].rights != expected[kind])
            return 0;
        expected[kind] = 0;
        ++count;
    }
    return count == 5;
}

/* The native QA fixture has exactly two resources. Verify both complete
 * inputs before presenting either. Keep these bytes for the lifetime of
 * the process so a subsequent file change cannot affect the streams. */
#define QA_URI "lantern://example.com/"
static struct {
    const char *uri, *file, *type, *sha256;
    uint8_t data[3001];
    size_t length;
    int served;
} resources[] = {
    { .uri = QA_URI, .file = "/lantern-site/index.html",
      .type = "text/html; charset=utf-8",
      .sha256 = "25ddf2c883e0d1958ea971d279a7e4f0fd446724ee3db7db19dadabd4a62e484" },
    { .uri = QA_URI "s.js", .file = "/lantern-site/s.js",
      .type = "application/javascript; charset=utf-8",
      .sha256 = "535ef2c3425a9d1214bcd1a8d5430d904444135e48a4f113ba1e6f6e29925b0a" }
};
static int use_site;

static int read_site(void)
{
    const char *pinned = getenv("LANTERN_PINNED");
    if (pinned && strcmp(pinned, "1")) return -1;
    for (size_t i = 0; i < G_N_ELEMENTS(resources); ++i) {
        char path[256];
        int len = snprintf(path, sizeof path, "%s%s", pinned ? "" : LANTERN_RUNTIME, resources[i].file);
        if (len < 0 || (size_t)len >= sizeof path) return -1;
        FILE *input = fopen(path, "rb");
        if (!input) return -1;
        size_t n = fread(resources[i].data, 1, sizeof resources[i].data, input);
        int complete = feof(input) && !ferror(input);
        if (fclose(input) || !complete || !n || n >= sizeof resources[i].data) return -1;
        char *digest = g_compute_checksum_for_data(G_CHECKSUM_SHA256, resources[i].data, n);
        int match = digest && !strcmp(digest, resources[i].sha256);
        g_free(digest);
        if (!match) return -1;
        resources[i].length = n;
    }
    return 0;
}

static void serve_site(WebKitURISchemeRequest *request, gpointer unused)
{
    (void)unused;
    const char *uri = webkit_uri_scheme_request_get_uri(request);
    for (size_t i = 0; i < G_N_ELEMENTS(resources); ++i) {
        if (!uri || strcmp(uri, resources[i].uri)) continue;
        GInputStream *stream = g_memory_input_stream_new_from_data(
            resources[i].data, resources[i].length, NULL);
        resources[i].served = 1;
        fprintf(stderr, "[lantern-view] served %s %s\n", uri, resources[i].sha256);
        webkit_uri_scheme_request_finish(request, stream, resources[i].length, resources[i].type);
        g_object_unref(stream);
        return;
    }
    GError *error = g_error_new_literal(G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "Unknown QA resource");
    webkit_uri_scheme_request_finish_error(request, error);
    g_error_free(error);
}

static void fail(const char *format, ...)
{
    if (done)
        return;
    done = 1;
    char message[240];
    va_list args;
    va_start(args, format);
    vsnprintf(message, sizeof message, format, args);
    va_end(args);
    message[strcspn(message, "\r\n")] = 0;
    fprintf(stderr, "[lantern-view] %s\n", message);
    if (channel >= 0) {
        lantern_msg error = { .type = L_ERROR };
        g_strlcpy(error.text, message, sizeof error.text);
        lantern_send(channel, &error);
    } else if (publish_error(ERROR_PATH, message))
        perror("[lantern-view] error output");
    if (loop)
        g_main_loop_quit(loop);
}

static void snapshot_ready(GObject *object, GAsyncResult *async, gpointer unused)
{
    (void)unused;
    GError *error = NULL;
    WebKitImage *image = webkit_web_view_get_snapshot_finish(WEBKIT_WEB_VIEW(object), async, &error);
    if (!image) {
        fail("Snapshot failed: %s", error ? error->message : "No WebKit image");
        g_clear_error(&error);
        return;
    }
    if (!done) {
        int w = webkit_image_get_width(image);
        int h = webkit_image_get_height(image);
        GBytes *bytes = webkit_image_as_bytes(image); /* borrowed */
        gsize length = 0;
        const uint8_t *data = bytes ? g_bytes_get_data(bytes, &length) : NULL;
        if (w != width || h != height)
            fail("Unexpected viewport %dx%d (wanted %dx%d)", w, h, width, height);
        else if (publish_frame(FRAME_PATH, w, h, data, length, webkit_image_get_stride(image)))
            fail("Frame output failed: %s", strerror(errno));
        else {
            fprintf(stderr, "[lantern-view] WPE snapshot %dx%d ready\n", w, h);
            done = 1;
            result = EXIT_SUCCESS;
            g_main_loop_quit(loop);
        }
    }
    g_object_unref(image);
}

static gboolean failed(WebKitWebView *view, WebKitLoadEvent event,
                       const char *uri, GError *error, gpointer unused)
{
    (void)view;
    (void)event;
    (void)uri;
    (void)unused;
    fail("Load failed: %s", error->message);
    return TRUE;
}

static void terminated(WebKitWebView *view, WebKitWebProcessTerminationReason reason, gpointer unused)
{
    (void)view;
    (void)unused;
    fail("Web process terminated (reason %d)", reason);
}

static void load_changed(WebKitWebView *view, WebKitLoadEvent event, gpointer unused)
{
    (void)unused;
    if (done)
        return;
    fprintf(stderr, "[lantern-view] load event %d\n", event);
    if (event != WEBKIT_LOAD_FINISHED)
        return;
    if (use_site && (!resources[0].served || !resources[1].served)) {
        fail("Incomplete Example Domain load");
        return;
    }

    WebKitWebResource *resource = webkit_web_view_get_main_resource(view);
    WebKitURIResponse *response = resource ? webkit_web_resource_get_response(resource) : NULL;
    unsigned status = response ? webkit_uri_response_get_status_code(response) : 0;
    const char *uri = webkit_web_view_get_uri(view);
    if (uri && (g_str_has_prefix(uri, "http://") || g_str_has_prefix(uri, "https://"))
            && (status < 200 || status >= 300)) {
        fail("HTTP response %u", status);
        return;
    }
    fprintf(stderr, "[lantern-view] load finished (status %u), requesting snapshot\n", status);
    webkit_web_view_get_snapshot(view, WEBKIT_SNAPSHOT_REGION_VISIBLE,
                                 WEBKIT_SNAPSHOT_OPTIONS_NONE, NULL, snapshot_ready, NULL);
}

static gboolean timeout(gpointer unused)
{
    (void)unused;
    fail("Timed out loading or rendering page");
    return G_SOURCE_REMOVE;
}

static gboolean cancelled(gpointer unused)
{
    (void)unused;
    if (access(CANCEL_PATH, F_OK))
        return G_SOURCE_CONTINUE;
    fail("Preview cancelled");
    return G_SOURCE_REMOVE;
}

static gboolean finish_shutdown(gpointer loop)
{
    g_main_loop_quit(loop);
    return G_SOURCE_REMOVE;
}

static int dimension(const char *s)
{
    char *end;
    long value = strtol(s, &end, 10);
    return !*end && value > 0 && value <= 4096 ? (int)value : 0;
}

int main(int argc, char **argv)
{
    const char *native = getenv("LANTERN_AEGIS_QA");
    const char *interactive = getenv("LANTERN_INTERACTIVE");
#ifdef LANTERN_FAULT_TEST
    if (!interactive || g_strcmp0(getenv("LANTERN_FAULT_TEST"), "1")) return EXIT_FAILURE;
#endif
    uint32_t *pixels = NULL;
    if (native || interactive) {
        if ((native && interactive) || strcmp(native ? native : interactive, "1") || !baseline_caps()) {
            fprintf(stderr, "[lantern-view] Aegis capability check failed\n");
            return EXIT_FAILURE;
        }
        fprintf(stderr, "[lantern-view] Aegis baseline verified (5 capabilities)\n");
    }
    if (interactive) {
        channel = lantern_channel();
        if (channel < 0) {
            perror("[lantern-view] interactive channel");
            return EXIT_FAILURE;
        }
        pixels = lantern_pixels(1);
        if (!pixels) {
            fail("Cannot map viewport: %s", strerror(errno));
            return EXIT_FAILURE;
        }
    } else if ((unlink(FRAME_PATH) && errno != ENOENT) || (unlink(ERROR_PATH) && errno != ENOENT)) {
        perror("[lantern-view] stale output");
        return EXIT_FAILURE;
    }
    if ((argc != 2 && argc != 4) || !*argv[1]) {
        fail("Usage: lantern-view URL [width height]");
        return EXIT_FAILURE;
    }
    if (argc == 4) {
        width = dimension(argv[2]);
        height = dimension(argv[3]);
    }
    if (interactive ? !lantern_size(width, height) : !frame_fits(width, height)) {
        fail("Invalid or oversized viewport");
        return EXIT_FAILURE;
    }
    use_site = !strcmp(argv[1], QA_URI);
    if (use_site != (native != NULL)) {
        fail("Native QA requires its fixed site and Aegis launch profile");
        return EXIT_FAILURE;
    }
    /* A missing helper causes a fatal launch error inside the packaged
     * engine. Diagnose incomplete test media before constructing a WebView. */
    if (use_site || interactive) {
        const char *helpers[] = {
            "/usr/lib/x86_64-linux-gnu/wpe-webkit-2.0/WPEWebProcess",
            "/usr/lib/x86_64-linux-gnu/wpe-webkit-2.0/WPENetworkProcess",
        };
        for (size_t i = 0; i < G_N_ELEMENTS(helpers); ++i) {
            if (access(helpers[i], X_OK)) {
                fail("Missing WebKit helper %s", helpers[i]);
                return EXIT_FAILURE;
            }
        }
    }
    if (use_site && read_site()) {
        fail("Missing or changed Example Domain content");
        return EXIT_FAILURE;
    }

    if (getenv("LANTERN_LAUNCHED")) {
        char *cache = g_build_filename(g_get_user_cache_dir(), "fontconfig", NULL);
        if (mkdir(cache, 0700) && errno != EEXIST) perror("[lantern-view] font cache");
        g_free(cache);
    }
    setenv("WEBKIT_SKIA_ENABLE_CPU_RENDERING", "1", 1);
    fprintf(stderr, "[lantern-view] WPE %u.%u.%u, headless %dx%d\n",
            webkit_get_major_version(), webkit_get_minor_version(), webkit_get_micro_version(),
            width, height);
    loop = g_main_loop_new(NULL, FALSE);
    WPEDisplay *display = wpe_display_headless_new();
    if (!display) {
        fail("Could not create WPE headless display");
        g_main_loop_unref(loop);
        return EXIT_FAILURE;
    }
    fprintf(stderr, "[lantern-view] creating WebView\n");
    if (use_site)
        webkit_web_context_register_uri_scheme(webkit_web_context_get_default(),
                                               "lantern", serve_site, NULL, NULL);
    /* Own the interactive process pool so cached content helpers can
     * shut down when the last view goes away. The fixture scheme lives
     * on the default context and stays isolated from normal navigation. */
    WebKitWebContext *context = interactive ? webkit_web_context_new() :
        g_object_ref(webkit_web_context_get_default());
    /* Configure the pool before creating its first page or helper. Keep
     * process swaps, but don't retain idle site processes for reuse. */
    if (interactive)
        webkit_web_context_set_cache_model(context, WEBKIT_CACHE_MODEL_DOCUMENT_VIEWER);
#ifdef LANTERN_FAULT_TEST
    webkit_web_context_set_web_process_extensions_directory(context, "/lib/lantern/qa");
#endif
    WebKitNetworkSession *session = webkit_network_session_new_ephemeral();
    WebKitWebView *view = g_object_new(WEBKIT_TYPE_WEB_VIEW,
                                      "web-context", context, "display", display,
                                      "network-session", session, NULL);
    g_object_unref(context);
    g_object_unref(session);
    g_object_unref(display);
    WPEView *platform = view ? webkit_web_view_get_wpe_view(view) : NULL;
    if (!resize_viewport(platform, width, height)) {
        fail("Could not resize WPE headless viewport");
    } else if (interactive) {
        result = run_browser(view, loop, argv[1], channel, pixels);
        munmap(pixels, L_CAPACITY);
        close(channel);
    } else {
        g_signal_connect(view, "load-failed", G_CALLBACK(failed), NULL);
        g_signal_connect(view, "web-process-terminated", G_CALLBACK(terminated), NULL);
        g_signal_connect(view, "load-changed", G_CALLBACK(load_changed), NULL);
        g_timeout_add_seconds(90, timeout, NULL);
        if (getenv("LANTERN_LAUNCHED"))
            g_timeout_add(200, cancelled, NULL);
        fprintf(stderr, "[lantern-view] loading URL\n");
        webkit_web_view_load_uri(view, argv[1]);
        if (!done)
            g_main_loop_run(loop);
    }
    g_clear_object(&view);
    if (interactive) {
        /* WebKit queues the page close on the next main-loop turn. Give
         * it a bounded interval to dispatch close and handle replies
         * after the window has already gone away. GLib owns child waits. */
        g_timeout_add(750, finish_shutdown, loop);
        g_main_loop_run(loop);
    }
    g_main_loop_unref(loop);
    return result;
}
