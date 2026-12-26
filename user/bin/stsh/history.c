#include "stsh.h"

static char s_entries[HIST_SIZE][LINE_SIZE];
static int  s_head;       /* next write slot */
static int  s_count;      /* total entries stored */
static int  s_privileged = 1; /* no disk writes before interactive init */

static void
hist_path(char *buf, int buflen)
{
    const char *home = env_get("HOME");
    if (!home || !home[0])
        home = "/";
    snprintf(buf, buflen, "%s/.stsh_history", home);
}

/*
 * hist_init — load history from disk if not privileged.
 */
void
hist_init(int privileged)
{
    s_head       = 0;
    s_count      = 0;
    s_privileged = privileged;

    if (privileged)
        return;

    char path[256];
    hist_path(path, sizeof(path));

    FILE *f = fopen(path, "r");
    if (!f)
        return;

    /* Use the REPL's own continuation rules to reload a compound command as
     * a single entry. Ignore an interrupted final record. */
    char line[LINE_SIZE + 1];
    size_t used = 0;
    while (fgets(line + used, sizeof(line) - used, f)) {
        used += strlen(line + used);
        if (used == LINE_SIZE && line[used - 1] != '\n') {
            int ch;
            while ((ch = fgetc(f)) != EOF && ch != '\n') {}
            used = 0;
            continue;
        }
        if (sh_incomplete(line)) {
            if (used == LINE_SIZE) used = 0;
            continue;
        }
        hist_add(line);
        used = 0;
    }
    fclose(f);
}

/*
 * hist_add — add entry, suppress consecutive duplicates.
 */
void
hist_add(const char *line)
{
    /* The parser includes a terminating newline, the editor and history
     * file supply their own. Never recall the truncated start of a command. */
    size_t len = strlen(line);
    if (len && line[len - 1] == '\n') --len;
    if (!len || len >= LINE_SIZE) return;
    const char *last = hist_get(1);
    if (last && strlen(last) == len && !memcmp(last, line, len)) return;

    memcpy(s_entries[s_head], line, len);
    s_entries[s_head][len] = '\0';
    s_head = (s_head + 1) % HIST_SIZE;
    if (s_count < HIST_SIZE) ++s_count;
}

/* 1 is the most recent completed command. Offset zero is the editor draft. */
const char *
hist_get(int offset)
{
    if (offset < 1 || offset > s_count) return NULL;
    return s_entries[(s_head + HIST_SIZE - offset) % HIST_SIZE];
}

/*
 * hist_save — write history to disk if not privileged.
 */
void
hist_save(void)
{
    if (s_privileged)
        return;

    char path[256];
    hist_path(path, sizeof(path));

    FILE *f = fopen(path, "w");
    if (!f)
        return;

    /* Write oldest to newest */
    int start = (s_count < HIST_SIZE) ? 0 : s_head;
    for (int i = 0; i < s_count; i++) {
        int idx = (start + i) % HIST_SIZE;
        fprintf(f, "%s\n", s_entries[idx]);
    }
    fclose(f);
}
