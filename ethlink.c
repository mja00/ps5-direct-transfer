#include "ethlink.h"

#include <errno.h>
#include <string.h>
#include <unistd.h>

#include <sys/types.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/sockio.h>

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netinet/in_var.h>


static void
fill_inet(struct sockaddr_in *sin, const char *addr) {
  memset(sin, 0, sizeof(*sin));
  sin->sin_len = sizeof(*sin);
  sin->sin_family = AF_INET;
  inet_pton(AF_INET, addr, &sin->sin_addr);
}


int
ethlink_ok(void) {
  struct sockaddr_in want;
  struct ifaddrs *list;
  int ok = 0;

  if(getifaddrs(&list)) {
    return 0;
  }
  fill_inet(&want, ETHLINK_ADDR);
  for(struct ifaddrs *ifa = list; ifa && !ok; ifa = ifa->ifa_next) {
    const struct sockaddr_in *sin = (const void *)ifa->ifa_addr;

    ok = sin && sin->sin_family == AF_INET &&
      !strcmp(ifa->ifa_name, ETHLINK_IF) &&
      sin->sin_addr.s_addr == want.sin_addr.s_addr &&
      (ifa->ifa_flags & IFF_UP);
  }
  freeifaddrs(list);
  return ok;
}


int
ethlink_up(void) {
  struct in_aliasreq req;
  struct ifreq ifr;
  int err;
  int fd;

  if((fd = socket(AF_INET, SOCK_DGRAM, 0)) < 0) {
    return -1;
  }

  memset(&ifr, 0, sizeof(ifr));
  strlcpy(ifr.ifr_name, ETHLINK_IF, sizeof(ifr.ifr_name));
  if((err = ioctl(fd, SIOCGIFFLAGS, &ifr)) == 0) {
    /* Flags are written back whole; keep the bits Sony has set. */
    ifr.ifr_flags |= IFF_UP;
    err = ioctl(fd, SIOCSIFFLAGS, &ifr);
  }

  if(!err) {
    memset(&req, 0, sizeof(req));
    strlcpy(req.ifra_name, ETHLINK_IF, sizeof(req.ifra_name));
    fill_inet(&req.ifra_addr, ETHLINK_ADDR);
    fill_inet(&req.ifra_broadaddr, ETHLINK_BCAST);
    fill_inet(&req.ifra_mask, ETHLINK_MASK);
    err = ioctl(fd, SIOCAIFADDR, &req);
  }

  int saved = errno;
  close(fd);
  errno = saved;
  return err ? -1 : 0;
}
