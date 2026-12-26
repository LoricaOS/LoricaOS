/* Shared account formatting, password hashing and mounted first-boot setup. */
#include "install_internal.h"
#include <crypt.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int install_username_valid(const char *name)
{
    if (!name || !*name) return 0;
    for (size_t i = 0; name[i]; i++) {
        char c = name[i];
        if (i >= 31) return 0;
        if ((c >= 'a' && c <= 'z') || c == '_') continue;
        if (i && ((c >= '0' && c <= '9') || c == '-')) continue;
        return 0;
    }
    return 1;
}

int install_hash_password(const char *password, char *out, int outsz)
{
    static const char alphabet[] =
        "./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
    if (!password || !*password || !out || outsz < 128) return -1;
    unsigned char bytes[12];
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0) return -1;
    size_t done = 0;
    while (done < sizeof(bytes)) {
        ssize_t n = read(fd, bytes + done, sizeof(bytes) - done);
        if (n <= 0) break;
        done += (size_t)n;
    }
    close(fd);
    if (done != sizeof(bytes)) return -1;
    char salt[17] = "$6$";
    for (size_t i = 0; i < sizeof(bytes); ++i) salt[3 + i] = alphabet[bytes[i] % 64];
    salt[15] = '$';
    char *hashed = crypt(password, salt);
    if (!hashed || strncmp(hashed, "$6$", 3) || strlen(hashed) >= (size_t)outsz)
        return -1;
    snprintf(out, (size_t)outsz, "%s", hashed);
    return 0;
}

/* Account zero is the primary user, not an ambient administrator. The
 * separate admin credential defaults to the user's hash when omitted. */
int install_account_lines(char lines[ACCOUNT_FILES][256], const char *name,
                          const char *hash, const char *admin)
{
    if (!install_username_valid(name) || !hash || !*hash) return -1;
    if (!admin || !*admin) admin = hash;
    if (strpbrk(hash, ":\r\n") || strpbrk(admin, ":\r\n")) return -1;
    int lengths[] = {
        snprintf(lines[ACCOUNT_PASSWD], 256, "%s:x:0:0:%s:/home/%s:/bin/stsh\n",
                 name, name, name),
        snprintf(lines[ACCOUNT_SHADOW], 256, "%s:%s:19814:0:99999:7:::\n", name, hash),
        snprintf(lines[ACCOUNT_GROUP], 256, "%s:x:0:%s\nwheel:x:999:%s\n", name, name, name),
        snprintf(lines[ACCOUNT_ADMIN], 256, "%s\n", admin)
    };
    for (int i = 0; i < ACCOUNT_FILES; ++i)
        if (lengths[i] <= 0 || lengths[i] >= 256) return -1;
    return 0;
}

/* For /bin/configure on the Pi. The x86 installers never call this on the
 * live system: they personalize an offline copy of the factory image. */
int install_write_credentials(const char *username, const char *user_hash,
                              const char *admin_hash)
{
    static const char *paths[] = { "/etc/passwd", "/etc/shadow", "/etc/group", "/etc/aegis/admin" };
    static const int modes[] = { 0644, 0600, 0644, 0600 };
    char lines[ACCOUNT_FILES][256], home[80];
    int rc = -1;
    if (install_account_lines(lines, username, user_hash, admin_hash) < 0) goto out;
    for (int i = 0; i < ACCOUNT_FILES; ++i) {
        int fd = open(paths[i], O_WRONLY | O_CREAT | O_TRUNC, modes[i]);
        if (fd < 0) goto out;
        size_t len = strlen(lines[i]);
        ssize_t n = write(fd, lines[i], len);
        if (close(fd) != 0 || n != (ssize_t)len || chmod(paths[i], modes[i]) != 0)
            goto out;
    }
    snprintf(home, sizeof(home), "/home/%s", username);
    rc = install_make_home(home, 0, 0);
out:
    install_wipe(lines, sizeof(lines));
    return rc;
}

static int ensure_directory(const char *path)
{
    struct stat st;
    if (mkdir(path, 0755) != 0 && errno != EEXIST) return -1;
    return lstat(path, &st) == 0 && S_ISDIR(st.st_mode) ? 0 : -1;
}

static int set_directory_owner(const char *path, int uid, int gid)
{
    struct stat st;
    if (lstat(path, &st) != 0 || !S_ISDIR(st.st_mode)) return -1;
    if (st.st_uid == (uid_t)uid && st.st_gid == (gid_t)gid) return 0;
    return chown(path, uid, gid);
}

int install_make_home(const char *home, int uid, int gid)
{
    if (!home || !home[0] || uid < 0 || gid < 0) return -1;
    char pics[128];
    int n = snprintf(pics, sizeof(pics), "%s/Pictures", home);
    if (n < 0 || n >= (int)sizeof(pics)) return -1;
    /* Build the tree before transferring ownership, children first. */
    if (ensure_directory("/home") != 0 || ensure_directory(home) != 0 ||
        ensure_directory(pics) != 0 || set_directory_owner(pics, uid, gid) != 0)
        return -1;
    return set_directory_owner(home, uid, gid);
}
