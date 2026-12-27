/* ethftp: keeps a direct Ethernet link to a PC up and serves FTP on it. */
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/types.h>
#include <sys/syscall.h>
#include <sys/sysctl.h>
#include <sys/user.h>

#include <ps5/kernel.h>

#include "ethlink.h"
#include "srv.h"

#define PROC_NAME "ethftp.elf"
#define FTP_PORT  2122 /* the stock ftpsrv owns 2121 */
/* Same AuthID as upstream ftpsrv, needed to read some device nodes. */
#define FTP_AUTHID 0x4801000000000013L


static pid_t
find_other_instance(void) {
  int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
  pid_t found = -1;
  size_t size;
  char *buf;

  if(sysctl(mib, 4, NULL, &size, NULL, 0) || !(buf = malloc(size))) {
    return -1;
  }
  if(sysctl(mib, 4, buf, &size, NULL, 0) == 0) {
    for(char *ptr = buf; ptr < buf + size;) {
      struct kinfo_proc *ki = (struct kinfo_proc *)ptr;

      if(ki->ki_pid != getpid() && !strcmp(ki->ki_comm, PROC_NAME)) {
        found = ki->ki_pid;
      }
      ptr += ki->ki_structsize;
    }
  }
  free(buf);
  return found;
}


/* Rest mode or the system's network manager may reset eth0 at any time. */
static void *
link_thread(void *arg) {
  int last_err = 0;

  (void)arg;
  while(1) {
    if(!ethlink_ok()) {
      int err = ethlink_up() ? errno : 0;

      if(!err) {
        printf("%s is up with %s\n", ETHLINK_IF, ETHLINK_ADDR);
      } else if(err != last_err) {
        printf("cannot bring up %s: %s\n", ETHLINK_IF, strerror(err));
      }
      last_err = err;
      fflush(stdout);
    }
    sleep(2);
  }
  return NULL;
}


int
main(void) {
  pthread_t trd;
  pid_t pid;

  syscall(SYS_thr_set_name, -1, PROC_NAME);
  signal(SIGPIPE, SIG_IGN);

  while((pid = find_other_instance()) > 0) {
    if(kill(pid, SIGKILL)) {
      perror("kill");
      return EXIT_FAILURE;
    }
    sleep(1);
  }

  if(kernel_set_ucred_authid(getpid(), FTP_AUTHID)) {
    puts("Unable to change AuthID");
    return EXIT_FAILURE;
  }

  if(pthread_create(&trd, NULL, link_thread, NULL)) {
    puts("Unable to start link thread");
    return EXIT_FAILURE;
  }

  for(int notify_user = 1;; notify_user = 0) {
    while(!ethlink_ok()) {
      sleep(1);
    }
    ftp_serve(ETHLINK_ADDR, FTP_PORT, notify_user);
    sleep(3);
  }
}
