#include "stsh.h"

#define MAX_CANDIDATES 64

struct matches {
    char *name[MAX_CANDIDATES];
    int n, more;
};

static void
add(struct matches *m, const char *name)
{
    for (int i = 0; i < m->n; ++i)
        if (!strcmp(m->name[i], name)) return;
    if (m->n == MAX_CANDIDATES || !(m->name[m->n] = strdup(name)))
        m->more = 1;
    else
        ++m->n;
}

static void
scan(struct matches *m, const char *dir, const char *base, int commands)
{
    DIR *d = opendir(dir);
    if (!d) return;
    size_t n = strlen(base);
    struct dirent *ent;
    while (!m->more && (ent = readdir(d))) {
        const char *name = ent->d_name;
        if (strncmp(name, base, n) || (*name == '.' && *base != '.') ||
            !strcmp(name, ".") || !strcmp(name, "..") || strpbrk(name, "\n\r\t"))
            continue;
        if (commands) {
            char path[512];
            struct stat st;
            if (snprintf(path, sizeof(path), "%s/%s", dir, name) >= (int)sizeof(path)
                || stat(path, &st) || !S_ISREG(st.st_mode) || access(path, X_OK))
                continue;
        }
        add(m, name);
    }
    closedir(d);
}

static int
compare_names(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

/* Track escaped whitespace and separators without expanding the command.
 * Never evaluate substitutions just because the user pressed Tab. */
void
complete(char *buf, int *pos, int *len, int capacity)
{
    int first = 1, used = 0, quote = 0;
    char word[LINE_SIZE];
    for (int i = 0; i < *pos; ++i) {
        int c = buf[i];
        if (c == '\\' && quote != '\'' && i + 1 < *pos) {
            word[used++] = buf[++i];
        } else if (quote) {
            if (c == quote) quote = 0;
            else word[used++] = c;
        } else if (c == '\'' || c == '"') {
            quote = c;
        } else if (c == ' ' || c == '\t') {
            if (used) first = 0;
            used = 0;
        } else if (strchr("|;&<>", c)) {
            used = 0;
            first = c != '<' && c != '>';
        } else {
            word[used++] = c;
        }
    }
    word[used] = '\0';
    struct matches m = {0};
    char dir[LINE_SIZE] = ".";
    char *slash = strrchr(word, '/');
    const char *base = slash ? slash + 1 : word;
    int blen = (int)strlen(base);
    int commands = first && !slash;
    if (commands) {
        for (int i = 0; sh_builtins[i]; ++i)
            if (!strncmp(sh_builtins[i], base, blen)) add(&m, sh_builtins[i]);
        const char *path = env_get("PATH");
        if (!path || !*path) path = "/bin:/usr/bin";
        while (*path && !m.more) {
            size_t n = strcspn(path, ":");
            if (n && n < sizeof(dir)) {
                memcpy(dir, path, n);
                dir[n] = '\0';
                scan(&m, dir, base, 1);
            }
            path += n;
            if (*path) ++path;
        }
    } else {
        if (slash) {
            int n = (int)(slash - word);
            if (!n) strcpy(dir, "/");
            else if (!quote && word[0] == '~' && word[1] == '/') {
                const char *home = env_get("HOME");
                if (!home || snprintf(dir, sizeof(dir), "%s%.*s", home, n-1, word+1)
                    >= (int)sizeof(dir)) return;
            } else {
                memcpy(dir, word, n);
                dir[n] = '\0';
            }
        }
        scan(&m, dir, base, 0);
    }
    if (!m.n) return;
    qsort(m.name, m.n, sizeof(m.name[0]), compare_names);
    const char *match = m.name[0];
    int common = blen;
    while (!m.more && match[common] && match[common] == m.name[m.n-1][common])
        ++common;

    if (m.n > 1 && common == blen) {
        /* Show choices only when Tab couldn't extend the prefix. */
        write(STDOUT_FILENO, "\n", 1);
        for (int i = 0; i < m.n; ++i) {
            write(STDOUT_FILENO, m.name[i], strlen(m.name[i]));
            write(STDOUT_FILENO, "  ", 2);
        }
        if (m.more) write(STDOUT_FILENO, "...", 3);
        write(STDOUT_FILENO, "\n", 1);
    } else if (!m.more) {
        char insert[LINE_SIZE * 2 + 2];
        int n = 0;
        for (int i = blen; i < common; ++i) {
            char c = match[i];
            if (quote == '\'' && c == '\'') goto done;
            if ((!quote && strchr(" \\'\"$`*?[]|;&()<>#~", c)) ||
                (quote == '"' && strchr("\\\"$`", c))) insert[n++] = '\\';
            insert[n++] = c;
        }
        if (m.n == 1) {
            char path[LINE_SIZE + 256];
            struct stat st;
            int is_dir = !commands &&
                snprintf(path, sizeof(path), "%s/%s", dir, match) < (int)sizeof(path)
                && stat(path, &st) == 0 && S_ISDIR(st.st_mode);
            if (is_dir) {
                if (buf[*pos] != '/') insert[n++] = '/';
            } else if (!buf[*pos]) {
                if (quote) insert[n++] = (char)quote;
                insert[n++] = ' ';
            }
        }
        if (*len + n < capacity) {
            memmove(buf + *pos + n, buf + *pos, *len - *pos + 1);
            memcpy(buf + *pos, insert, n);
            *pos += n;
            *len += n;
        }
    }
done:
    for (int i = 0; i < m.n; ++i) free(m.name[i]);
}
