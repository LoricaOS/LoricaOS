/* Built only for the restricted local recovery image. Run on the web
 * process main thread. No supervisor, signals or extra capabilities. */
#include <wpe/webkit-web-process-extension.h>
#include <stdio.h>
#include <unistd.h>

static gboolean message(WebKitWebPage *page, WebKitUserMessage *request, gpointer unused)
{
    (void)page;
    (void)unused;
    const char *name = webkit_user_message_get_name(request);
    if (!g_strcmp0(name, "exit")) {
        fprintf(stderr, "[lantern-qa] injecting web exit pid=%d\n", getpid());
        _exit(42);
    }
    if (g_strcmp0(name, "stall")) return FALSE;
    fprintf(stderr, "[lantern-qa] injecting web stall\n");
    g_usleep(55 * G_USEC_PER_SEC);
    fprintf(stderr, "[lantern-qa] web stall ended\n");
    webkit_user_message_send_reply(request, webkit_user_message_new("awake", NULL));
    return TRUE;
}

static void created(WebKitWebProcessExtension *extension, WebKitWebPage *page, gpointer unused)
{
    (void)extension;
    (void)unused;
    g_signal_connect(page, "user-message-received", G_CALLBACK(message), NULL);
}

G_MODULE_EXPORT void webkit_web_process_extension_initialize(WebKitWebProcessExtension *extension)
{
    g_signal_connect(extension, "page-created", G_CALLBACK(created), NULL);
}
