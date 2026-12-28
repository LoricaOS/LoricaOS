/* ZIP and gzip-compressed tar. Only regular files and directories are
 * materialized. A failed extraction never removes a preexisting file. */
#define _GNU_SOURCE
#include "pack.h"
#include <archive.h>
#include <archive_entry.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int fail(pack_t *p,const char *what,const char *name)
{
    if (!p->error[0])
        snprintf(p->error,sizeof(p->error),"%.100s  %.150s",what ? what : "Archive error",name);
    return -1;
}

static int tick(pack_t *p,const char *name)
{
    return p->tick && p->tick(name,p->files,p->done) ? fail(p,"Cancelled",name) : 0;
}

static int relative(const char *path)
{
    if (!*path || *path=='/' || strpbrk(path,"\r\n\\")) return 0;
    for (const char *s=path; s; ) {
        size_t n=strcspn(s,"/");
        if (!n || (n==1 && *s=='.') || (n==2 && !strncmp(s,"..",2))) return 0;
        s=s[n]?s+n+1:NULL;
    }
    return 1;
}

static int add(pack_t *p,struct archive *out,const char *src,const char *name,
               const struct stat *target,int depth)
{
    struct stat st;
    if (depth>24 || strlen(name)>=512 || !relative(name)) return fail(p,"Unsupported path",name);
    if (lstat(src,&st)) return fail(p,strerror(errno),src);
    if (target->st_dev==st.st_dev && target->st_ino==st.st_ino)
        return fail(p,"Choose a destination outside the source",src);
    int folder=S_ISDIR(st.st_mode);
    if (!folder && !S_ISREG(st.st_mode)) return fail(p,"Unsupported item",name);
    if (tick(p,name)) return -1;
    struct archive_entry *e=archive_entry_new();
    if (!e) return fail(p,"Out of memory",name);
    archive_entry_set_pathname(e,name);
    archive_entry_set_filetype(e,folder ? AE_IFDIR : AE_IFREG);
    archive_entry_set_perm(e,folder ? 0755 : 0644);
    archive_entry_set_mtime(e,st.st_mtime,0);
    archive_entry_set_size(e,folder ? 0 : st.st_size);
    int rc=archive_write_header(out,e);
    archive_entry_free(e);
    if (rc!=ARCHIVE_OK) return fail(p,archive_error_string(out),name);
    if (folder) {
        DIR *dir=opendir(src);
        if (!dir) return fail(p,strerror(errno),src);
        for (;;) {
            errno=0;
            struct dirent *d=readdir(dir);
            if (!d) { if (errno) rc=fail(p,strerror(errno),src); break; }
            if (!strcmp(d->d_name,".") || !strcmp(d->d_name,"..")) continue;
            char next[768],entry[512];
            if (snprintf(next,sizeof(next),"%s/%s",src,d->d_name)>=(int)sizeof(next) ||
                snprintf(entry,sizeof(entry),"%s/%s",name,d->d_name)>=(int)sizeof(entry)) {
                rc=fail(p,"Path too long",name);
                break;
            }
            rc=add(p,out,next,entry,target,depth+1);
            if (rc) break;
        }
        closedir(dir);
        return rc;
    }
    int fd=open(src,O_RDONLY);
    if (fd<0) return fail(p,strerror(errno),name);
    off_t left=st.st_size;
    while (left) {
        unsigned char buf[16384];
        ssize_t n=read(fd,buf,left<(off_t)sizeof(buf)?(size_t)left:sizeof(buf));
        if (n<0 && errno==EINTR) continue;
        if (n<=0) { rc=fail(p,"Input changed or became unreadable",src); break; }
        if (archive_write_data(out,buf,n)!=n) { rc=fail(p,archive_error_string(out),name); break; }
        left-=n;
        p->done+=n;
        if ((rc=tick(p,name))) break;
    }
    close(fd);
    if (!rc) ++p->files;
    return rc;
}

int pack_write(pack_t *p,const char *fmt,const char *path,char **files)
{
    int zip=!strcmp(fmt,"zip");
    if (!files || !*files || (!zip && strcmp(fmt,"tar.gz"))) return fail(p,"Unknown format or no files",fmt);
    struct archive *out=archive_write_new();
    if (!out) return fail(p,"Out of memory",path);
    int rc=zip ? archive_write_set_format_zip(out) : archive_write_set_format_pax_restricted(out);
    if (!rc && !zip) rc=archive_write_add_filter_gzip(out);
    if (rc) { fail(p,archive_error_string(out),path); archive_write_free(out); return -1; }
    int fd=open(path,O_CREAT|O_WRONLY|O_EXCL,0644);
    if (fd<0) { fail(p,strerror(errno),path); archive_write_free(out); return -1; }
    struct stat target;
    if (fstat(fd,&target) || archive_write_open_fd(out,fd)!=ARCHIVE_OK)
        rc=fail(p,"Cannot initialize archive",path);
    for (int i=0; !rc && files[i]; ++i) {
        const char *leaf=strrchr(files[i],'/');
        leaf=leaf ? leaf+1 : files[i];
        for (int j=0;j<i;++j) {
            const char *prev=strrchr(files[j],'/');
            if (!strcmp(leaf,prev ? prev+1 : files[j])) rc=fail(p,"Duplicate name",leaf);
        }
        if (!rc) rc=add(p,out,files[i],leaf,&target,0);
    }
    if (archive_write_close(out)!=ARCHIVE_OK) rc=fail(p,archive_error_string(out),path);
    archive_write_free(out);
    if (fsync(fd)) rc=fail(p,strerror(errno),path);
    if (close(fd)) rc=fail(p,strerror(errno),path);
    if (rc) unlink(path);
    return rc;
}

static int directory(const char *s)
{
    struct stat st;
    if (!mkdir(s,0755)) return 0;
    if (errno!=EEXIST || lstat(s,&st)) return -1;
    if (!S_ISDIR(st.st_mode)) { errno=ENOTDIR; return -1; }
    return 0;
}

static int extract(pack_t *p,struct archive *in,const char *dest,const char *name,int folder)
{
    char file[1024];
    if (!*dest || snprintf(file,sizeof(file),"%s/%s",dest,name)>=(int)sizeof(file))
        return fail(p,"Destination path too long",name);
    for (char *s=file+strlen(dest); *s; ++s) {
        if (*s!='/') continue;
        *s=0;
        if (directory(file)) return fail(p,strerror(errno),file);
        *s='/';
    }
    if (folder) return directory(file) ? fail(p,strerror(errno),file) : 0;
    int fd=open(file,O_WRONLY|O_CREAT|O_EXCL,0644);
    if (fd<0) return fail(p,strerror(errno),name);
    int rc=0;
    while (!rc) {
        unsigned char buf[16384];
        ssize_t n=archive_read_data(in,buf,sizeof(buf));
        if (n<0) { rc=fail(p,archive_error_string(in),name); break; }
        if (!n) break;
        ssize_t at=0;
        while (at<n) {
            ssize_t m=write(fd,buf+at,n-at);
            if (m<0 && errno==EINTR) continue;
            if (m<=0) { rc=fail(p,strerror(errno),file); break; }
            at+=m;
        }
        p->done+=at;
        if (!rc) rc=tick(p,name);
    }
    if (close(fd)) rc=fail(p,strerror(errno),file);
    if (rc) unlink(file);
    else ++p->files;
    return rc;
}

int pack_read(pack_t *p,const char *path,const char *dest,const char *only,int flatten)
{
    struct archive *in=archive_read_new();
    if (!in) return fail(p,"Out of memory",path);
    archive_read_support_format_zip(in);
    archive_read_support_format_tar(in);
    archive_read_support_filter_gzip(in);
    int rc=0,found=0;
    if (archive_read_open_filename(in,path,32768)!=ARCHIVE_OK)
        rc=fail(p,archive_error_string(in),path);
    struct archive_entry *e;
    while (!rc) {
        int status=archive_read_next_header(in,&e);
        if (status==ARCHIVE_EOF) break;
        if (status!=ARCHIVE_OK) { rc=fail(p,archive_error_string(in),path); break; }
        const char *raw=archive_entry_pathname(e);
        if (!raw || strlen(raw)>=512) { rc=fail(p,"Unreadable or long name",path); break; }
        while (!strncmp(raw,"./",2)) raw+=2;
        if (!*raw || !strcmp(raw,".")) continue;
        char name[512]; strcpy(name,raw);
        size_t n=strlen(name);
        if (name[n-1]=='/') name[--n]=0;
        int folder=archive_entry_filetype(e)==AE_IFDIR;
        if (only && strcmp(name,only)) continue;
        if (archive_entry_hardlink(e) || archive_entry_symlink(e) ||
            (!folder && archive_entry_filetype(e)!=AE_IFREG) || !relative(name)) {
            rc=fail(p,"Unsupported item",name);
            break;
        }
        found=1;
        if (tick(p,name)) { rc=-1; break; }
        if (p->item && p->item(name,folder,archive_entry_size(e))) {
            rc=fail(p,"Listing limit reached",name);
            break;
        }
        const char *slash=strrchr(name,'/');
        if (dest) rc=extract(p,in,dest,flatten && slash ? slash+1 : name,folder);
        if (only) break;
    }
    if (!rc && only && !found) rc=fail(p,"No such member",only);
    if (archive_read_close(in)!=ARCHIVE_OK && !rc) rc=fail(p,archive_error_string(in),path);
    archive_read_free(in);
    return rc;
}
