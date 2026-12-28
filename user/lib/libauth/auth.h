/* auth.h — shared authentication library for Aegis.
 * Used by /bin/login (text) and /bin/bastion (graphical). */
#ifndef AUTH_H
#define AUTH_H

/* Look up username in /etc/passwd.
 * Returns 0 on success, -1 on failure.
 * Fills uid, gid, home, shell from the matching entry. */
int auth_lookup_passwd(const char *username, int *uid, int *gid,
                       char *home, int homelen, char *shell, int shelllen);

/* Look up shadow hash for username in /etc/shadow.
 * Requires CAP_KIND_AUTH. Returns 0 on success, -1 on failure. */
int auth_lookup_shadow(const char *username, char *hash, int hashlen);

/* Verify password against a shadow hash using crypt().
 * Returns 0 on match, -1 on mismatch or error. */
int auth_verify(const char *password, const char *hash);

/* Full authentication check: passwd + shadow + crypt.
 * Returns 0 on success, -1 on failure.
 * On success, fills uid, gid, home (homelen), shell (shelllen). */
int auth_check(const char *username, const char *password,
               int *uid, int *gid,
               char *home, int homelen, char *shell, int shelllen);

/* Set process identity (setgid then setuid), after successful binding in this
 * SAME process. Returns 0 on success, -1 on any failure; never exec on failure. */
int auth_set_identity(int uid, int gid);

/* Bind the just-authenticated identity in THIS process before switching it.
 * Returns 0 on success, -1 on failure. This is NOT admin authorization.
 * Independent children lose authentication/binding; authenticate -> bind ->
 * setgid/setuid -> exec must remain in one process (no intervening fork).
 * Admin executables must independently use the trusted login -elevate helper. */
int auth_elevate_session(int uid, int gid);

#endif /* AUTH_H */
