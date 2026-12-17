/* Test link only. Stop one client at its second draft publication. Do not
 * add an artificial sync: observe Glyph's own content and directory fsync. */
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int __real_rename(const char *, const char *);
int __real_fsync(int);
static int drafts, renamed;

static void stop_client(const char *where)
{
    dprintf(2,"[DRAFT-CUT] %s %s\n",CLIENT,where);
    for (;;) sleep(60);
}

int __wrap_rename(const char *src, const char *dst)
{
    if (!strstr(src,"/.lorica-drafts/.stage-") || ++drafts != 2)
        return __real_rename(src,dst);
    if (!AFTER) stop_client("before rename");
    int rc = __real_rename(src,dst);
    if (!rc) renamed = 1;
    return rc;
}

int __wrap_fsync(int fd)
{
    int rc = __real_fsync(fd);
    struct stat st;
    if (renamed && !rc && !fstat(fd,&st) && S_ISDIR(st.st_mode))
        stop_client("after directory sync");
    return rc;
}
