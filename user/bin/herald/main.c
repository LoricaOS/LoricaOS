/*
 * herald — LoricaOS package manager.
 *
 * A herald bears trusted, signed software from beyond the walls. It verifies a
 * package's ECDSA-P256/SHA-256 signature against a baked-in trusted key,
 * extracts its /apps bundle into place, installs its capability policy, and
 * records it in a local database. No software enters the system unless its
 * signature verifies — and the authority to mutate the system app tree is an
 * unforgeable kernel capability (CAP_KIND_INSTALL) held only by herald in an
 * authenticated admin session.
 *
 * Usage:
 *   herald install <file.hpkg>     verify, extract, register
 *   herald upgrade [id]            upgrade one or all installed packages
 *   herald verify  <file.hpkg>     signature check only (no install)
 *   herald info    <file.hpkg|id>  print a package's manifest / installed info
 *   herald list                    list installed packages
 *   herald remove  <id>            uninstall a package
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/syscall.h>

#include "tar.h"
#include "verify.h"
#include "manifest.h"
#include "db.h"
#include "net.h"
#include "repo.h"
#include "transaction.h"
#include "install_elevate.h"
#include "trusted_key.h"   /* static const unsigned char herald_trusted_key[65] */

#define HERALD_CACHE_DIR "/var/lib/herald/cache"
#define HERALD_MAX_INSTALL 64
#define HERALD_ANCHORS_FILE "/etc/aegis/anchors"
#define SYS_INSTALL_COMMIT 516   /* kernel: reload cap policy + anchors, no reboot */

static const char *staged_db = HERALD_TXN_STAGE HERALD_DB_PATH;

/* ---- helpers ---------------------------------------------------------- */

/* Read an entire file into a malloc'd buffer. Caller frees *out. */
static int read_file(const char *path, unsigned char **out, size_t *outlen)
{
    int fd;
    struct stat st;
    unsigned char *buf;
    size_t n, got = 0;

    fd = open(path, O_RDONLY);
    if (fd < 0) {
        return -1;
    }
    if (fstat(fd, &st) < 0 || st.st_size < 0) {
        close(fd);
        return -1;
    }
    n = (size_t)st.st_size;
    buf = malloc(n ? n : 1);
    if (buf == NULL) {
        close(fd);
        return -1;
    }
    while (got < n) {
        ssize_t r = read(fd, buf + got, n - got);
        if (r < 0) {
            if (errno == EINTR) {
                continue;
            }
            free(buf);
            close(fd);
            return -1;
        }
        if (r == 0) {
            break;
        }
        got += (size_t)r;
    }
    close(fd);
    *out = buf;
    *outlen = got;
    return 0;
}

static void hex32(const unsigned char *d, char out[65])
{
    static const char h[] = "0123456789abcdef";
    int i;
    for (i = 0; i < 32; i++) {
        out[i * 2]     = h[(d[i] >> 4) & 0xf];
        out[i * 2 + 1] = h[d[i] & 0xf];
    }
    out[64] = '\0';
}

static int ends_with(const char *s, const char *suf)
{
    size_t ls = strlen(s), lf = strlen(suf);
    return ls >= lf && strcmp(s + ls - lf, suf) == 0;
}

/* Capabilities a third-party /apps bundle is permitted to request. Anything
 * outside this allow-list (POWER, INSTALL, DISK_ADMIN, SETUID, NET_ADMIN,
 * AUTH, CAP_GRANT/DELEGATE/QUERY, ...) would let a package escalate itself or
 * — since caps.d is keyed by exec basename — another binary, so herald refuses
 * to install it. Allow-list, not deny-list: unknown/future caps default-deny. */
static int caps_are_safe(const char *caps, char *bad, size_t badsz)
{
    static const char *allowed[] = {
        "FB", "IPC", "NET_SOCKET", "PROC_READ", "THREAD_CREATE",
        "VFS_OPEN", "VFS_READ", "VFS_WRITE", 0
    };
    const char *p = caps;
    while (*p) {
        const char *start;
        size_t len;
        int ok = 0, i;
        while (*p == ' ' || *p == '\t')
            p++;
        if (!*p)
            break;
        start = p;
        while (*p && *p != ' ' && *p != '\t')
            p++;
        len = (size_t)(p - start);
        for (i = 0; allowed[i]; i++) {
            if (strlen(allowed[i]) == len &&
                strncmp(start, allowed[i], len) == 0) {
                ok = 1;
                break;
            }
        }
        if (!ok) {
            if (bad && badsz) {
                size_t n = len < badsz - 1 ? len : badsz - 1;
                memcpy(bad, start, n);
                bad[n] = '\0';
            }
            return 0;
        }
    }
    return 1;
}

static int package_manifest(const unsigned char *buf, size_t len, herald_manifest_t *m)
{
    const unsigned char *md;
    size_t ms;
    if (tar_find_mem(buf, len, "manifest", &md, &ms) != 1 || manifest_parse(md, ms, m)) {
        fprintf(stderr, "herald: missing or invalid manifest\n");
        return -1;
    }
    return 0;
}

/*
 * Load a package file, verify its detached signature against the trusted key,
 * and parse its manifest. On success buf and len hold the (caller-freed) package
 * bytes and *m the manifest. Returns 0 on success, -1 on any failure (message
 * already printed).
 */
static int load_verified_pkg(const char *path, unsigned char **buf,
                             size_t *len, herald_manifest_t *m)
{
    char sigpath[1024];
    unsigned char *sig = NULL;
    size_t siglen = 0;
    int ok;

    if (read_file(path, buf, len) != 0) {
        fprintf(stderr, "herald: cannot read %s: %s\n", path, strerror(errno));
        return -1;
    }

    if (snprintf(sigpath, sizeof(sigpath), "%s.sig", path) >= (int)sizeof(sigpath)) {
        fprintf(stderr, "herald: path too long\n");
        free(*buf);
        return -1;
    }
    if (read_file(sigpath, &sig, &siglen) != 0) {
        fprintf(stderr, "herald: missing signature %s\n", sigpath);
        free(*buf);
        return -1;
    }

    ok = herald_verify_p256_sha256(herald_trusted_key, sizeof(herald_trusted_key),
                                   *buf, *len, sig, siglen);
    free(sig);
    if (!ok) {
        fprintf(stderr, "herald: SIGNATURE VERIFICATION FAILED for %s\n", path);
        free(*buf);
        return -1;
    }

    if (package_manifest(*buf, *len, m)) {
        free(*buf);
        return -1;
    }
    return 0;
}

/* ---- repository helpers ----------------------------------------------- */

/* mkdir -p: create `path` and any missing parents (errors but EEXIST ignored). */
static void mkdir_p(const char *path)
{
    char tmp[256];
    size_t i;
    strncpy(tmp, path, sizeof(tmp) - 1);
    tmp[sizeof(tmp) - 1] = '\0';
    for (i = 1; tmp[i] != '\0'; i++) {
        if (tmp[i] == '/') {
            tmp[i] = '\0';
            mkdir(tmp, 0755);
            tmp[i] = '/';
        }
    }
    mkdir(tmp, 0755);
}

/* Register a non-/apps install prefix as a trusted-path anchor by appending its
 * absolute path to /etc/aegis/anchors (deduped). The kernel reloads the file on
 * sys_install_commit, after which it BOTH grants policy caps to and write-
 * protects that tree — preserving the "trusted-for-granting == write-protected"
 * invariant for an engine library (e.g. /lib/ladybird) shipped outside /apps.
 * `relprefix` is a relative dir like "lib/ladybird/"; it is normalized to an
 * absolute path with no trailing slash ("/lib/ladybird"). */
static int anchor_register(const char *relprefix)
{
    char abspath[128];
    char line[160];
    size_t n = strlen(relprefix);
    FILE *f;

    while (n > 0 && relprefix[n - 1] == '/')
        n--;
    if (n == 0 || n + 1 >= sizeof(abspath))
        return -1;
    abspath[0] = '/';
    memcpy(abspath + 1, relprefix, n);
    abspath[n + 1] = '\0';

    /* Dedup: skip if the exact path is already an anchor. */
    f = fopen(HERALD_TXN_STAGE HERALD_ANCHORS_FILE, "r");
    if (f) {
        while (fgets(line, sizeof(line), f)) {
            size_t l = strlen(line);
            while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r' ||
                             line[l - 1] == ' ' || line[l - 1] == '\t'))
                line[--l] = '\0';
            if (strcmp(line, abspath) == 0) {
                fclose(f);
                return 0;
            }
        }
        fclose(f);
    }

    f = fopen(HERALD_TXN_STAGE HERALD_ANCHORS_FILE, "a");
    if (!f) {
        fprintf(stderr, "herald: warning: could not register anchor %s: %s\n",
                abspath, strerror(errno));
        return -1;
    }
    fprintf(f, "%s\n", abspath);
    fclose(f);
    printf("registered trusted-path anchor %s\n", abspath);
    return 0;
}

static int transaction_begin(void)
{
    if (txn_begin() != 0 || txn_stage_existing("etc/aegis/anchors") != 0) {
        fprintf(stderr, "herald: cannot start update transaction\n");
        txn_abort();
        return -1;
    }
    mkdir_p(HERALD_TXN_STAGE "/etc/aegis/caps.d");
    db_set_path(staged_db);
    return 0;
}

static int transaction_finish(int ok)
{
    int rc = -1;
    if (ok && txn_commit() == 0) rc = 0;
    else txn_abort();
    db_set_path(NULL);
    if (rc != 0) {
        fprintf(stderr, "herald: transaction failed; check installed state before retrying\n");
        return -1;
    }
    if (syscall(SYS_INSTALL_COMMIT) != 0)
        fprintf(stderr, "herald: warning: kernel policy reload failed — new "
                        "caps/anchors take effect on next boot\n");
    else
        printf("kernel cap policy + anchors reloaded\n");
    return 0;
}

static int owner_finish(int fd, const char *id)
{
    char rel[160], path[768];
    int failed;
    if (fd < 0) return -1;
    failed = fsync(fd) != 0;
    if (close(fd) != 0) failed = 1;
    if (failed ||
        snprintf(rel, sizeof(rel), HERALD_DB_DIR "/owners/%s.list", id) >=
            (int)sizeof(rel) || txn_stage_path(path, sizeof(path), rel + 1) != 0)
        return -1;
    return txn_remove_stale(id, path);
}

static int staged_policy_path(char *out, size_t size, const char *name)
{
    char rel[256];
    if (snprintf(rel, sizeof(rel), "etc/aegis/caps.d/%s", name) >= (int)sizeof(rel))
        return -1;
    return txn_stage_path(out, size, rel);
}

static int policy_exists(const char *name)
{
    char live[256], staged[768];
    snprintf(live, sizeof(live), "/etc/aegis/caps.d/%s", name);
    return access(live, F_OK) == 0 ||
           (staged_policy_path(staged, sizeof(staged), name) == 0 &&
            access(staged, F_OK) == 0);
}

/* ---- commands --------------------------------------------------------- */

static int cmd_verify(const char *path)
{
    unsigned char *buf;
    size_t len;
    herald_manifest_t m;

    if (load_verified_pkg(path, &buf, &len, &m) != 0) {
        return 1;
    }
    printf("OK: %s %s — signature valid\n", m.id, m.version);
    free(buf);
    return 0;
}

static int cmd_info(const char *arg)
{
    unsigned char *buf;
    size_t len;
    herald_manifest_t m;

    if (ends_with(arg, ".hpkg")) {
        if (load_verified_pkg(arg, &buf, &len, &m) != 0) {
            return 1;
        }
        printf("id:      %s\n", m.id);
        printf("name:    %s\n", m.name);
        printf("version: %s\n", m.version);
        printf("exec:    %s\n", m.exec);
        if (m.caps[0]) {
            printf("caps:    %s\n", m.caps);
        }
        if (m.depends[0]) {
            printf("depends: %s\n", m.depends);
        }
        free(buf);
        return 0;
    } else {
        herald_db_entry_t e;
        int f = db_find(arg, &e);
        if (f < 0) {
            fprintf(stderr, "herald: database error\n");
            return 1;
        }
        if (f == 0) {
            fprintf(stderr, "herald: %s is not installed\n", arg);
            return 1;
        }
        printf("id:      %s\n", e.id);
        printf("version: %s\n", e.version);
        printf("exec:    %s\n", e.exec);
        printf("sha256:  %s\n", e.sha256);
        return 0;
    }
}

static int cmd_list(void)
{
    /* static, not on the stack: 256 entries is ~56KB and Aegis user stacks
     * are small — an on-stack array of this size overflows the stack. */
    static herald_db_entry_t ents[256];
    int n, i;

    n = db_read(ents, 256);
    if (n < 0) {
        fprintf(stderr, "herald: database error\n");
        return 1;
    }
    if (n == 0) {
        printf("no packages installed\n");
        return 0;
    }
    for (i = 0; i < n; i++) {
        printf("%-24s %s\n", ents[i].id, ents[i].version);
    }
    return 0;
}

/* Run after authentication, before creating any transaction. A release
 * downgrade is not a rollback: only the retained journal can restore the
 * previous package set. The ordinary app override does not apply here. */
static int preflight(const unsigned char *buf, size_t len, const herald_manifest_t *m)
{
    const unsigned char *md;
    size_t ms;
    herald_db_entry_t cur;
    int found = db_find(m->id, &cur);
    if (found < 0) {
        fprintf(stderr, "herald: database error\n");
        return -1;
    }
    int release = !strcmp(m->id, "loricaos-release");
    if (tar_find_mem(buf, len, "var/lib/lorica-update/pending", &md, &ms) != 0 ||
        tar_find_mem(buf, len, &HERALD_UPDATE_PENDING[1], &md, &ms) != release) {
        fprintf(stderr, "herald: invalid system update marker\n");
        return -1;
    }
    if (release) {
        herald_db_entry_t meta;
        int desktop = db_find("desktop", &meta);
        int greeter = access("/bin/bastion", X_OK) == 0;
        if (!found || (!greeter && errno != ENOENT) || desktop != greeter ||
            !release_compatible(m, HERALD_ARCH, desktop, cur.version)) {
            fprintf(stderr, "herald: incompatible release schema, profile, architecture or version\n");
            return -1;
        }
    } else if (found && herald_version_gt(cur.version, m->version) &&
               getenv("HERALD_ALLOW_DOWNGRADE") == NULL) {
        fprintf(stderr, "herald: refusing to downgrade %s (%s installed, "
                "%s offered); set HERALD_ALLOW_DOWNGRADE=1 to override\n",
                m->id, cur.version, m->version);
        return -1;
    }
    return 0;
}

static int record_package(int owner_fd, const herald_manifest_t *m,
                          const unsigned char *buf, size_t len)
{
    unsigned char dg[32];
    herald_db_entry_t e;
    herald_sha256(buf, len, dg);
    hex32(dg, e.sha256);
    /* The parser zero-fills these fixed-width DB fields and rejects
     * overlong identities. Record the exact identity we preflighted. */
    memcpy(e.id, m->id, sizeof(e.id));
    memcpy(e.version, m->version, sizeof(e.version));
    memcpy(e.exec, m->exec, sizeof(e.exec));
    if (owner_finish(owner_fd, m->id) || db_put(&e)) {
        fprintf(stderr, "herald: failed to stage package database\n");
        return -1;
    }
    return 0;
}

/* The caller has authenticated and preflighted this exact payload. */
static int install_bytes(const unsigned char *buf, size_t len)
{
    const char *err = NULL;
    char prefix[80], badcap[64], cp[768];
    herald_manifest_t m;
    int owner_fd;
    if (package_manifest(buf, len, &m)) return -1;

    /* System package (class=system): a first-party, signature-trusted package
     * (the desktop stack). Its signature is already verified — load_verified_pkg
     * for a local .hpkg, or the repo's Release-sig → Packages-hash → pkg-hash
     * chain for a repo install — and only the first-party key signs packages, so
     * the signature IS the authorization. It therefore installs its whole payload
     * tree verbatim to / (bin/, apps/, etc/aegis/caps.d/, etc/vigil/, usr/share/…),
     * skipping the third-party app constraints: no caps allow-list, no exec==id,
     * no per-prefix gate. Two lines of defense remain and are NOT bypassed:
     * tar_extract still rejects absolute paths and ".." (path_is_safe), and the
     * kernel still gates writes to the protected trees (/bin /sbin /apps
     * /etc/aegis) on herald's CAP_KIND_INSTALL — so this fails without an
     * authenticated admin session, exactly like an app install. The shipped
     * caps.d files take effect on the commit below; no anchor_register is needed
     * because the stack grants caps only under the builtin anchors /bin + /apps. */
    if (m.is_system) {
        owner_fd = txn_owner_open(m.id);
        if (owner_fd < 0) {
            fprintf(stderr, "herald: cannot create package file list\n");
            return -1;
        }
        err = NULL;
        if (tar_extract_mem_owned(buf, len, HERALD_TXN_STAGE, NULL,
                                  owner_fd, &err) != 0) {
            if (errno == EPERM || errno == EACCES)
                fprintf(stderr, "herald: install denied — installing a system "
                                "package requires an authenticated admin "
                                "session\n");
            else
                fprintf(stderr, "herald: install failed: %s\n",
                        err ? err : "extraction error");
            close(owner_fd);
            return -1;
        }

        if (record_package(owner_fd, &m, buf, len)) return -1;

        printf("installed system package %s %s\n", m.id, m.version);
        return 0;
    }

    /* Capability escalation guard — checked before anything is written. */
    if (m.caps[0] && !caps_are_safe(m.caps, badcap, sizeof(badcap))) {
        fprintf(stderr, "herald: refusing %s: package requests disallowed "
                        "capability '%s'\n", m.id, badcap);
        return -1;
    }

    /* Cap-policy collision guard — checked before anything is written.
     *
     * The kernel keys /etc/aegis/caps.d/ by the installed binary's BASENAME
     * (cap_policy_lookup extracts the basename of /apps/<id>/<exec>, i.e.
     * m.exec). If herald let a package pick an exec basename different from its
     * own bundle id, a package "id=evil exec=reboot" would write
     * /etc/aegis/caps.d/reboot and clobber the system reboot binary's
     * `service POWER` policy with attacker-chosen contents — a policy-tamper /
     * privilege-by-filename attack independent of the cap allow-list above
     * (which only constrains the package's own caps, not which file it lands in).
     *
     * Require exec == id. The bundle is extracted to /apps/<id>/ and id is the
     * unique namespace key (db_put replaces by id; the dir is per-id), so this
     * makes the caps.d file a package writes provably equal to — and only — its
     * own bundle id. Every shipped /apps bundle already satisfies exec == id,
     * and the kernel only honours a policy whose basename matches the installed
     * binary, so this breaks no legitimate package. manifest_parse already
     * rejects a '/' in either field, so id is a safe bare filename. */
    if (strcmp(m.exec, m.id) != 0) {
        fprintf(stderr, "herald: refusing %s: manifest exec '%s' must equal the "
                        "bundle id '%s' (a package may only own its own cap "
                        "policy)\n", m.id, m.exec, m.id);
        return -1;
    }

    /* Refuse to overwrite a caps.d file we do not already own. A pre-existing
     * policy belongs to a system component or another package unless the db
     * records THIS id as already installed (an upgrade/reinstall, which is
     * allowed to replace its own file). Defends the system policies (reboot,
     * login, bastion, ...) — which are not in herald's db — and stays correct
     * even if the exec==id invariant above is ever relaxed. */
    if (m.caps[0]) {
        herald_db_entry_t prev;
        snprintf(cp, sizeof(cp), "/etc/aegis/caps.d/%s", m.exec);
        if (policy_exists(m.exec) && db_find(m.id, &prev) != 1) {
            fprintf(stderr, "herald: refusing %s: cap policy %s already exists "
                            "and is not owned by this package\n", m.id, cp);
            return -1;
        }
    }

    /* Per-binary cap-policy guards — same allow-list + collision rules as the
     * primary caps= above. A package may ship policies for executables beyond
     * its launcher (e.g. an engine's RequestServer). The allow-list still
     * default-denies escalation caps, and the collision guard still refuses to
     * clobber a caps.d file we don't already own — so a package can only create
     * NEW policy files for its own (safe-capped) binaries, never overwrite a
     * system policy (reboot/login/...). Checked before anything is written. */
    {
        int bi, reinstall;
        herald_db_entry_t prev;
        reinstall = (db_find(m.id, &prev) == 1);
        for (bi = 0; bi < m.nbincaps; bi++) {
            herald_bincap_t *bc = &m.bincaps[bi];
            if (strchr(bc->binary, '/')) {
                fprintf(stderr, "herald: refusing %s: per-binary cap target "
                                "'%s' must be a bare filename\n",
                        m.id, bc->binary);
                return -1;
            }
            if (!caps_are_safe(bc->caps, badcap, sizeof(badcap))) {
                fprintf(stderr, "herald: refusing %s: per-binary policy for "
                                "'%s' requests disallowed capability '%s'\n",
                        m.id, bc->binary, badcap);
                return -1;
            }
            snprintf(cp, sizeof(cp), "/etc/aegis/caps.d/%s", bc->binary);
            if (policy_exists(bc->binary) && !reinstall) {
                fprintf(stderr, "herald: refusing %s: cap policy %s already "
                                "exists and is not owned by this package\n",
                        m.id, cp);
                return -1;
            }
        }
    }

    /* Build the allow-list of install prefixes. Default: just the package's own
     * bundle dir apps/<id>/. A manifest may declare extra prefixes via paths=
     * (space-separated) to also ship, e.g., an engine library under lib/ladybird/
     * — /apps is the default, but a package can install anywhere it declares.
     * Each declared prefix must be a relative dir ending in '/', contain no "..",
     * and stay out of the cap-policy tree (caps belong in caps=, written through
     * the audited path below, never as raw package file contents). */
    {
        const char *prefixes[18];
        int np = 0;
        char *s = m.paths;

        snprintf(prefix, sizeof(prefix), "apps/%s/", m.id);
        prefixes[np++] = prefix;
        while (*s && np < 16) {
            char *tok;
            size_t tl;
            while (*s == ' ' || *s == '\t')
                s++;
            if (!*s)
                break;
            tok = s;
            while (*s && *s != ' ' && *s != '\t')
                s++;
            if (*s)
                *s++ = '\0';
            tl = strlen(tok);
            if (tok[0] == '/' || tl == 0 || tok[tl - 1] != '/' ||
                strstr(tok, "..") != NULL ||
                strncmp(tok, "etc/aegis/", 10) == 0) {
                fprintf(stderr, "herald: refusing %s: illegal install path "
                                "'%s' (must be a relative dir ending in '/', "
                                "no '..', not under etc/aegis/)\n", m.id, tok);
                return -1;
            }
            prefixes[np++] = tok;
        }
        prefixes[np] = NULL;
        owner_fd = txn_owner_open(m.id);
        if (owner_fd < 0) {
            fprintf(stderr, "herald: cannot create package file list\n");
            return -1;
        }
        err = NULL;
        if (tar_extract_mem_owned(buf, len, HERALD_TXN_STAGE, prefixes,
                                  owner_fd, &err) != 0) {
            if (errno == EPERM || errno == EACCES) {
                fprintf(stderr, "herald: install denied — modifying the system "
                                "app tree requires an authenticated admin "
                                "session\n");
            } else {
                fprintf(stderr, "herald: install failed: %s\n",
                        err ? err : "extraction error");
            }
            close(owner_fd);
            return -1;
        }

        /* Register every install prefix outside apps/ as a trusted-path anchor.
         * The default apps/<id>/ (prefixes[0]) and anything else under apps/ is
         * already covered by the builtin /apps anchor; skip those. */
        {
            int pi;
            for (pi = 0; prefixes[pi]; pi++) {
                if (strncmp(prefixes[pi], "apps/", 5) == 0)
                    continue;
                if (anchor_register(prefixes[pi]) != 0) {
                    close(owner_fd);
                    return -1;
                }
            }
        }
    }

    if (m.caps[0]) {
        FILE *cf;
        if (staged_policy_path(cp, sizeof(cp), m.exec) != 0) {
            close(owner_fd);
            return -1;
        }
        cf = fopen(cp, "w");
        if (cf == NULL) {
            fprintf(stderr, "herald: could not write cap policy %s: %s\n",
                    cp, strerror(errno));
            close(owner_fd);
            return -1;
        } else {
            fprintf(cf, "service %s\n", m.caps);
            if (fclose(cf) != 0 || txn_owner_add(owner_fd,
                    cp + strlen(HERALD_TXN_STAGE) + 1) != 0) {
                close(owner_fd);
                return -1;
            }
        }
    }

    /* Per-binary cap policies (guards already enforced above). */
    {
        int bi;
        for (bi = 0; bi < m.nbincaps; bi++) {
            FILE *bcf;
            if (staged_policy_path(cp, sizeof(cp), m.bincaps[bi].binary) != 0) {
                close(owner_fd);
                return -1;
            }
            bcf = fopen(cp, "w");
            if (bcf == NULL) {
                fprintf(stderr, "herald: could not write cap policy "
                                "%s: %s\n", cp, strerror(errno));
                close(owner_fd);
                return -1;
            } else {
                fprintf(bcf, "service %s\n", m.bincaps[bi].caps);
                if (fclose(bcf) != 0 || txn_owner_add(owner_fd,
                        cp + strlen(HERALD_TXN_STAGE) + 1) != 0) {
                    close(owner_fd);
                    return -1;
                }
            }
        }
    }

    if (record_package(owner_fd, &m, buf, len)) return -1;

    printf("installed %s %s -> /apps/%s\n", m.id, m.version, m.id);
    return 0;
}

/* Warn about declared dependencies that are not installed. For a LOCAL .hpkg
 * herald has no repository to pull from, so this is advisory: it tells the user
 * which prerequisites they still need (e.g. a Lumen GUI app sideloaded onto a
 * box that doesn't have the compositor yet). Only MISSING deps are listed — a
 * prerequisite already recorded in the db is silent. A repo install
 * (cmd_install_named/resolve) doesn't need this: it fetches deps automatically.
 * Returns the number of unmet dependencies. */
static int warn_unmet_depends(const herald_manifest_t *m)
{
    char deps[256], *save = NULL, *tok;
    herald_db_entry_t de;
    int n = 0;

    if (!m->depends[0])
        return 0;
    strncpy(deps, m->depends, sizeof(deps) - 1);
    deps[sizeof(deps) - 1] = '\0';
    for (tok = strtok_r(deps, " ", &save); tok; tok = strtok_r(NULL, " ", &save)) {
        if (db_find(tok, &de) == 1)
            continue;                 /* already installed — prerequisite met */
        if (n++ == 0)
            fprintf(stderr, "herald: warning: '%s' needs prerequisite(s) you do "
                            "not have installed:\n", m->id);
        fprintf(stderr, "          %s  —  install it with: herald install %s\n",
                tok, tok);
    }
    if (n)
        fprintf(stderr, "herald: '%s' will not work until then.\n", m->id);
    return n;
}

/* Install a local .hpkg file: verify its detached signature, then install. */
static int cmd_install(const char *path)
{
    unsigned char *buf;
    size_t len;
    herald_manifest_t m;
    int r;

    if (load_verified_pkg(path, &buf, &len, &m) != 0) {
        return 1;
    }
    if (preflight(buf, len, &m) != 0 || transaction_begin() != 0) {
        free(buf);
        return 1;
    }
    r = install_bytes(buf, len);
    if (transaction_finish(r == 0) != 0)
        r = -1;
    /* On success, flag any prerequisites the user still needs (only the ones
     * not already installed). Advisory — a local install can't fetch them. */
    if (r == 0)
        warn_unmet_depends(&m);
    free(buf);
    return r ? 1 : 0;
}

/* Fetch + verify the repository metadata (Release signature, then the per-arch
 * Packages pinned by the verified Release) for every configured source. */
static int cmd_sync(void)
{
    int n = repo_sync();
    if (n < 0) {
        return 1;
    }
    printf("synced %d package%s\n", n, n == 1 ? "" : "s");
    return 0;
}

static int cmd_search(const char *term)
{
    return repo_search(term) < 0 ? 1 : 0;
}

/* Build the install set for `name`, deps first. In upgrade mode an installed
 * package is queued only when the signed repository offers a newer version. */
static int resolve(const char *name, herald_stanza_t *set, int *count, int max,
                   int upgrade)
{
    herald_db_entry_t de;
    herald_stanza_t st;
    int i, f, installed, slot;

    if (!manifest_is_bare_name(name)) {
        fprintf(stderr, "herald: invalid package name '%s'\n", name);
        return -1;
    }

    installed = (db_find(name, &de) == 1);
    if (!upgrade && installed) {
        return 0;   /* already installed — dependency satisfied */
    }
    for (i = 0; i < *count; i++) {
        if (strcmp(set[i].name, name) == 0) {
            return 0;   /* already queued */
        }
    }
    f = repo_find(name, &st);
    if (f < 0) {
        fprintf(stderr, "herald: no package lists — run 'herald sync' first\n");
        return -1;
    }
    if (f == 0) {
        if (installed)
            return 0;   /* locally installed package, not managed by this repo */
        fprintf(stderr, "herald: package '%s' not found in any repository\n", name);
        return -1;
    }
    if (installed && !strcmp(name, "loricaos-release") && herald_version_gt(de.version, st.version)) {
        fprintf(stderr, "herald: refusing to downgrade the system release\n");
        return -1;
    }
    if (installed && !herald_version_gt(st.version, de.version)) {
        return 0;   /* current repository has no upgrade */
    }
    if (*count >= max) {
        fprintf(stderr, "herald: dependency set too large\n");
        return -1;
    }
    /* Mark it queued before recursion so a malformed signed dependency cycle
     * terminates. Move it behind its dependencies once they are resolved. */
    slot = (*count)++;
    set[slot] = st;
    if (st.depends[0]) {
        char deps[256], *save = NULL, *tok;
        strncpy(deps, st.depends, sizeof(deps) - 1);
        deps[sizeof(deps) - 1] = '\0';
        for (tok = strtok_r(deps, " ", &save); tok; tok = strtok_r(NULL, " ", &save)) {
            if (resolve(tok, set, count, max, upgrade) != 0) {
                return -1;
            }
        }
    }
    if (slot != *count - 1) {
        for (i = slot; i < *count - 1; i++)
            set[i] = set[i + 1];
        set[*count - 1] = st;
    }
    return 0;
}

/* Install a package (and its dependencies) by name from the repositories:
 * resolve the set, download each, verify each against the SHA-256 pinned by the
 * signed Release->Packages chain (no per-package signature needed), and install
 * deps first. */
static int apply_set(herald_stanza_t *set, int count)
{
    int i;
    if (count > 1) {
        printf("applying %d packages:", count);
        for (i = 0; i < count; i++) {
            printf(" %s", set[i].name);
        }
        printf("\n");
    }

    mkdir_p(HERALD_CACHE_DIR);
    /* Fetch and authenticate the entire transaction before changing /. A bad
     * or unavailable later package therefore cannot leave a half-applied
     * system upgrade. Cached files are read again during the apply pass. */
    for (i = 0; i < count; i++) {
        herald_stanza_t *st = &set[i];
        char url[800], cache[256], hex[65];
        unsigned char *pb, dg[32];
        size_t pl;

        snprintf(cache, sizeof(cache), "%s/%s.hpkg", HERALD_CACHE_DIR, st->name);
        snprintf(url, sizeof(url), "%s/%s", st->base_url, st->filename);
        if (herald_fetch(url, cache) != 0) {
            fprintf(stderr, "herald: failed to download %s\n", st->filename);
            return 1;
        }
        if (read_file(cache, &pb, &pl) != 0) {
            fprintf(stderr, "herald: cannot read downloaded %s\n", st->name);
            return 1;
        }
        herald_sha256(pb, pl, dg);
        hex32(dg, hex);
        if (strcmp(hex, st->sha256) != 0) {
            fprintf(stderr, "herald: %s failed its hash check (signed metadata "
                            "mismatch) — refusing\n", st->name);
            free(pb);
            return 1;
        }
        herald_manifest_t m;
        if (package_manifest(pb, pl, &m) || strcmp(m.id, st->name) ||
            strcmp(m.version, st->version) || preflight(pb, pl, &m)) {
            fprintf(stderr, "herald: incompatible package or catalog mismatch: %s\n", st->name);
            free(pb);
            return 1;
        }
        free(pb);
    }
    if (transaction_begin() != 0)
        return 1;
    for (i = 0; i < count; i++) {
        char cache[256];
        char hex[65];
        unsigned char *pb = NULL, dg[32];
        size_t pl;
        snprintf(cache, sizeof(cache), "%s/%s.hpkg",
                 HERALD_CACHE_DIR, set[i].name);
        if (read_file(cache, &pb, &pl) != 0) {
            free(pb);
            transaction_finish(0);
            return 1;
        }
        herald_sha256(pb, pl, dg);
        hex32(dg, hex);
        if (strcmp(hex, set[i].sha256) != 0) {
            fprintf(stderr, "herald: cached %s changed after verification — refusing\n",
                    set[i].name);
            free(pb);
            transaction_finish(0);
            return 1;
        }
        if (install_bytes(pb, pl) != 0) {
            free(pb);
            transaction_finish(0);
            return 1;
        }
        free(pb);
    }
    return transaction_finish(1) == 0 ? 0 : 1;
}

static int cmd_install_named(const char *name)
{
    static herald_stanza_t set[HERALD_MAX_INSTALL];
    int count = 0;

    if (!manifest_is_bare_name(name)) {
        fprintf(stderr, "herald: invalid package name\n");
        return 1;
    }
    if (resolve(name, set, &count, HERALD_MAX_INSTALL, 0) != 0)
        return 1;
    if (count == 0) {
        printf("%s is already installed\n", name);
        return 0;
    }
    return apply_set(set, count);
}

static int cmd_upgrade(const char *name)
{
    static herald_stanza_t set[HERALD_MAX_INSTALL];
    static herald_db_entry_t installed[256];
    int count = 0, n, i;

    if (name) {
        if (!manifest_is_bare_name(name)) {
            fprintf(stderr, "herald: invalid package name\n");
            return 1;
        }
        if (db_find(name, &installed[0]) != 1) {
            fprintf(stderr, "herald: %s is not installed\n", name);
            return 1;
        }
        if (resolve(name, set, &count, HERALD_MAX_INSTALL, 1) != 0)
            return 1;
    } else {
        n = db_read(installed, 256);
        if (n < 0) {
            fprintf(stderr, "herald: database error\n");
            return 1;
        }
        for (i = 0; i < n; i++) {
            if (resolve(installed[i].id, set, &count,
                        HERALD_MAX_INSTALL, 1) != 0)
                return 1;
        }
    }
    if (count == 0) {
        printf("all packages are up to date\n");
        return 0;
    }
    return apply_set(set, count);
}

static int cmd_remove(const char *id)
{
    herald_db_entry_t e;
    char p[256], owner[256];
    int f;

    if (!manifest_is_bare_name(id)) {
        fprintf(stderr, "herald: invalid package id\n");
        return 1;
    }
    f = db_find(id, &e);
    if (f < 0) {
        fprintf(stderr, "herald: database error\n");
        return 1;
    }
    if (f == 0) {
        fprintf(stderr, "herald: %s is not installed\n", id);
        return 1;
    }

    /* System packages have no single exec. Their protected owner list
     * is authoritative; never guess a bundle path from the package id. */
    if (!strcmp(id, "loricaos-release")) {
        fprintf(stderr, "herald: the system release cannot be removed\n");
        return 1;
    }
    snprintf(owner, sizeof(owner), HERALD_DB_DIR "/owners/%s.list", id);
    if (access(owner, F_OK) == 0) {
        if (transaction_begin() != 0)
            return 1;
        if (transaction_finish(txn_remove_owned(id) == 0 && db_remove(id) == 0) != 0)
            return 1;
        printf("removed %s\n", id);
        return 0;
    }

    /* Only the legacy app fallback uses the persisted exec name. */
    if (errno != ENOENT || !manifest_is_bare_name(e.exec)) {
        fprintf(stderr, "herald: refusing %s: no usable owner list or app executable\n", id);
        return 1;
    }
    snprintf(p, sizeof(p), "/apps/%s/%s", id, e.exec);
    unlink(p);
    snprintf(p, sizeof(p), "/apps/%s/app.ini", id);
    unlink(p);
    snprintf(p, sizeof(p), "/apps/%s", id);
    if (rmdir(p) != 0 && (errno == EPERM || errno == EACCES)) {
        fprintf(stderr, "herald: remove denied — requires an authenticated "
                        "admin session\n");
        return 1;
    }
    snprintf(p, sizeof(p), "/etc/aegis/caps.d/%s", e.exec);
    unlink(p);
    db_remove(id);

    printf("removed %s\n", id);
    return 0;
}

static void usage(void)
{
    fprintf(stderr,
        "usage:\n"
        "  herald sync                    fetch + verify repository metadata\n"
        "  herald search <term>           search the synced package lists\n"
        "  herald install <name>          install from a repository (with deps)\n"
        "  herald install <file.hpkg>     install a local package file\n"
        "  herald upgrade [name]          upgrade one or all installed packages\n"
        "  herald verify  <file.hpkg>     check a package's signature only\n"
        "  herald info    <file.hpkg|id>  show package / installed info\n"
        "  herald list                    list installed packages\n"
        "  herald remove  <id>            uninstall a package\n"
        "  herald recover <complete|rollback> finish an interrupted system update\n"
        "\n"
        "sources are configured in " HERALD_SOURCES " (lines: <url> <suite> <component>)\n");
}

int main(int argc, char **argv)
{
    /* A loop marker is not authority. Validate it against live kernel state
     * before stripping; ordinary read-only invocations never enter login. */
    if (argc > 1 && !strcmp(argv[1], "--admin-ready") &&
        install_admin_enter("/bin/herald", &argc, &argv, NULL) != 0)
        return 1;
    if (argc < 2) { usage(); return 2; }
    if (argc == 2 && !strcmp(argv[1], "list")) return cmd_list();
    if (argc == 3 && !strcmp(argv[1], "verify")) return cmd_verify(argv[2]);
    if (argc == 3 && !strcmp(argv[1], "info")) return cmd_info(argv[2]);
    if (argc == 3 && !strcmp(argv[1], "search")) return cmd_search(argv[2]);
    int mutating =
        (argc == 2 && !strcmp(argv[1], "sync")) ||
        ((argc == 2 || argc == 3) && !strcmp(argv[1], "upgrade")) ||
        (argc == 3 && (!strcmp(argv[1], "install") || !strcmp(argv[1], "remove"))) ||
        (argc == 3 && !strcmp(argv[1], "recover") &&
         (!strcmp(argv[2], "complete") || !strcmp(argv[2], "rollback")));
    if (!mutating) { usage(); return 2; }
    if (install_admin_enter("/bin/herald", &argc, &argv, NULL) != 0) {
        fprintf(stderr, "herald: administrator authorization failed\n");
        return 1;
    }
    /* Recovery can write or roll back files: it must never precede auth or
     * run as a hidden side effect of list/search/info/verify. */
    int recovery = txn_recover();
    if (recovery == 1 && argc == 3 && strcmp(argv[1], "recover") == 0) {
        int rc = strcmp(argv[2], "complete") == 0 ? txn_finalize() :
                 strcmp(argv[2], "rollback") == 0 ? txn_rollback() : -1;
        if (rc != 0) {
            fprintf(stderr, "herald: update recovery failed\n");
            return 1;
        }
        if (strcmp(argv[2], "rollback") == 0)
            syscall(SYS_INSTALL_COMMIT);
        printf("system update %s\n", argv[2]);
        return 0;
    }
    if (recovery < 0) {
        fprintf(stderr, "herald: unreadable or unsupported transaction; recovery stopped\n");
        return 1;
    }
    if (recovery != 0) {
        fprintf(stderr, "herald: system update is awaiting its kernel; run "
                        "lorica-update, or 'herald recover rollback'\n");
        return 1;
    }
    if (strcmp(argv[1], "sync") == 0) {
        return cmd_sync();
    }
    if (strcmp(argv[1], "upgrade") == 0) {
        return cmd_upgrade(argc >= 3 ? argv[2] : NULL);
    }
    if (strcmp(argv[1], "install") == 0) {
        /* A path ending in .hpkg is a local file; anything else is a repo
         * package name resolved via the cached index. */
        return ends_with(argv[2], ".hpkg")
                   ? cmd_install(argv[2])
                   : cmd_install_named(argv[2]);
    }
    if (strcmp(argv[1], "remove") == 0) {
        return cmd_remove(argv[2]);
    }
    usage();
    return 2;
}
