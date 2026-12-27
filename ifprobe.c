/* Read-only network interface probe: only getter ioctls, changes nothing. */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <sys/types.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/sockio.h>

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <net/if_dl.h>
#include <net/if_media.h>
#include <netinet/in.h>


static void
print_link(int fd, const char *name) {
  struct ifmediareq media;
  struct ifreq ifr;

  memset(&ifr, 0, sizeof(ifr));
  strlcpy(ifr.ifr_name, name, sizeof(ifr.ifr_name));
  if(ioctl(fd, SIOCGIFFLAGS, &ifr) == 0) {
    unsigned int flags = (ifr.ifr_flags & 0xffff) |
      ((unsigned int)(ifr.ifr_flagshigh & 0xffff) << 16);
    printf("  flags  0x%x%s%s\n", flags,
           flags & IFF_UP ? " UP" : " DOWN",
           flags & IFF_DRV_RUNNING ? " RUNNING" : "");
  } else {
    printf("  flags  error: %s\n", strerror(errno));
  }

  memset(&ifr, 0, sizeof(ifr));
  strlcpy(ifr.ifr_name, name, sizeof(ifr.ifr_name));
  if(ioctl(fd, SIOCGIFMTU, &ifr) == 0) {
    printf("  mtu    %d\n", ifr.ifr_mtu);
  } else {
    printf("  mtu    error: %s\n", strerror(errno));
  }

  memset(&media, 0, sizeof(media));
  strlcpy(media.ifm_name, name, sizeof(media.ifm_name));
  if(ioctl(fd, SIOCGIFMEDIA, &media) == 0) {
    printf("  media  current=0x%x active=0x%x status=0x%x%s\n",
           media.ifm_current, media.ifm_active, media.ifm_status,
           !(media.ifm_status & IFM_AVALID) ? " (link state not valid)" :
           media.ifm_status & IFM_ACTIVE ? " LINK" : " NO LINK");
  } else {
    printf("  media  error: %s\n", strerror(errno));
  }
}


static void
print_inet(const char *label, const struct sockaddr *sa) {
  char buf[INET_ADDRSTRLEN];
  struct sockaddr_in sin;

  if(!sa) {
    return;
  }
  /* Netmask sockaddrs can be shorter than sockaddr_in. */
  memset(&sin, 0, sizeof(sin));
  memcpy(&sin, sa, sa->sa_len < sizeof(sin) ? sa->sa_len : sizeof(sin));
  if(inet_ntop(AF_INET, &sin.sin_addr, buf, sizeof(buf))) {
    printf("  %-6s %s\n", label, buf);
  }
}


int
main(void) {
  struct ifaddrs *list;
  struct ifaddrs *ifa;
  int fd;

  printf("ifprobe pid=%d uid=%d euid=%d\n", getpid(), getuid(), geteuid());

  if((fd = socket(AF_INET, SOCK_DGRAM, 0)) < 0) {
    printf("socket: %s\n", strerror(errno));
    return 1;
  }
  if(getifaddrs(&list)) {
    printf("getifaddrs: %s\n", strerror(errno));
    close(fd);
    return 1;
  }

  for(ifa = list; ifa; ifa = ifa->ifa_next) {
    if(!ifa->ifa_addr) {
      printf("%s: no address record\n", ifa->ifa_name);
      continue;
    }

    if(ifa->ifa_addr->sa_family == AF_LINK) {
      const struct sockaddr_dl *sdl = (const void *)ifa->ifa_addr;
      const unsigned char *mac = (const unsigned char *)LLADDR(sdl);

      printf("\n%s: index=%d type=0x%x\n", ifa->ifa_name,
             sdl->sdl_index, sdl->sdl_type);
      if(sdl->sdl_alen == 6) {
        printf("  mac    %02x:%02x:%02x:%02x:%02x:%02x\n",
               mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
      }
      print_link(fd, ifa->ifa_name);
    } else if(ifa->ifa_addr->sa_family == AF_INET) {
      printf("%s: ipv4\n", ifa->ifa_name);
      print_inet("addr", ifa->ifa_addr);
      print_inet("mask", ifa->ifa_netmask);
    } else {
      printf("%s: address family %d\n", ifa->ifa_name,
             ifa->ifa_addr->sa_family);
    }
  }

  freeifaddrs(list);
  close(fd);
  printf("\nifprobe done\n");
  return 0;
}
