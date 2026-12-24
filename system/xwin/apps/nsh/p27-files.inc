/* Bounded, cooperative File Manager jobs. No user-supplied shell strings,
 * no implicit replacement and no deletion of a source before verification.
 * Each step advances one file, directory or I/O chunk. Failure and
 * cancellation can also perform bounded synchronous rollback. */
enum { F_NODES=256, F_DEPTH=16, F_BYTES=64*1024*1024, F_CHUNK=32768 };
enum file_phase { F_IDLE,F_SCAN,F_COPY,F_VERIFY,F_REMOVE };
typedef struct {
    char path[MAXPATH];
    struct stat st;
    uint64_t id,created;
    int depth,written;
} file_item;
typedef struct {
    enum file_phase phase;
    int remove,move,count,index,removed;
    int in,out,offset,total,bytes;
    char target[MAXPATH];
    file_item items[F_NODES];
    unsigned char buf[F_CHUNK],readback[F_CHUNK];
} file_job;
static file_job *job;
static int file_manager,files_home_ok;

/* EwokOS stat does not populate st_ino. Use the VFS node identity in
 * addition to owner, type and length when checking for replacements. */
static uint64_t file_id(const char *path) {
#ifdef __ewokos__
    fsinfo_t info;
    return vfs_get_by_name(path,&info) ? 0:info.node;
#else
    struct stat st;
    return lstat(path,&st) ? 0:st.st_ino;
#endif
}
static uint64_t file_fd_id(int fd) {
#ifdef __ewokos__
    fsinfo_t info;
    return vfs_get_by_fd(fd,&info) ? 0:info.node;
#else
    struct stat st;
    return fstat(fd,&st) ? 0:st.st_ino;
#endif
}
static int file_part(const char *p,size_t n) {
    if(!n || n>=FS_NODE_NAME_MAX || (n==1 && *p=='.') ||
       (n==2 && !memcmp(p,"..",2))) return 0;
    for(size_t i=0;i<n;i++)
        if((unsigned char)p[i]<32 || p[i]==127 || p[i]=='/') return 0;
    return 1;
}
/* Check every prefix, even on a non-existent destination. Require a real,
 * user-owned home, not a string supplied by a script or an environment. */
static int file_path(const char *p,int owned,int parent_only,struct stat *result) {
    size_t base=strlen(home);
    if(*p!='/' || strlen(p)>=MAXPATH || !utf8((const unsigned char*)p)) return 0;
    if(owned && (!files_home_ok || base<2 || strncmp(p,home,base) || p[base]!='/'))return 0;
    struct stat st;
    if(!strcmp(p,"/"))return !owned && !lstat(p,result);
    char path[MAXPATH];
    strcpy(path,p);
    for(char *part=path+1;;) {
        char *end=strchr(part,'/');
        if(!end)end=part+strlen(part);
        if(!file_part(part,end-part))return 0;
        int last=!*end;
        if(last && parent_only)return 1;
        *end=0;
        if(lstat(path,&st) || (owned && (size_t)(end-path)>=base && st.st_uid!=getuid()))return 0;
        if(last) {
            if(!S_ISDIR(st.st_mode) && !S_ISREG(st.st_mode))return 0;
            *result=st;
            return 1;
        }
        if(!S_ISDIR(st.st_mode))return 0;
        *end='/';
        part=end+1;
    }
}
static int file_destination(const char *p) {
    struct stat st;
    return file_path(p,1,1,&st) && lstat(p,&st)!=0 && errno==ENOENT;
}
static int file_matches(const file_item *item,const char *path,int dest,int check_size) {
    struct stat st;
    if(!file_path(path,1,0,&st) || file_id(path)!=(dest?item->created:item->id))return 0;
    if(S_ISDIR(item->st.st_mode))return S_ISDIR(st.st_mode);
    return S_ISREG(st.st_mode) && (!check_size ||
        (st.st_size==item->st.st_size && (dest || item->st.st_mtime==st.st_mtime)));
}
static void file_target(char *dest,const file_item *item) {
    /* Combined length checked during scan. */
    strcpy(dest,job->target);
    strcat(dest,item->path+strlen(job->items[0].path));
}
static int file_chunk(int fd,unsigned char *buf,int size,int writing);
/* Roll back only an unchanged copy (including its confirmed partial
 * prefix). If either path has changed, prefer leaving both files in place. */
static int file_unchanged(file_item *item,const char *dest) {
    if(!file_matches(item,item->path,0,1))return 0;
    int a=open(item->path,O_RDONLY|O_NOFOLLOW|O_NONBLOCK);
    if(a<0)return 0;
    int b=open(dest,O_RDONLY|O_NOFOLLOW|O_NONBLOCK);
    int ok=b>=0 && file_fd_id(a)==item->id && file_fd_id(b)==item->created;
    for(int left=item->written;ok && left>0;) {
        int n=left>F_CHUNK ? F_CHUNK:left;
        ok=file_chunk(a,job->buf,n,0) && file_chunk(b,job->readback,n,0) &&
            !memcmp(job->buf,job->readback,n);
        left-=n;
    }
    char c;
    if(ok)ok=read(b,&c,1)==0;
    close(a);
    if(b>=0)close(b);
    return ok && file_matches(item,dest,1,0);
}
static void file_stop(int rollback) {
    if(!job)return;
    if(job->in>=0) close(job->in);
    if(job->out>=0) close(job->out);
    /* Once source removal has started, the verified destination may
     * already be the last copy. It must never be rolled back. */
    if(rollback && !job->removed)for(int i=job->count-1;i>=0;i--) {
        file_item *item=&job->items[i];
        if(!item->created)continue;
        char dest[MAXPATH];
        file_target(dest,item);
        if(!file_matches(item,dest,1,0))continue;
        if(S_ISDIR(item->st.st_mode))rmdir(dest);
        else if(file_unchanged(item,dest))unlink(dest);
    }
    free(job);
    job=NULL;
}
static const char *file_add(const char *path,int depth) {
    if(depth>F_DEPTH || job->count==F_NODES)return "Too many files or folders";
    file_item *item=&job->items[job->count];
    if(!file_path(path,1,0,&item->st) || !(item->id=file_id(path)))
        return "Use your home folder. Links and special files are unsupported";
    if(!job->remove && S_ISREG(item->st.st_mode)) {
        if(item->st.st_size<0 || item->st.st_size>F_BYTES-job->total)return "Limit is 64 MiB per item";
        job->total+=item->st.st_size;
    }
    strcpy(item->path,path);
    item->depth=depth;
    if(!job->remove && strlen(job->target)+strlen(path)-strlen(job->items[0].path)>=MAXPATH)
        return "Destination path too long";
    job->count++;
    return NULL;
}
static const char *file_scan(file_item *item) {
    if(!S_ISDIR(item->st.st_mode))return NULL;
    if(!file_matches(item,item->path,0,1))return "Source folder changed";
    DIR *d=opendir(item->path);
    if(!d)return "Cannot read folder";
    const char *err=NULL;
    for(;;) {
        errno=0;
        struct dirent *e=readdir(d);
        if(!e) {
            if(errno)err="Cannot enumerate folder";
            break;
        }
        if(!strcmp(e->d_name,".") || !strcmp(e->d_name,".."))continue;
        char p[MAXPATH];
        int n=snprintf(p,sizeof(p),"%s/%s",item->path,e->d_name);
        if(!file_part(e->d_name,strlen(e->d_name)) || n<1 || n>=MAXPATH) {
            err="Unsupported file name or path too long"; break;
        }
        if((err=file_add(p,item->depth+1)))break;
    }
    closedir(d);
    return err;
}
static int file_chunk(int fd,unsigned char *buf,int size,int writing) {
    while(size>0) {
        int n=writing ? write(fd,buf,size):read(fd,buf,size);
        if(n<=0)return 0;
        size-=n; buf+=n;
    }
    return 1;
}
static const char *file_transfer(file_item *item,int verify) {
    char dest[MAXPATH];
    file_target(dest,item);
    if(job->in<0) {
        if(!file_matches(item,item->path,0,1))return "Source changed";
        if(verify) {
            if(!file_matches(item,dest,1,1))return "Destination changed";
        } else if(!file_destination(dest))return "Destination exists or is not writable";
        if(S_ISDIR(item->st.st_mode)) {
            if(!verify && (mkdir(dest,0700) || !(item->created=file_id(dest))))return "Cannot create folder";
            job->index++;
            return NULL;
        }
        job->in=open(item->path,O_RDONLY|O_NOFOLLOW|O_NONBLOCK);
        if(job->in<0 || file_fd_id(job->in)!=item->id)return "Cannot open source";
        if(verify) {
            job->out=open(dest,O_RDONLY|O_NOFOLLOW|O_NONBLOCK);
            if(job->out<0 || file_fd_id(job->out)!=item->created)return "Cannot verify copy";
        } else {
            job->out=open(dest,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600|(item->st.st_mode&0100));
            if(job->out<0 || !(item->created=file_fd_id(job->out)))return "Cannot create destination";
        }
    }
    int n=item->st.st_size-job->offset;
    if(n>F_CHUNK)n=F_CHUNK;
    if(!file_chunk(job->in,job->buf,n,0))return "Source read failed";
    if(verify) {
        if(!file_chunk(job->out,job->readback,n,0) || memcmp(job->buf,job->readback,n))
            return "Copy verification failed";
    } else {
        if(!file_chunk(job->out,job->buf,n,1))return "Write failed. Check free space";
        item->written+=n;
        job->bytes+=n;
    }
    job->offset+=n;
    if(job->offset==item->st.st_size) {
        char c;
        if(read(job->in,&c,1)!=0 || (verify && read(job->out,&c,1)!=0))return "Length changed";
        int a=close(job->in),b=close(job->out);
        job->in=job->out=-1;
        if(a || b || !file_matches(item,dest,1,1))return "Cannot finish copy";
        job->offset=0;
        if(job->phase!=F_REMOVE)job->index++;
    }
    return NULL;
}
static const char *file_step(void) {
    file_item *item=&job->items[job->index];
    if(job->phase==F_SCAN) {
        const char *err=file_scan(item);
        if(err)return err;
        if(++job->index==job->count) {
            job->phase=job->remove ? F_REMOVE:F_COPY;
            job->index=job->remove ? job->count-1:0;
        }
    } else if(job->phase==F_REMOVE) {
        if(!file_matches(item,item->path,0,1))return "Source changed. Removal stopped";
        if(job->move) {
            /* The whole tree already passed F_VERIFY. Compare this file
             * again immediately before removal, even if its size and
             * timestamps match. VFS has no atomic compare-and-unlink. */
            if(S_ISREG(item->st.st_mode)) {
                const char *err=file_transfer(item,1);
                if(err || job->in>=0)return err;
                if(!file_matches(item,item->path,0,1))return "Source changed. Removal stopped";
            } else {
                char dest[MAXPATH];
                file_target(dest,item);
                if(!file_matches(item,dest,1,1))return "Destination changed. Removal stopped";
            }
        }
        if(S_ISDIR(item->st.st_mode) ? rmdir(item->path):unlink(item->path))return "Could not remove item";
        job->removed++;
        if(--job->index<0)job->phase=F_IDLE;
    } else {
        const char *err=file_transfer(item,job->phase==F_VERIFY);
        if(err)return err;
        if(job->index==job->count) {
            job->phase=job->phase==F_COPY ? F_VERIFY:job->move ? F_REMOVE:F_IDLE;
            job->index=job->move && job->phase==F_REMOVE ? job->count-1:0;
        }
    }
    return NULL;
}
static int file_progress(void) {
    if(job->phase==F_IDLE)return 100;
    if(job->phase==F_SCAN)return 0;
    if(job->phase==F_REMOVE)return job->remove ? 100*job->removed/job->count:90+10*job->removed/job->count;
    if(job->phase==F_COPY)return job->total ? (int)(60LL*job->bytes/job->total):60*job->index/job->count;
    return 60+30*job->index/job->count;
}
static const char *file_start(const char *op,const char *src,const char *dest) {
    if(!strcmp(op,"create") || !strcmp(op,"mkdir")) {
        if(!file_destination(src))return "Already exists or outside your home folder";
        if(!strcmp(op,"mkdir"))return mkdir(src,0700) ? "Cannot create folder":NULL;
        int fd=open(src,O_CREAT|O_EXCL|O_WRONLY|O_NOFOLLOW,0600);
        return fd<0 || close(fd) ? "Cannot create file":NULL;
    }
    int remove=!strcmp(op,"delete"),move=!strcmp(op,"move") || !strcmp(op,"rename");
    if(!remove) {
        if(!move && strcmp(op,"copy"))return "Unknown file operation";
        if(!file_destination(dest))return "Destination exists or is outside your home folder";
        if(!strncmp(dest,src,strlen(src)) && dest[strlen(src)]=='/')return "Cannot copy into itself";
    }
    job=calloc(1,sizeof(*job));
    if(!job)return "Not enough memory";
    job->in=job->out=-1;
    job->phase=F_SCAN;
    job->remove=remove;
    job->move=move;
    if(!remove)strcpy(job->target,dest);
    return file_add(src,0);
}
