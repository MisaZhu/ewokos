/* Compile main.c in a fake transport. No network requests or third-party video. */
#include <assert.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <netdb.h>

static const char *response, *redirect;
static int client_socket(void) {
    if (redirect && !*response) {
        response = redirect;
        redirect = NULL;
    }
    return open("/dev/null",O_RDWR);
}
static int receive_bytes(int fd, char *dst, size_t count, int flags) {
    (void)fd;
    (void)flags;
    if (count > 3) count = 3;
    if (count > strlen(response)) count = strlen(response);
    memcpy(dst, response, count);
    response += count;
    return (int) count;
}
#define socket(f,t,p) client_socket()
#define connect(a,b,c) ((void)(a),(void)(b),(void)(c),0)
#define send(fd,b,n,f) ((int)(n))
#define recv receive_bytes
#define main yt_main
#include "../main.c"
#undef main

int main(void) {
    char html[] = "<script>var ytInitialPlayerResponse={\"streamingData\":{\"formats\":["
       "{\"height\":240,\"url\":\"https://one.googlevideo.com/low\"},"
       "{\"height\":720,\"url\":\"https://two.googlevideo.com/high?a=1\\u0026b=2\"},"
       "{\"height\":1080,\"url\":\"https://notgooglevideo.com/malicious\"},"
       "{\"height\":2160,\"signatureCipher\":\"unavailable\"}]}};</script>";
    char out[CAP];
    assert(extract(html,out)==0);
    assert(!strcmp(out,"https://two.googlevideo.com/high?a=1&b=2"));
    assert(run("https://malformed@localhost/")==-1);
    assert(run("http://127.0.0.1/\r\nBogus: value")==-1);
    response = "HTTP/1.1 302 Found\r\nLocation: /../test.mp4?data=1\r\n\r\n";
    redirect = "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nContent-Type: video/mp4\r\n\r\nhello";
    assert(run("http://127.0.0.1/redirect")==0);
    disconnect();
    response = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
               "3\r\nabc\r\n2\r\nde\r\n0\r\n\r\n";
    assert(run("http://127.0.0.1/test.mp4")==0);
    disconnect();
    int fd = open("test.mp4",O_RDONLY);
    assert(read(fd,out,6)==5 && !memcmp(out,"hello",5));
    close(fd);
    fd = open("test-1.mp4",O_RDONLY);
    assert(read(fd,out,6)==5 && !memcmp(out,"abcde",5));
    close(fd);
    response = "HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\nshort";
    assert(run("http://127.0.0.1/partial.mp4")==-1);
    disconnect();
    assert(access("partial.mp4",F_OK)!=0);
    puts("PASS yt-dlp offline stream selection, HTTP framing, collision and truncation");
    return 0;
}
