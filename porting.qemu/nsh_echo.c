// Test-only loopback peer. One TCP exchange or two small WebSocket sessions.
#include <sys/socket.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <wolfssl/wolfcrypt/hash.h>
#include <wolfssl/wolfcrypt/coding.h>

static int transfer(int fd, unsigned char *p, size_t n, int sending){
    while(n){
        int got=sending?send(fd,p,n,0):recv(fd,p,n,0);
        if(got<=0)return -1;
        p+=got;n-=got;
    }
    return 0;
}
static int websocket(int fd){
    char header[1024]={0};
    size_t i=0;
    while(i<sizeof(header)-1){
        if(transfer(fd,(unsigned char *)header+i,1,0))return -1;
        if(++i>=4 && !memcmp(header+i-4,"\r\n\r\n",4))break;
    }
    char *key=strstr(header,"Sec-WebSocket-Key: ");
    if(!key||strcspn(key+19,"\r\n")!=24)return -1;
    unsigned char challenge[61],hash[20],accept[40]={0};
    word32 n=sizeof(accept)-1;
    memcpy(challenge,key+19,24);
    memcpy(challenge+24,"258EAFA5-E914-47DA-95CA-C5AB0DC85B11",36);
    if(wc_ShaHash(challenge,60,hash)||Base64_Encode_NoNl(hash,20,accept,&n))return -1;
    int len=snprintf(header,sizeof(header),"HTTP/1.1 101 Switching Protocols\r\n"
        "Upgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n\r\n",accept);
    if(transfer(fd,(unsigned char *)header,len,1))return -1;
    for(int f=0;f<3;f++){
        unsigned char msg[128],mask[4];
        if(transfer(fd,msg,2,0)||!(msg[1]&128))return -1;
        size_t size=msg[1]&=127;
        if(size>125 || transfer(fd,mask,4,0)||transfer(fd,msg+2,size,0))return -1;
        for(int k=0;k<size;k++)msg[k+2]^=mask[k%4];
        if(msg[0]==136)return f==2?0:-1;
        if(msg[0]!=(f?130:129)||transfer(fd,msg,size+2,1))return -1;
    }
    return -1;
}
int main(int argc,char **argv){
    int tty=open("/dev/tty0",O_RDWR);
    if(tty<0)return 1;
    dup2(tty,1);
    if(tty!=1)close(tty);
    setbuf(stdout,NULL);
    int ws=argc>1 && !strcmp(argv[1],"ws");
    int port=ws?9877:9876;
    struct sockaddr_in addr={0};
    addr.sin_family=AF_INET;
    addr.sin_port=htons(port);
    addr.sin_addr.s_un.s_addr=htonl(INADDR_LOOPBACK);
    int s=socket(AF_INET,SOCK_STREAM,0);
    if(s<0 || bind(s,(struct sockaddr*)&addr,sizeof(addr)) || listen(s,2)){
        printf("NSH_PEER_FAILED %d\n",port);return 1;
    }
    printf("NSH_PEER_READY %d\n",port);
    for(int i=0;i<(ws?2:1);i++){
        uint32_t len=sizeof(addr);
        int fd=accept(s,(struct sockaddr*)&addr,&len);
        if(fd<0)return 1;
        printf("NSH_PEER_ACCEPT %d\n",port);
        unsigned char data[64];
        int n=ws?0:recv(fd,data,sizeof(data),0);
        int rc=ws?websocket(fd):(n<=0||transfer(fd,data,n,1));
        close(fd);
        if(rc)return 1;
        printf("NSH_PEER_OK %d %d\n",port,i);
    }
    close(s);
    return 0;
}
