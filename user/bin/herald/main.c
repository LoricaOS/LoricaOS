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
#include "dirs.h"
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
    const unsigned char *md = NULL;
    size_t ms = 0;
    int ok, found;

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

    found = tar_find_mem(*buf, *len, "manifest", &md, &ms);
    if (found != 1) {
        fprintf(stderr, "herald: package has no manifest\n");
        free(*buf);
        return -1;
    }
    if (manifest_parse(md, ms, m) != 0) {
        fprintf(stderr, "herald: invalid manifest\n");
        free(*buf);
        return -1;
    }
    return 0;
}

/* ---- repository helpers ----------------------------------------------- */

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
    int separator = 0;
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
            separator = l && line[l - 1] != '\n';
            while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r' ||
                             line[l - 1] == ' ' || line[l - 1] == '\t'))
                line[--l] = '\0';
            if (strcmp(line, abspath) == 0) return fclose(f);
        }
        int failed = ferror(f);
        if (fclose(f) != 0 || failed) return -1;
    } else if (errno != ENOENT) {
        return -1;
    }

    f = fopen(HERALD_TXN_STAGE HERALD_ANCHORS_FILE, "a");
    if (!f) return -1;
    int failed = fprintf(f, "%s%s\n", separator ? "\n" : "", abspath) < 0;
    if (fclose(f) != 0 || failed) return -1;
    printf("staged trusted-path anchor %s\n", abspath);
    return 0;
}

static int transaction_begin(void)
{
    if (txn_begin() != 0 || txn_stage_existing("etc/aegis/anchors") != 0 ||
        mkdir_p(HERALD_TXN_STAGE "/etc/aegis/caps.d") != 0 ||
        db_set_path(staged_db) != 0) {
        fprintf(stderr, "herald: cannot start update transaction\n");
        if (txn_abort() != 0)
            fprintf(stderr, "herald: transaction recovery failed\n");
        return -1;
    }
    return 0;
}

static int transaction_finish(int ok)
{
    db_set_path(NULL);
    if (!ok || txn_commit() != 0) {
        if (txn_abort() != 0)
            fprintf(stderr, "herald: update failed and rollback is incomplete\n");
        else
            fprintf(stderr, "herald: update transaction rolled back\n");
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

static int stage_policy(int owner_fd, const char *name, const char *caps)
{
    char path[HERALD_PATH_MAX];
    if (staged_policy_path(path, sizeof(path), name) != 0) return -1;
    FILE *f = fopen(path, "w");
    if (!f) return -1;
    int failed = fprintf(f, "service %s\n", caps) < 0;
    if (fclose(f) != 0 || failed) return -1;
    return txn_owner_add(owner_fd, path + strlen(HERALD_TXN_STAGE) + 1);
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

static int require_installed(const char *id, herald_db_entry_t *entry)
{
    int rc = db_find(id, entry);
    if (rc == 1)
        return 0;
    if (rc < 0)
        fprintf(stderr, "herald: database error\n");
    else
        fprintf(stderr, "herald: %s is not installed\n", id);
    return -1;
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
        if (require_installed(arg, &e) != 0)
            return 1;
        printf("id:      %s\n", e.id);
        printf("version: %s\n", e.version);
        printf("exec:    %s\n", e.exec);
        printf("sha256:  %s\n", e.sha256);
        return 0;
    }
}

static int cmd_list(void)
{
    herald_db_t db;
    if (db_read(&db) < 0) {
        fprintf(stderr, "herald: database error\n");
        return 1;
    }
    if (!db.count)
        printf("no packages installed\n");
    for (size_t i = 0; i < db.count; i++)
        printf("%-24s %s\n", db.entries[i].id, db.entries[i].version);
    free(db.entries);
    return 0;
}

/* Both package classes finish their file list before staging the DB entry. */
static int record_package(const herald_manifest_t *m, const unsigned char *buf,
                          size_t len, int owner_fd)
{
    herald_db_entry_t e;
    unsigned char dg[32];

    _Static_assert(sizeof(e.id) == sizeof(m->id) &&
                   sizeof(e.version) == sizeof(m->version) &&
                   sizeof(e.exec) == sizeof(m->exec),
                   "manifest and database field sizes must match");
    memcpy(e.id, m->id, sizeof(e.id));
    memcpy(e.version, m->version, sizeof(e.version));
    memcpy(e.exec, m->exec, sizeof(e.exec));
    herald_sha256(buf, len, dg);
    hex32(dg, e.sha256);
    if (owner_finish(owner_fd, m->id) != 0 || db_put(&e) != 0) {
        fprintf(stderr, "herald: failed to stage package database\n");
        return -1;
    }

    return 0;
}

/* Install an already-AUTHENTICATED package (verified by signature for local
 * files, or by the signed-metadata hash for repo downloads). Parses the
 * manifest, enforces the capability allow-list, extracts the bundle into
 * /apps/<id>/, writes the cap policy, and records it in the db. Returns 0. */
static int install_bytes(const unsigned char *buf, size_t len)
{
    herald_manifest_t m;
    const unsigned char *md;
    size_t ms;
    const char *err = NULL;
    char prefix[80], badcap[64], cp[768];
    int owner_fd;

    if (tar_find_mem(buf, len, "manifest", &md, &ms) != 1) {
        fprintf(stderr, "herald: package has no manifest\n");
        return -1;
    }
    if (manifest_parse(md, ms, &m) != 0) {
        fprintf(stderr, "herald: invalid manifest\n");
        return -1;
    }

    /* Anti-rollback guard. herald's signature chain (signed Release → Packages
     * SHA → package SHA) authenticates package CONTENT but not FRESHNESS, so a
     * network MITM can replay an older, still-validly-signed Release+Packages
     * +package to force a downgrade to a known-vulnerable version (a classic
     * freeze/rollback attack, made easier by the unauthenticated `curl -k`
     * transport). Refuse to replace an installed package with a strictly-older
     * version; reinstalling the same version (repair) is allowed. A genuine
     * intentional downgrade can set HERALD_ALLOW_DOWNGRADE=1. */
    {
        herald_db_entry_t cur;
        int installed = db_find(m.id, &cur);
        if (installed < 0) {
            fprintf(stderr, "herald: database error\n");
            return -1;
        }
        if (installed && herald_version_gt(cur.version, m.version) &&
            getenv("HERALD_ALLOW_DOWNGRADE") == NULL) {
            fprintf(stderr, "herald: refusing to downgrade %s (%s installed, "
                    "%s offered); set HERALD_ALLOW_DOWNGRADE=1 to override\n",
                    m.id, cur.version, m.version);
            return -1;
        }
    }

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
        /* Legacy update markers cannot drive the protected recovery protocol. */
        if (tar_find_mem(buf, len, "var/lib/lorica-update/pending", &md, &ms) == 1) {
            fprintf(stderr, "herald: legacy system-update package requires a "
                            "rebuilt release with protected update state\n");
            return -1;
        }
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

        return record_package(&m, buf, len, owner_fd);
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
                    fprintf(stderr, "herald: failed to stage anchor %s\n", prefixes[pi]);
                    close(owner_fd);
                    return -1;
                }
            }
        }
    }

    /* Primary and per-binary policies share the same checked write path. */
    if (m.caps[0] && stage_policy(owner_fd, m.exec, m.caps) != 0) {
        fprintf(stderr, "herald: failed to stage cap policy for %s\n", m.exec);
        close(owner_fd);
        return -1;
    }
    for (int bi = 0; bi < m.nbincaps; bi++) {
        herald_bincap_t *bc = &m.bincaps[bi];
        if (stage_policy(owner_fd, bc->binary, bc->caps) != 0) {
            fprintf(stderr, "herald: failed to stage cap policy for %s\n", bc->binary);
            close(owner_fd);
            return -1;
        }
    }

    return record_package(&m, buf, len, owner_fd);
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
    if (transaction_begin() != 0) {
        free(buf);
        return 1;
    }
    r = install_bytes(buf, len);
    if (transaction_finish(r == 0) != 0)
        r = -1;
    /* On success, flag any prerequisites the user still needs (only the ones
     * not already installed). Advisory — a local install can't fetch them. */
    if (r == 0) {
        if (m.is_system)
            printf("installed system package %s %s\n", m.id, m.version);
        else
            printf("installed %s %s -> /apps/%s\n", m.id, m.version, m.id);
        warn_unmet_depends(&m);
    }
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
 * package is queued only when the signed repository offers a newer version.
 * Reuse the installed version when iterating the DB to avoid rereading it
 * once for each installed package. Dependencies still need a lookup. */
static int resolve(const char *name, herald_stanza_t *set, int *count,
                   int upgrade, const char *installed_version)
{
    herald_db_entry_t de;
    herald_stanza_t st;
    int i, f, slot;

    if (!manifest_is_bare_name(name)) {
        fprintf(stderr, "herald: invalid package name '%s'\n", name);
        return -1;
    }

    if (!installed_version) {
        int installed = db_find(name, &de);
        if (installed < 0) {
            fprintf(stderr, "herald: database error\n");
            return -1;
        }
        if (installed)
            installed_version = de.version;
    }
    if (!upgrade && installed_version) {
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
        if (installed_version)
            return 0;   /* locally installed package, not managed by this repo */
        fprintf(stderr, "herald: package '%s' not found in any repository\n", name);
        return -1;
    }
    if (installed_version && !herald_version_gt(st.version, installed_version)) {
        return 0;   /* current repository has no upgrade */
    }
    if (*count >= HERALD_MAX_INSTALL) {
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
            if (resolve(tok, set, count, upgrade, NULL) != 0) {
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

    if (mkdir_p(HERALD_CACHE_DIR) != 0) {
        fprintf(stderr, "herald: cannot create %s: %s\n", HERALD_CACHE_DIR, strerror(errno));
        return 1;
    }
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
    if (transaction_finish(1) != 0) return 1;
    for (i = 0; i < count; i++)
        printf("installed %s %s\n", set[i].name, set[i].version);
    return 0;
}

static int cmd_install_named(const char *name)
{
    static herald_stanza_t set[HERALD_MAX_INSTALL];
    int count = 0;

    if (!manifest_is_bare_name(name)) {
        fprintf(stderr, "herald: invalid package name\n");
        return 1;
    }
    if (resolve(name, set, &count, 0, NULL) != 0)
        return 1;
    if (count == 0) {
        printf("%s is already installed\n", name);
        return 0;
    }
    return apply_set(set, count);
}

static int plan_upgrades(const char *name, herald_stanza_t *set, int *count)
{
    if (name) {
        herald_db_entry_t entry;
        if (!manifest_is_bare_name(name)) {
            fprintf(stderr, "herald: invalid package name\n");
            return -1;
        }
        if (require_installed(name, &entry) != 0)
            return -1;
        return resolve(name, set, count, 1, entry.version);
    }

    herald_db_t db;
    if (db_read(&db) < 0) {
        fprintf(stderr, "herald: database error\n");
        return -1;
    }
    int rc = 0;
    for (size_t i = 0; i < db.count; i++) {
        herald_db_entry_t *entry = &db.entries[i];
        rc = resolve(entry->id, set, count, 1, entry->version);
        if (rc != 0)
            break;
    }
    free(db.entries);
    return rc;
}

static int cmd_upgrade(const char *name)
{
    static herald_stanza_t set[HERALD_MAX_INSTALL];
    int count = 0;
    if (plan_upgrades(name, set, &count) != 0)
        return 1;
    if (count == 0) {
        if (name)
            printf("no upgrade available for %s\n", name);
        else
            printf("no upgrades available\n");
        return 0;
    }
    return apply_set(set, count);
}

static int cmd_remove(const char *id)
{
    herald_db_entry_t e;
    int rc, legacy;

    if (!manifest_is_bare_name(id)) {
        fprintf(stderr, "herald: invalid package id\n");
        return 1;
    }
    if (require_installed(id, &e) != 0)
        return 1;

    /* Validate persisted exec names before using the legacy removal paths. */
    if (!manifest_is_bare_name(e.exec)) {
        fprintf(stderr, "herald: refusing %s: database entry has a malformed "
                        "exec field '%s' (not a bare filename)\n", id, e.exec);
        return 1;
    }

    if (transaction_begin() != 0)
        return 1;
    rc = txn_remove_owned(id);
    legacy = rc == 1;
    if (legacy)
        rc = txn_remove_legacy(&e);
    if (rc != 0 || db_remove(id) != 0) {
        fprintf(stderr, "herald: failed to stage removal of %s\n", id);
        transaction_finish(0);
        return 1;
    }
    if (transaction_finish(1) != 0)
        return 1;
    if (legacy) {
        char dir[256];
        snprintf(dir, sizeof(dir), "/apps/%s", id);
        if (rmdir(dir) != 0 && errno != ENOENT)
            fprintf(stderr, "herald: warning: could not remove %s: %s\n",
                    dir, strerror(errno));
    }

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
        if (strcmp(argv[2], "rollback") == 0 && syscall(SYS_INSTALL_COMMIT) != 0)
            fprintf(stderr, "herald: warning: kernel policy reload failed after rollback\n");
        printf("system update %s\n", argv[2]);
        return 0;
    }
    if (recovery < 0) {
        fprintf(stderr, "herald: update recovery failed\n");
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
