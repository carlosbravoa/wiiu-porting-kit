/* The Wii U has no getifaddrs: this reports "no interfaces". For code that
 * only needs to compile (LAN discovery is then simply empty). */
#ifndef WK_COMPAT_IFADDRS_H
#define WK_COMPAT_IFADDRS_H
#include <sys/socket.h>
#ifdef __cplusplus
extern "C" {
#endif
struct ifaddrs {
    struct ifaddrs *ifa_next;
    char *ifa_name;
    unsigned int ifa_flags;
    struct sockaddr *ifa_addr;
    struct sockaddr *ifa_netmask;
    struct sockaddr *ifa_broadaddr;
    void *ifa_data;
};
static inline int getifaddrs(struct ifaddrs **out) { if (out) *out = 0; return -1; }
static inline void freeifaddrs(struct ifaddrs *list) { (void)list; }
#ifdef __cplusplus
}
#endif
#endif
