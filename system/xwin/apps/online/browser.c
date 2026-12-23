#include "online.h"
#include <sys/socket.h>
#include <sys/time.h>
#include <ctype.h>
#include <strings.h>
#include <sys/stat.h>
#include <pthread.h>

enum { MAX_BODY=256*1024, LINES=512, COLUMNS=60 };
typedef struct { char text[COLUMNS+1],href[LIMIT]; int heading; } line_t;
static line_t lines[LINES];
static char body[MAX_BODY+1],url[LIMIT],back[8][LIMIT],request[LIMIT];
static int total,first,depth,loading,result;
static pthread_t worker;
static const char home[]=
    "<h1>Welcome</h1><p>Read local HTML or enter an http:// address above.</p>"
    "<a href='about:guide'>Getting started</a>"
    "<h2>Keyboard</h2><p>Ctrl + L   Select address</p><p>Enter   Open</p>";
static const char guide[]=
    "<h1>Getting started</h1><p>Use absolute local paths and plain HTTP links.</p>"
    "<p>This reader displays text and links. Scripts never run.</p>"
    "<a href='about:home'>Return to start</a>";

static int remote(const char *s) {
    return !strncmp(s,"http://",7);
}

/* Resolve within the current origin. Never let a remote page select a
 * local file by sending file: links, control characters or other schemes. */
static void resolve(char *out,const char *href) {
    *out=0;
    if(!*href || *href=='#' || strpbrk(href,"\r\n\t")) return;
    if(remote(href) || !strcmp(href,"about:home") || !strcmp(href,"about:guide")) {
        snprintf(out,LIMIT,"%s",href);
        return;
    }
    if(strchr(href,':')) return;
    const char *slash=strrchr(url,'/');
    int base=0;
    if(remote(url)) {
        const char *host=strstr(url,"://")+3,*root=strchr(host,'/');
        if(!root) {
            int n=snprintf(out,LIMIT,"%s%s%s",url,*href=='/' ? "":"/",href);
            if(n<0 || n>=(int)LIMIT) *out=0;
            return;
        }
        base=*href=='/' ? root-url:slash+1-url;
    } else if(*url=='/') base=*href=='/' ? 0:slash+1-url;
    else return;
    if(base+strlen(href)>=LIMIT) return;
    memcpy(out,url,base);
    strcpy(out+base,href);
}

static void parse(void) {
    memset(lines,0,sizeof(lines));
    int row=0,col=0,heading=0,hidden=0;
    char link[LIMIT]="";
    for(char *p=body;*p && row<LINES;) {
        if(*p=='<') {
            char *end=strchr(p,'>');
            if(!end) break;
            *end=0;
            char *tag=p+1;
            p=end+1;
            if(!strncasecmp(tag,"script",6) || !strncasecmp(tag,"style",5) ||
               !strcasecmp(tag,"head")) hidden=1;
            if(!strcasecmp(tag,"/script") || !strcasecmp(tag,"/style") || !strcasecmp(tag,"/head"))
                hidden=0;
            if(hidden) continue;
            if(col) { row++; col=0; }
            heading=tolower((unsigned char)*tag)=='h' && isdigit((unsigned char)tag[1]);
            if(!strcasecmp(tag,"/a")) *link=0;
            if(!strncasecmp(tag,"a ",2)) {
                *link=0;
                for(char *v=tag+2;*v;v++) if(!strncasecmp(v,"href=",5)) {
                    v+=5;
                    char quote=(*v=='"' || *v==39) ? *v++:' ';
                    char *tail=strchr(v,quote);
                    if(tail) *tail=0;
                    if(strlen(v)<LIMIT) resolve(link,v);
                    break;
                }
            }
            continue;
        }
        if(hidden) { p++; continue; }
        if(*p=='\n' || *p=='\r') { p++; if(col) { row++; col=0; } continue; }
        if(isspace((unsigned char)*p) && !col) { p++; continue; }
        int n=1;
        while(n<4 && (p[n]&0xc0)==0x80) n++;
        if(col+n>(heading ? 42:COLUMNS)) { row++; col=0; continue; }
        line_t *line=&lines[row];
        line->heading=heading;
        if(!col) strcpy(line->href,link);
        if(!strncmp(p,"&amp;",5)) { line->text[col++]='&'; p+=5; }
        else { memcpy(line->text+col,p,n); col+=n; p+=n; }
    }
    total=row+!!col;
    first=0;
    snprintf(status,sizeof(status),"%d lines   /   Text view",total);
    klog("ONLINE_PAGE %d\n",total);
}

/* A bounded HTTP/1.0 text reader. No proxy, redirects, cookies or TLS
 * downgrade. Only plain HTTP targets reach this worker. */
static int response(int fd) {
    char headers[8192];
    int used=0;
    char *end=NULL;
    while(used<(int)sizeof(headers)-1) {
        int n=recv(fd,headers+used,sizeof(headers)-1-used,0);
        if(n<=0) return 0;
        used+=n;
        headers[used]=0;
        end=strstr(headers,"\r\n\r\n");
        if(end) break;
    }
    if(!end || (strncmp(headers,"HTTP/1.0 200 ",13) && strncmp(headers,"HTTP/1.1 200 ",13))) return 0;
    *end=0;
    int size=-1;
    char *line=headers;
    while((line=strstr(line,"\r\n"))!=NULL) {
        line+=2;
        if(!strncasecmp(line,"Transfer-Encoding:",18) || !strncasecmp(line,"Content-Encoding:",17))
            return 0;
        if(!strncasecmp(line,"Content-Length:",15)) {
            char *tail;
            long bytes=strtol(line+15,&tail,10);
            if(bytes<=0 || bytes>MAX_BODY || (*tail && *tail!='\r') || size>=0) return 0;
            size=(int)bytes;
        }
    }
    int count=used-(end+4-headers);
    if(size>=0 && count>size) return 0;
    memcpy(body,end+4,count);
    uint64_t start=kernel_tic_ms(0);
    while(count!=size) {
        if(kernel_tic_ms(0)-start>10000) return 0;
        int left=(size<0 ? MAX_BODY+1:size)-count;
        int n=recv(fd,body+count,left>4096 ? 4096:left,0);
        if(!n && size<0) break;
        if(n<=0 || count+n>MAX_BODY) return 0;
        count+=n;
    }
    body[count]=0;
    return count>0 && !memchr(body,0,count);
}

static int read_http(void) {
    if(!remote(request)) return 0;
    for(const unsigned char *p=(unsigned char*)request;*p;p++)
        if(*p<=32 || *p==127) return 0;
    const char *start=request+7;
    size_t n=strcspn(start,"/?#");
    if(!n || n>253 || memchr(start,'@',n)) return 0;
    char host[256],query[LIMIT*2+128];
    memcpy(host,start,n);
    host[n]=0;
    const char *path=start+n;
    int len=snprintf(query,sizeof(query),"GET %s%.*s HTTP/1.0\r\nHost: %s\r\nAccept: text/html,text/plain\r\nConnection: close\r\n\r\n",
                     *path=='/' ? "":"/",(int)strcspn(path,"#"),path,host);
    if(len<=0 || (size_t)len>=sizeof(query)) return 0;
    char *port=strchr(host,':');
    if(port) {
        *port++=0;
        if(!*host || !*port || strspn(port,"0123456789")!=strlen(port) ||
           strlen(port)>5 || atoi(port)<1 || atoi(port)>65535) return 0;
    }
    struct addrinfo hints={.ai_family=AF_INET,.ai_socktype=SOCK_STREAM},*addr=NULL;
    if(getaddrinfo(host,port ? port:"80",&hints,&addr)) return 0;
    int fd=socket(AF_INET,SOCK_STREAM,0),ok=0;
    if(fd>=0) {
        struct timeval timeout={.tv_sec=5};
        setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof(timeout));
        setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&timeout,sizeof(timeout));
        if(!connect(fd,addr->ai_addr,addr->ai_addrlen)) {
            int sent=0;
            while(sent<len) {
                int count=send(fd,query+sent,len-sent,0);
                if(count<=0) break;
                sent+=count;
            }
            ok=sent==len && response(fd);
        }
        close(fd);
    }
    freeaddrinfo(addr);
    return ok;
}

static void *fetch(void *unused) {
    int ok=read_http();
    __atomic_store_n(&result,ok ? 1:-1,__ATOMIC_RELEASE);
    return NULL;
}

static void navigate(const char *target,int save) {
    if(loading) return;
    char path[LIMIT];
    snprintf(path,sizeof(path),"%s",target);
    if(!strncmp(path,"file:///",8)) memmove(path,path+7,strlen(path+7)+1);
    if(save && *url && strcmp(url,path)) {
        if(depth==8) { memmove(back,back+1,7*LIMIT); depth--; }
        strcpy(back[depth++],url);
    }
    edit(0);
    strcpy(field,path);
    strcpy(url,path);
    total=first=0;
    if(!strcmp(path,"about:home")) strcpy(body,home);
    else if(!strcmp(path,"about:guide")) strcpy(body,guide);
    else if(!strncmp(path,"https://",8)) {
        strcpy(status,"HTTPS unavailable. This reader supports HTTP and local files.");
        return;
    }
    else if(remote(path) && !strpbrk(path," \t\r\n")) {
        strcpy(request,path);
        result=0;
        loading=!pthread_create(&worker,NULL,fetch,NULL);
        strcpy(status,loading ? "Loading page...":"Unable to start network worker");
        return;
    } else {
        struct stat st;
        FILE *f=NULL;
        if(*path=='/' && !stat(path,&st) && S_ISREG(st.st_mode) && st.st_size<=MAX_BODY)
            f=fopen(path,"rb");
        if(!f) { strcpy(status,"Enter an absolute HTML file path (max 256 KiB) or an HTTP URL."); return; }
        size_t n=fread(body,1,MAX_BODY,f);
        fclose(f);
        body[n]=0;
    }
    parse();
}
static void submit(void) { navigate(field,1); }
static void scroll(int by) {
    first+=by;
    int max=total-(height-184)/30;
    if(first>max) first=max;
    if(first<0) first=0;
}
static void start(const char *path) { navigate(path ? path:"about:home",0); }
static void tap(int x,int y) {
    if(loading) return;
    if(y<60) {
        if(x>=width-108) navigate("about:home",1);
        else if(x>=width-210 && depth) navigate(back[--depth],0);
    } else if(y<134) {
        if(x>=width-96) submit(); else edit(1);
    } else if(y>=150 && y<height-42) {
        int i=first+(y-150)/30;
        if(i<total && *lines[i].href) navigate(lines[i].href,1);
    }
}
static void paint(void) {
    button(width-210,9,90,"Back",depth ? BLUE:PLATE);
    button(width-108,9,88,"Home",BLUE);
    entry(20,76,width-128,"URL or local file",0);
    button(width-96,76,76,"Go",TEAL);
    graph_fill_round(canvas,20,134,width-40,height-175,14,WHITE);
    for(int i=first,y=150;i<total && y+27<height-42;i++,y+=30) {
        line_t *l=&lines[i];
        graph_set_clip(canvas,38,y,width-76,30);
        int advance=label(38,y,l->text,l->heading ? 21:15,*l->href ? BLUE:INK);
        if(*l->href) graph_fill_rect(canvas,38,y+(l->heading ? 26:20),advance,1,BLUE);
        graph_unset_clip(canvas);
    }
}
static int tick(uint64_t now) {
    int done=__atomic_load_n(&result,__ATOMIC_ACQUIRE);
    if(loading && done) {
        pthread_join(worker,NULL);
        loading=0;
        if(done>0) { klog("ONLINE_HTTP_OK %u\n",(unsigned)strlen(body)); parse(); }
        else strcpy(status,"Unable to load page. Check the address and connection.");
        dirty=1;
    }
    return loading ? 40:500;
}
static void finish(void) { if(loading) pthread_detach(worker); }
const page_t browser={"browser","Browser",start,paint,tap,submit,scroll,tick,finish};
