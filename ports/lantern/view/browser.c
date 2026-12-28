/* Interactive WPEPlatform view. One window, one WebView, one GLib thread. */
#include "browser.h"
#include "stream.h"

#include <stdbool.h>
#include <stdio.h>

static WebKitWebView *page;
static WPEView *platform;
static struct frame_stream stream;
static int channel;
static lantern_msg location, error;
static bool failed, crashed, stalled;
static bool key_trace;
static gint64 next_alive, next_probe, probe_started;
static char retry_uri[sizeof location.text];
static unsigned navigation;

static bool https_url(const char *url)
{
    if (!url || g_ascii_strncasecmp(url, "https://", 8) || strpbrk(url, " \t\r\n"))
        return false;
    GUri *uri = g_uri_parse(url, G_URI_FLAGS_ENCODED, NULL);
    if (!uri) return false;
    bool valid = g_uri_get_host(uri) && *g_uri_get_host(uri);
    g_uri_unref(uri);
    return valid;
}

/* Coalesce notifications under backpressure. Send an error after its final
 * location. WebKit emits FINISHED even for a failed load. */
static void update_location(void)
{
    const char *uri = webkit_web_view_get_uri(page);
    if (!uri) return;
    location.type = L_LOCATION;
    /* A fast cached load may start and finish between two IPC ticks. */
    location.x = (int)navigation;
    location.value = (webkit_web_view_can_go_back(page) ? L_CAN_BACK : 0)
                   | (webkit_web_view_can_go_forward(page) ? L_CAN_FORWARD : 0)
                   | (!failed && webkit_web_view_is_loading(page) ? L_LOADING : 0);
    g_strlcpy(location.text, uri, sizeof location.text);
}

static void report_error(const char *message)
{
    fprintf(stderr, "[lantern-view] %s\n", message);
    failed = true;
    stream_reset(&stream);
    update_location();
    error.type = L_ERROR;
    g_strlcpy(error.text, message, sizeof error.text);
    error.text[strcspn(error.text, "\r\n")] = 0;
}

static void navigate(const char *url)
{
    if (!https_url(url)) {
        report_error("Please enter a valid HTTPS address");
        return;
    }
    fprintf(stderr, "[lantern-view] loading %s\n", url);
    webkit_web_view_load_uri(page, url);
}

static gboolean policy(WebKitWebView *view, WebKitPolicyDecision *decision,
                       WebKitPolicyDecisionType type, gpointer unused)
{
    (void)unused;
    const char *uri;
    bool notify = true;
    if (type == WEBKIT_POLICY_DECISION_TYPE_RESPONSE) {
        WebKitResponsePolicyDecision *response = WEBKIT_RESPONSE_POLICY_DECISION(decision);
        if (!webkit_response_policy_decision_is_main_frame_main_resource(response))
            return FALSE;
        uri = webkit_uri_response_get_uri(webkit_response_policy_decision_get_response(response));
    } else {
        WebKitNavigationAction *action = webkit_navigation_policy_decision_get_navigation_action(
            WEBKIT_NAVIGATION_POLICY_DECISION(decision));
        uri = webkit_uri_request_get_uri(webkit_navigation_action_get_request(action));
        /* Navigation actions can also describe a generated child frame.
         * Reject non-HTTPS navigations, but don't replace the whole page
         * with an error when an embedded frame requests about:blank. */
        notify = webkit_navigation_action_is_user_gesture(action) ||
                 webkit_navigation_action_is_redirect(action) ||
                 !g_strcmp0(uri, webkit_web_view_get_uri(view));
    }
    if (https_url(uri)) return FALSE; /* Keep the standard WebKit policy and TLS checks. */
    webkit_policy_decision_ignore(decision);
    if (notify) report_error("Lantern only opens HTTPS pages");
    return TRUE;
}

static gboolean load_failed(WebKitWebView *view, WebKitLoadEvent event,
                            const char *uri, GError *cause, gpointer unused)
{
    (void)view;
    (void)unused;
    if (g_error_matches(cause, WEBKIT_NETWORK_ERROR, WEBKIT_NETWORK_ERROR_CANCELLED)) {
        /* A replacement navigation cancels its predecessor. Suppress
         * the old FINISHED event without treating it as an HTTP error. */
        failed = true;
        update_location();
    } else {
        report_error(cause->message);
        /* WebKit can revert its active URI to the last committed page
         * after a provisional failure. Keep the failed address editable
         * and make Reload retry it, including after an initial DNS error. */
        if (event == WEBKIT_LOAD_STARTED && https_url(uri) && strlen(uri) < sizeof retry_uri) {
            g_strlcpy(retry_uri, uri, sizeof retry_uri);
            location.type = L_LOCATION;
            location.x = (int)navigation;
            g_strlcpy(location.text, uri, sizeof location.text);
        }
    }
    return TRUE;
}

static void terminated(WebKitWebView *view, WebKitWebProcessTerminationReason reason,
                       gpointer unused)
{
    (void)view;
    (void)unused;
    fprintf(stderr, "[lantern-view] Web process stopped (reason %d)\n", reason);
    crashed = true;
    if (!retry_uri[0] && https_url(location.text))
        g_strlcpy(retry_uri, location.text, sizeof retry_uri);
    report_error("Web process stopped. Reload to try again.");
}

static void location_changed(GObject *view, GParamSpec *spec, gpointer unused)
{
    (void)view;
    (void)spec;
    (void)unused;
    if (!failed) update_location();
}

static void history_changed(WebKitBackForwardList *list, WebKitBackForwardListItem *added,
                            GList *removed, gpointer unused)
{
    (void)list;
    (void)added;
    (void)removed;
    (void)unused;
    if (!failed) update_location();
}

/* WPE headless retains its committed buffer until the next render. Keep
 * only the newest one while Lumen owns the shared viewport. */
static WPEBufferSHM *latest;
static bool committed, have_shm;
static GCancellable *snapshot;
static int snapshot_generation;
static gint64 next_snapshot, snapshot_started;
static unsigned frames;
static void refresh(void);

static void cancel_snapshot(void)
{
    GCancellable *old = g_steal_pointer(&snapshot);
    snapshot_started = 0;
    if (old) {
        g_cancellable_cancel(old);
        g_object_unref(old);
    }
}

/* Save the current main resource without reissuing the page request.
 * The view's private profile is not the desktop user's home. The shell
 * receives only bytes and a file type, never a destination supplied by a site. */
static struct {
    GCancellable *request;
    guchar *bytes;
    gsize size;
    int kind;
    bool ready;
} document;

static int document_kind(const char *mime)
{
    if (!g_strcmp0(mime,"text/html")) return DOC_HTML;
    if (!g_strcmp0(mime,"text/plain")) return DOC_TEXT;
    if (!g_strcmp0(mime,"image/png")) return DOC_PNG;
    if (!g_strcmp0(mime,"image/jpeg")) return DOC_JPEG;
    if (!g_strcmp0(mime,"application/pdf")) return DOC_PDF;
    if (!g_strcmp0(mime,"application/json")) return DOC_JSON;
    return DOC_BINARY;
}

static void document_ready(GObject *source, GAsyncResult *result, gpointer unused)
{
    (void)unused;
    GError *error = NULL;
    gsize size = 0;
    guchar *data = webkit_web_resource_get_data_finish(WEBKIT_WEB_RESOURCE(source),result,
                                                       &size,&error);
    g_clear_object(&document.request);
    if (!page || error) { g_free(data); data = NULL; }
    g_clear_error(&error);
    if (page) {
        document.bytes = data;
        document.size = data ? size : 0;
        document.ready = true;
    }
}

static void save_page(unsigned id)
{
    if (document.request || document.ready) return;
    document.ready = true; /* Missing and failed loads never report success. */
    if (!committed || failed || id != navigation || webkit_web_view_is_loading(page)) return;
    WebKitWebResource *resource = webkit_web_view_get_main_resource(page);
    WebKitURIResponse *response = resource ? webkit_web_resource_get_response(resource) : NULL;
    if (!response || !https_url(webkit_uri_response_get_uri(response))) return;
    unsigned status = webkit_uri_response_get_status_code(response);
    if (status < 200 || status >= 300) return;
    guint64 size = webkit_uri_response_get_content_length(response);
    if (size != G_MAXUINT64 && size > L_CAPACITY) {
        document.size = L_CAPACITY+1;
        return;
    }
    document.kind = document_kind(webkit_uri_response_get_mime_type(response));
    document.request = g_cancellable_new();
    document.ready = false;
    webkit_web_resource_get_data(resource,document.request,document_ready,NULL);
}

static void load_changed(WebKitWebView *view, WebKitLoadEvent event, gpointer unused)
{
    (void)unused;
    if (event == WEBKIT_LOAD_STARTED) {
        ++navigation;
        retry_uri[0] = 0;
        stream_reset(&stream);
        failed = committed = have_shm = stalled = false;
        probe_started = 0;
        cancel_snapshot();
        error.type = 0;
        g_clear_object(&latest);
    }
    if (failed) return;
    update_location();
    fprintf(stderr, "[lantern-view] load event %d %s\n", event, location.text);
    if (event == WEBKIT_LOAD_COMMITTED || event == WEBKIT_LOAD_FINISHED) {
        committed = true;
        next_snapshot = g_get_monotonic_time() + 80000;
    }
    if (event == WEBKIT_LOAD_FINISHED) {
        WebKitWebResource *resource = webkit_web_view_get_main_resource(view);
        WebKitURIResponse *response = resource ? webkit_web_resource_get_response(resource) : NULL;
        unsigned status = response ? webkit_uri_response_get_status_code(response) : 0;
        fprintf(stderr, "[lantern-view] load finished (status %u) %s\n", status, location.text);
        if (status >= 400) {
            char message[64];
            snprintf(message, sizeof message, "HTTP response %u", status);
            report_error(message);
        } else {
            crashed = false;
            if (!stream.first) return;
            /* A process swap may finish loading before its first paint.
             * Request a visible snapshot now unless a buffer is ready. */
            fprintf(stderr, "[lantern-view] awaiting document %u (stream %d, snapshot %d)\n",
                    navigation, stream.state, snapshot != NULL);
            next_snapshot = 0;
            refresh();
        }
    }
}

static void rendered(WPEView *view, WPEBuffer *buffer, gpointer unused)
{
    (void)view;
    (void)unused;
    if (!committed || failed) return;
#ifdef LANTERN_FAULT_TEST
    /* Exercise the fallback even if WPE supplies an ARGB buffer. */
    return;
#endif
    have_shm = WPE_IS_BUFFER_SHM(buffer) &&
        wpe_buffer_get_width(buffer) == stream.width && wpe_buffer_get_height(buffer) == stream.height &&
        wpe_buffer_shm_get_format(WPE_BUFFER_SHM(buffer)) == WPE_PIXEL_FORMAT_ARGB8888;
    if (have_shm)
        g_set_object(&latest, WPE_BUFFER_SHM(buffer));
    else {
        g_clear_object(&latest);
        next_snapshot = 0;
    }
}

static void copy_frame(GBytes *bytes, size_t stride)
{
    gsize length = 0;
    const uint8_t *data = bytes ? g_bytes_get_data(bytes, &length) : NULL;
    if (stream_copy(&stream, data, length, stride))
        report_error("Invalid WPE pixel buffer");
}

static void snapshot_ready(GObject *object, GAsyncResult *async, gpointer id)
{
    GError *cause = NULL;
    WebKitImage *image = webkit_web_view_get_snapshot_finish(WEBKIT_WEB_VIEW(object), async, &cause);
    /* Cancellation can complete after a replacement page's first request. */
    if (GPOINTER_TO_UINT(id) != navigation) {
        g_clear_error(&cause);
        g_clear_object(&image);
        return;
    }
    g_clear_object(&snapshot);
    snapshot_started = 0;
    if (page && !failed && !have_shm &&
        snapshot_generation == stream.generation && stream.state == WRITABLE) {
        /* The content process can finish an old-size paint after the
         * platform has resized. Only publish the requested rectangle. */
        if (image && webkit_image_get_width(image) == stream.width &&
            webkit_image_get_height(image) == stream.height)
            copy_frame(webkit_image_as_bytes(image), webkit_image_get_stride(image));
        else if (!image && !webkit_web_view_is_loading(page))
            report_error(cause ? cause->message : "No WPE snapshot");
    }
    g_clear_error(&cause);
    g_clear_object(&image);
}

static void refresh(void)
{
    if (stream.state != WRITABLE || !committed || failed) return;
    if (latest) {
        copy_frame(wpe_buffer_shm_get_data(latest), wpe_buffer_shm_get_stride(latest));
        g_clear_object(&latest);
    } else if (!have_shm && !snapshot && g_get_monotonic_time() >= next_snapshot) {
        /* No usable platform buffer. Limit the asynchronous fallback to
         * one request in flight, sampling idle pages for timer changes. */
        snapshot = g_cancellable_new();
        snapshot_started = g_get_monotonic_time();
        snapshot_generation = stream.generation;
        next_snapshot = g_get_monotonic_time() + 250000;
        webkit_web_view_get_snapshot(page, WEBKIT_SNAPSHOT_REGION_VISIBLE,
            WEBKIT_SNAPSHOT_OPTIONS_NONE, snapshot, snapshot_ready, GUINT_TO_POINTER(navigation));
    }
}

static void dispatch(WPEEvent *event)
{
    wpe_view_event(platform, event);
    wpe_event_unref(event);
}

static void input(const lantern_msg *m)
{
    static WPEModifiers buttons;
    static int x = -1, y = -1;
    static unsigned logged[L_KEY + 1];
    guint32 time = (guint32)(g_get_monotonic_time() / 1000);
    WPEModifiers keys = ((m->mods & L_SHIFT) ? WPE_MODIFIER_KEYBOARD_SHIFT : 0) |
                        ((m->mods & L_CTRL) ? WPE_MODIFIER_KEYBOARD_CONTROL : 0) |
                        ((m->mods & L_ALT) ? WPE_MODIFIER_KEYBOARD_ALT : 0);
    if (m->type == L_KEY && key_trace) {
        fprintf(stderr, "[lantern-view] key %s value=%d keycode=%d\n",
                m->down ? "down" : "up", m->value, m->x);
    } else if (logged[m->type] < 4) {
        ++logged[m->type];
        if (m->type == L_KEY)
            fprintf(stderr, "[lantern-view] key %s\n", m->down ? "down" : "up");
        else if (m->type == L_SCROLL)
            fprintf(stderr, "[lantern-view] wheel %d,%d delta %d\n", m->x, m->y, m->value);
        else
            fprintf(stderr, "[lantern-view] %s %d,%d\n",
                    m->type == L_MOVE ? "move" :
                    m->down ? "button down" : "button up", m->x, m->y);
    }
    if (m->type == L_KEY) {
#ifdef LANTERN_FAULT_TEST
        if (!m->down && (m->value == 'v' || m->value == 'w' || m->value == 'h')) return;
        if (m->down && m->value == 'v') {
            fprintf(stderr, "[lantern-qa] injecting view exit\n");
            _exit(42);
        }
        if (m->down && (m->value == 'w' || m->value == 'h')) {
            WebKitUserMessage *fault = webkit_user_message_new(m->value == 'w' ? "exit" : "stall", NULL);
            webkit_web_view_send_message_to_page(page, fault, NULL, NULL, NULL);
            return;
        }
#endif
        if (m->value <= 0 || m->x < 0 || m->x > 767) return;
        dispatch(wpe_event_keyboard_new(m->down ? WPE_EVENT_KEYBOARD_KEY_DOWN : WPE_EVENT_KEYBOARD_KEY_UP,
            platform, WPE_INPUT_SOURCE_KEYBOARD, time, buttons | keys, m->x ? m->x + 8 : 0, m->value));
    } else {
        bool inside = m->x >= 0 && m->x < stream.width && m->y >= 0 && m->y < stream.height;
        if (inside && x < 0) {
            x = m->x;
            y = m->y;
            dispatch(wpe_event_pointer_move_new(WPE_EVENT_POINTER_ENTER, platform,
                WPE_INPUT_SOURCE_MOUSE, time, buttons | keys, x, y, 0, 0));
        }
        int dx = inside ? m->x - x : 0, dy = inside ? m->y - y : 0;
        x = inside ? m->x : -1;
        y = inside ? m->y : -1;
        if (m->type == L_MOVE) {
            dispatch(wpe_event_pointer_move_new(inside ? WPE_EVENT_POINTER_MOVE : WPE_EVENT_POINTER_LEAVE,
                platform, WPE_INPUT_SOURCE_MOUSE, time, buttons | keys, x, y, dx, dy));
        } else if (m->type == L_BUTTON) {
            if (m->value < 1 || m->value > 3 || (!inside && m->down)) return;
            unsigned mask = WPE_MODIFIER_POINTER_BUTTON1 << (m->value - 1);
            if (m->down) buttons |= mask;
            else buttons &= ~mask;
            unsigned count = m->down ? wpe_view_compute_press_count(platform, x, y, m->value, time) : 0;
            dispatch(wpe_event_pointer_button_new(m->down ? WPE_EVENT_POINTER_DOWN : WPE_EVENT_POINTER_UP,
                platform, WPE_INPUT_SOURCE_MOUSE, time, buttons | keys, m->value, x, y, count));
        } else if (inside && m->value) {
            dispatch(wpe_event_scroll_new(platform, WPE_INPUT_SOURCE_MOUSE, time, buttons | keys,
                                          0, -(double)m->value, FALSE, FALSE, x, y));
        }
    }
    next_snapshot = MIN(next_snapshot, g_get_monotonic_time() + 40000);
}

static int resize(void)
{
    g_clear_object(&latest);
    have_shm = false;
    next_snapshot = g_get_monotonic_time() + 80000;
    if (!resize_viewport(platform, stream.width, stream.height)) {
        fprintf(stderr, "[lantern-view] Could not resize WPE viewport\n");
        return -1;
    }
    fprintf(stderr, "[lantern-view] viewport %dx%d generation %d\n",
            stream.width, stream.height, stream.generation);
    return 0;
}

/* A static page need never repaint. An unhandled user message still
 * gets a reply from the page thread. This avoids evaluating scripts and
 * constructing JavaScriptCore values in the view on every probe. */
static void probe_done(GObject *object, GAsyncResult *result, gpointer id)
{
    GError *cause = NULL;
    WebKitUserMessage *reply = webkit_web_view_send_message_to_page_finish(
        WEBKIT_WEB_VIEW(object), result, &cause);
    if (page && GPOINTER_TO_UINT(id) == navigation &&
        (reply || g_error_matches(cause, WEBKIT_USER_MESSAGE_ERROR, WEBKIT_USER_MESSAGE_UNHANDLED_MESSAGE)))
        probe_started = 0;
    g_clear_object(&reply);
    g_clear_error(&cause);
}

static int watchdog(void)
{
    gint64 now = g_get_monotonic_time();
    if (now >= next_alive) {
        int rc = lantern_send(channel, &(lantern_msg){ .type=L_ALIVE });
        if (rc < 0) return -1;
        if (rc) next_alive = now + 2 * G_USEC_PER_SEC;
    }
    if (!committed || failed || webkit_web_view_is_loading(page)) return 0;
    if ((probe_started && now - probe_started >= 30 * G_USEC_PER_SEC) ||
        (snapshot_started && now - snapshot_started >= 30 * G_USEC_PER_SEC)) {
        stalled = true;
        g_strlcpy(retry_uri, location.text, sizeof retry_uri);
        report_error("Web process unresponsive. Reload to retry or close.");
    } else if (!probe_started && now >= next_probe) {
        probe_started = now;
        next_probe = now + 5 * G_USEC_PER_SEC;
        WebKitUserMessage *ping = webkit_user_message_new("LanternWatchdog", NULL);
        webkit_web_view_send_message_to_page(page, ping, NULL, probe_done,
                                             GUINT_TO_POINTER(navigation));
    }
    return 0;
}

/* Bound each input batch to leave time for WebKit IPC and drawing. */
static int pump(void)
{
    lantern_msg m;
    bool resizing = false;
    for (int i = 0; i < 32; ++i) {
        int rc = lantern_recv(channel, &m);
        if (rc < 0) return -1;
        if (!rc) break;
        /* Coalesce a burst of drag events. Apply the new bounds before
         * dispatching any input that was measured in those coordinates. */
        if (m.type == L_RESIZE) {
            if (stream_resize(&stream, &m)) return -1;
            resizing = true;
            continue;
        }
        if (resizing && m.type != L_ACK) {
            if (resize()) return -1;
            resizing = false;
        }
        switch (m.type) {
        case L_MOVE: case L_BUTTON: case L_SCROLL: case L_KEY: input(&m); break;
        case L_GO: navigate(m.text); break;
        case L_SAVE_PAGE: save_page(m.x); break;
        case L_BACK:
            if (webkit_web_view_can_go_back(page)) webkit_web_view_go_back(page);
            break;
        case L_FORWARD:
            if (webkit_web_view_can_go_forward(page)) webkit_web_view_go_forward(page);
            break;
        case L_RELOAD:
            if (failed && retry_uri[0]) {
                g_strlcpy(m.text, retry_uri, sizeof m.text);
                if (stalled) webkit_web_view_stop_loading(page);
                navigate(m.text);
            } else webkit_web_view_reload(page);
            break;
        case L_ACK:
            if (stream_ack(&stream)) return -1;
            break;
        case L_CLOSE: return 1;
        default: return -1;
        }
    }
    if (resizing && resize()) return -1;
    if (watchdog()) return -1;
    if (document.ready && stream.state == WRITABLE) {
        int rc = stream_document(&stream,channel,document.kind,document.bytes,document.size);
        if (rc <= 0) return rc;
        g_clear_pointer(&document.bytes,g_free);
        document.size = document.kind = 0;
        document.ready = false;
    }
    refresh();
    if (location.type) {
        int rc = lantern_send(channel, &location);
        if (rc <= 0) return rc;
        location.type = 0;
    }
    if (error.type) {
        int rc = lantern_send(channel, &error);
        if (rc <= 0) return rc;
        error.type = 0;
    }
    int first = stream.first;
    int sent = stream_send(&stream, channel);
    if (sent < 0) return -1;
    if (sent && (++frames <= 6 || first))
        fprintf(stderr, "[lantern-view] frame %u %dx%d (%s) document %u generation %d\n",
                frames, stream.width, stream.height, have_shm ? "WPE SHM" : "snapshot",
                navigation, stream.generation);
    return 0;
}

static int outcome = EXIT_FAILURE;
static gboolean tick(gpointer loop)
{
    int rc = pump();
    if (!rc) return G_SOURCE_CONTINUE;
    if (rc > 0) outcome = crashed ? EXIT_FAILURE : EXIT_SUCCESS;
    else fprintf(stderr, "[lantern-view] interactive channel closed or invalid\n");
    g_main_loop_quit(loop);
    return G_SOURCE_REMOVE;
}

int run_browser(WebKitWebView *view, GMainLoop *loop, const char *url, int fd, uint32_t *pixels)
{
    channel = fd;
    key_trace = !g_strcmp0(getenv("LANTERN_KEY_TRACE"), "1");
    page = view;
    platform = webkit_web_view_get_wpe_view(view);
    stream.pixels = pixels;
    stream.width = wpe_view_get_width(platform);
    stream.height = wpe_view_get_height(platform);
    g_signal_connect(view, "decide-policy", G_CALLBACK(policy), loop);
    g_signal_connect(view, "load-failed", G_CALLBACK(load_failed), loop);
    g_signal_connect(view, "web-process-terminated", G_CALLBACK(terminated), loop);
    g_signal_connect(view, "load-changed", G_CALLBACK(load_changed), loop);
    g_signal_connect(view, "notify::uri", G_CALLBACK(location_changed), loop);
    g_signal_connect(view, "notify::is-loading", G_CALLBACK(location_changed), loop);
    g_signal_connect(webkit_web_view_get_back_forward_list(view), "changed",
                     G_CALLBACK(history_changed), loop);
    g_signal_connect(platform, "buffer-rendered", G_CALLBACK(rendered), loop);
    WebKitSettings *settings = webkit_web_view_get_settings(view);
    /* Keep the history list without pinning the old site's page and
     * process in the back/forward cache. */
    webkit_settings_set_enable_page_cache(settings, FALSE);
    /* After a process swap the headless view can present only visible
     * snapshots. Keep wheel scrolling on the page thread so it updates
     * the same scroll position that those snapshots paint. Discrete
     * mouse ticks need no compositor-driven animation. */
    WebKitFeatureList *features = webkit_settings_get_all_features();
    WebKitFeature *threaded = webkit_feature_list_find(features, "ThreadedScrolling");
    if (threaded)
        webkit_settings_set_feature_enabled(settings, threaded, FALSE);
    webkit_feature_list_unref(features);
    webkit_settings_set_enable_smooth_scrolling(settings, FALSE);
    /* Leave focus to WPE and the actual field click. */
    g_timeout_add(16, tick, loop);
    navigate(url);
    g_main_loop_run(loop);
    /* Keep any remaining WebKit cleanup callbacks away from the shell
     * channel. A pending snapshot callback also checks page before use. */
    g_signal_handlers_disconnect_by_data(view, loop);
    g_signal_handlers_disconnect_by_data(webkit_web_view_get_back_forward_list(view), loop);
    g_signal_handlers_disconnect_by_data(platform, loop);
    g_clear_object(&latest);
    page = NULL;
    cancel_snapshot();
    if (document.request) g_cancellable_cancel(document.request);
    g_clear_object(&document.request);
    g_clear_pointer(&document.bytes,g_free);
    return outcome;
}
