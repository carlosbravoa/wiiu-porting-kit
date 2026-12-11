/* IPv6 names for network code that assumes they exist (ENet's IPv6 build).
 * The Wii U's stack is IPv4 only: these let such code compile; an AF_INET6
 * socket then fails at run time, so that code's networking does not work.
 * Force-include into the sources that need it. */
#ifndef WK_NET_COMPAT_H
#define WK_NET_COMPAT_H
#ifdef __WIIU__
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <stdint.h>

#ifndef AF_INET6
#define AF_INET6 23
#define PF_INET6 AF_INET6
#endif
#ifndef IPPROTO_IPV6
#define IPPROTO_IPV6 41
#endif
#ifndef IPV6_V6ONLY
#define IPV6_V6ONLY 27
#endif
#ifndef INET6_ADDRSTRLEN
#define INET6_ADDRSTRLEN 46
#endif

#ifndef WK_HAVE_IN6_ADDR
#define WK_HAVE_IN6_ADDR
struct in6_addr {
    union {
        uint8_t s6_addr[16];
        uint16_t s6_addr16[8];
        uint32_t s6_addr32[4];
    };
};
struct sockaddr_in6 {
    uint16_t sin6_family;
    uint16_t sin6_port;
    uint32_t sin6_flowinfo;
    struct in6_addr sin6_addr;
    uint32_t sin6_scope_id;
};
static const struct in6_addr in6addr_any = {{{0}}};
static const struct in6_addr in6addr_loopback = {{{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1}}};
#define IN6_IS_ADDR_V4MAPPED(a) \
    ((a)->s6_addr32[0] == 0 && (a)->s6_addr32[1] == 0 && (a)->s6_addr32[2] == 0x0000ffff)
#endif

#ifndef MSG_TRUNC
#define MSG_TRUNC 0
#endif
#ifndef SO_RCVTIMEO
#define SO_RCVTIMEO 0x1006
#endif
#ifndef SO_SNDTIMEO
#define SO_SNDTIMEO 0x1005
#endif
#ifndef SOMAXCONN
#define SOMAXCONN 5
#endif

/* No scatter/gather socket calls on the console: these always fail. */
#ifndef WK_HAVE_MSGHDR
#define WK_HAVE_MSGHDR
#include <errno.h>
#include <sys/types.h>
struct wk_iovec { void *iov_base; size_t iov_len; };
#ifndef _SYS_UIO_H_
#define iovec wk_iovec
#endif
struct msghdr {
    void *msg_name;
    socklen_t msg_namelen;
    struct iovec *msg_iov;
    int msg_iovlen;
    void *msg_control;
    socklen_t msg_controllen;
    int msg_flags;
};
static inline ssize_t sendmsg(int fd, const struct msghdr *msg, int flags) {
    (void)fd; (void)msg; (void)flags; errno = ENOSYS; return -1;
}
static inline ssize_t recvmsg(int fd, struct msghdr *msg, int flags) {
    (void)fd; (void)msg; (void)flags; errno = ENOSYS; return -1;
}
#endif
#endif
#endif
