#ifndef	_SYS_SOCKET_H
#define	_SYS_SOCKET_H	

#include <stdint.h>
#include <sys/uio.h>
#include <netinet/in.h>

#define SOL_SOCKET  0xFFFF
#define SO_REUSEADDR 0x0002
#define SO_SNDTIMEO 0x1005
#define SO_RCVTIMEO 0x1006
#define SO_ERROR    0x1007
#define SO_KEEPALIVE 0x0008
#define SO_TYPE      0x1008
#define SO_BROADCAST 0x1003
#define SO_LINGER    0x1004
#define SO_RCVBUF    0x1009
#define SO_SNDBUF    0x100a
#define SO_REUSEPORT 0x100b
#define MSG_CTRUNC   0x08

/*
 * Standard recv/send flag constants (Linux values).  The current stack
 * ignores them: sockets are driven non-blocking via fcntl(O_NONBLOCK),
 * there is no SIGPIPE to suppress, and MSG_PEEK is not implemented, so
 * callers must not rely on peek semantics (e.g. lighttpd mod_extforward
 * PROXY-protocol sniffing is left unconfigured).
 */
#define MSG_OOB       0x01
#define MSG_PEEK      0x02
#define MSG_DONTROUTE 0x04
#define MSG_TRUNC     0x20
#define MSG_DONTWAIT  0x40
#define MSG_WAITALL   0x100
#define MSG_NOSIGNAL  0x4000

typedef unsigned short int sa_family_t;

struct sockaddr
{
  sa_family_t sa_family;
  unsigned char sa_data[14];
};

#define h_addr h_addr_list[0] 

struct cmsghdr {
  uint32_t cmsg_len;
  int cmsg_level;
  int cmsg_type;
};

#define SCM_RIGHTS      1
#define SCM_CREDENTIALS 2
#define CMSG_ALIGN(len) (((len) + sizeof(size_t) - 1) & ~(sizeof(size_t) - 1))
#define CMSG_DATA(cmsg) ((unsigned char *)(cmsg) + CMSG_ALIGN(sizeof(struct cmsghdr)))
#define CMSG_SPACE(len) (CMSG_ALIGN(sizeof(struct cmsghdr)) + CMSG_ALIGN(len))
#define CMSG_LEN(len)   (CMSG_ALIGN(sizeof(struct cmsghdr)) + (len))
#define CMSG_FIRSTHDR(msg) ((msg)->msg_controllen >= sizeof(struct cmsghdr) ? \
    (struct cmsghdr *)(msg)->msg_control : (struct cmsghdr *)0)
#define CMSG_NXTHDR(msg, cmsg) ((cmsg) == 0 ? CMSG_FIRSTHDR(msg) : \
    (((unsigned char *)(cmsg) + CMSG_ALIGN((cmsg)->cmsg_len) + \
      CMSG_ALIGN(sizeof(struct cmsghdr)) > \
      (unsigned char *)(msg)->msg_control + (msg)->msg_controllen) ? \
     (struct cmsghdr *)0 : \
     (struct cmsghdr *)((unsigned char *)(cmsg) + CMSG_ALIGN((cmsg)->cmsg_len))))

struct hostent {
     char  *h_name;         /* official name of host */
     char **h_aliases;         /* alias list */
     int    h_addrtype;       /* host address type */
     int    h_length;         /* length of address */
     char **h_addr_list;        /* list of addresses */
 };

  struct addrinfo {
          int              ai_flags;
          int              ai_family;
          int              ai_socktype;
          int              ai_protocol;
          uint32_t         ai_addrlen;
          struct sockaddr  *ai_addr;
          char            *ai_canonname;
          struct addrinfo   *ai_next;
 };



struct iphdr {
         uint8_t   tos;
         uint16_t  tot_len;
         uint16_t  id;
         uint16_t  frag_off;
         uint8_t   ttl;
         uint8_t   protocol;
         uint16_t  check;
         uint32_t  saddr;
         uint32_t  daddr;
};

struct ip {
    uint8_t  ip_hl:4,     
            ip_v:4;       
    uint8_t  ip_tos;      
    int16_t   ip_len;     
    uint16_t ip_id;       
    int16_t   ip_off;     
    uint8_t  ip_ttl;      
    uint8_t  ip_p;         
    uint16_t ip_sum;       
    struct   in_addr ip_src,ip_dst; 
};


/* POSIX layout: ss_family at offset 0 like struct sockaddr (no BSD
 * ss_len byte), so generic code reading ss_family sees the real family. */
struct sockaddr_storage {
    sa_family_t ss_family;     /* address family */

    // all this is padding, implementation specific, ignore it:
    char      __ss_pad1[6];
    int64_t   __ss_align;
    char      __ss_pad2[112];
};

struct msghdr {
	void            *msg_name;     
	uint32_t        msg_namelen;   
	struct          iovec *msg_iov;
	int             msg_iovlen;    
	void            *msg_control;  
	uint32_t        msg_controllen;
	int             msg_flags;     
};


#define SHUT_RD   0
#define SHUT_WR   1
#define SHUT_RDWR 2

#define SOCK_STREAM   1
#define SOCK_DGRAM    2
#define SOCK_RAW      3
#define SOCK_SEQPACKET 5
#define SOCK_CLOEXEC  0x80000
#define SOCK_NONBLOCK 0x800
#define SOCK_TYPE_MASK (~(SOCK_CLOEXEC | SOCK_NONBLOCK))

/* Maximum listen() backlog accepted by the netd stack. */
#define SOMAXCONN     128

#define AF_UNSPEC 0
#define AF_UNIX   1
#define AF_LOCAL  AF_UNIX
#define PF_UNIX   AF_UNIX
#define AF_INET   2
/* Address-family constants only: the netd stack is IPv4-only and has no
 * unix-domain transport; code may still reference these in comparisons. */
#define AF_INET6  10
#define PF_LOCAL AF_LOCAL
#define PF_UNSPEC AF_UNSPEC
#define PF_INET AF_INET
#define PF_INET6 AF_INET6


#define NETD_SET_PROTOL    0
#define NETD_SET_ADDRESS   1
#define NETD_GET_ADDRESS   2

#define SOCK_OPEN       1
#define SOCK_SENDTO     2
#define SOCK_RECVFROM   3
#define SOCK_BIND       4
#define SOCK_LISTEN     5
#define SOCK_ACCEPT     6
#define SOCK_SEND       7
#define SOCK_RECV       8 
#define SOCK_CLOSE      9 
#define SOCK_LINK       10
#define SOCK_CONNECT    11
#define SOCK_SETOPT     12
#define SOCK_GETOPT     13
#define SOCK_PAIR       14
/* Batch receive: one IPC returns up to `max` datagrams as
   [i32 count][ (i32 len, i32 addrlen, payload, addr) * count ][i32 errno]. */
#define SOCK_RECVFROM_BATCH 15
#define SOCK_GETNAME    16
#define SOCK_GETPEER    17

#define SOCK_REQUEST    100
#define SOCK_ACK        101



#define NETD_SENDTO     3
#define NETD_RECVFROM   4


int socket (int domain, int type, int protocol);

int socketpair (int domain, int type, int protocol,
		       int fds[2]);
int bind (int fd, const struct sockaddr* addr, uint32_t len);
int getsockname (int fd, struct sockaddr* addr,
			uint32_t * len);
int connect (int fd, const struct sockaddr* addr, uint32_t len);
int getpeername (int fd, struct sockaddr* addr,
			uint32_t * len);
int32_t send (int fd, const void *buf, uint32_t n, int flags);
int32_t recv (int fd, void *buf, uint32_t n, int flags);
int32_t sendto (int fd, const void *buf, uint32_t n,
		       int flags, const struct sockaddr* addr,
		       uint32_t addr_len);
int32_t recvfrom (int fd, void * buf, uint32_t n,
			 int flags, struct sockaddr* addr,
			 uint32_t * addr_len);

int32_t recvfrom_batch(int fd, void *buf, uint32_t size, int max,
        uint32_t *lens, struct sockaddr *addrs, uint32_t *addr_lens);

int32_t sendmsg (int fd, const struct msghdr *message,int flags);

int32_t recvmsg (int fd, struct msghdr *message, int flags);
int getsockopt (int fd, int level, int optname,
		       void * optval,
		       uint32_t * optlen);
int setsockopt (int fd, int level, int optname,
		       const void *optval, uint32_t optlen);
int listen (int fd, int n);
int accept (int fd, struct sockaddr* addr,
		   uint32_t * addr_len);

int shutdown (int fd, int how);

struct hostent *gethostbyname(const char *name);

int getaddrinfo( const char *node, const char *service, 
                const struct addrinfo *hints, struct addrinfo **res);
void freeaddrinfo(struct addrinfo *res);
const char *gai_strerror(int errcode);
int getnameinfo(const struct sockaddr *addr, socklen_t addrlen,
                char *host, socklen_t hostlen,
                char *serv, socklen_t servlen, int flags);

#endif /* sys/socket.h */
