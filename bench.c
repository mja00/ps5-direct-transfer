/* Separates the two halves of an upload: writing /data without the network,
 * then receiving over TCP without the disk. */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sys/types.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/param.h>
#include <sys/socket.h>

#include <netinet/in.h>

#define TEST_FILE  "/data/_ethbench.bin"
#define MAX_BYTES  (2ULL << 30)
/* Small blocks are very slow on /data, so cap the number of writes. */
#define MAX_WRITES 4096
#define BUF_SIZE   (4U << 20)
#define SINK_PORT  9555


static double
now(void) {
  struct timespec ts;

  clock_gettime(CLOCK_MONOTONIC, &ts);
  return ts.tv_sec + ts.tv_nsec / 1e9;
}


static int
bench_disk(const uint8_t *buf, size_t block) {
  uint64_t size = MIN(MAX_BYTES, (uint64_t)block * MAX_WRITES);
  uint64_t left = size;
  double start;
  double written;
  double synced;
  int fd;

  if((fd = open(TEST_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0644)) < 0) {
    printf("open: %s\n", strerror(errno));
    return -1;
  }

  start = now();
  while(left) {
    ssize_t n = write(fd, buf, left < block ? left : block);
    if(n <= 0) {
      printf("write: %s\n", strerror(errno));
      close(fd);
      unlink(TEST_FILE);
      return -1;
    }
    left -= n;
  }
  written = now() - start;
  if(fsync(fd)) {
    printf("fsync: %s\n", strerror(errno));
  }
  synced = now() - start;
  close(fd);
  unlink(TEST_FILE);

  printf("disk  block=%4zuK  write %7.1f MB/s  with fsync %7.1f MB/s\n",
         block >> 10, size / written / 1e6, size / synced / 1e6);
  fflush(stdout);
  return 0;
}


static int
bench_sink(int srv, uint8_t *buf, size_t block) {
  struct pollfd pfd = {.fd = srv, .events = POLLIN};
  uint64_t total = 0;
  uint64_t reads = 0;
  double start;
  ssize_t n;
  int fd;

  printf("sink  block=%4zuK  ready\n", block >> 10);
  fflush(stdout);
  if(poll(&pfd, 1, 30000) <= 0) {
    printf("sink: no connection\n");
    return -1;
  }
  if((fd = accept(srv, NULL, NULL)) < 0) {
    printf("accept: %s\n", strerror(errno));
    return -1;
  }

  start = now();
  while((n = read(fd, buf, block)) > 0) {
    total += n;
    reads++;
  }
  if(n < 0) {
    printf("read: %s\n", strerror(errno));
  }
  printf("sink  block=%4zuK  recv  %7.1f MB/s  avg read %lluK  (%llu bytes)\n",
         block >> 10, total / (now() - start) / 1e6,
         (unsigned long long)(reads ? total / reads >> 10 : 0),
         (unsigned long long)total);
  fflush(stdout);
  close(fd);
  return n < 0 ? -1 : 0;
}


static int
sink_listen(void) {
  struct sockaddr_in sin;
  int on = 1;
  int rcvbuf = 0x100000; /* same as ftpsrv */
  int srv;

  if((srv = socket(AF_INET, SOCK_STREAM, 0)) < 0) {
    return -1;
  }
  setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
  setsockopt(srv, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));
  memset(&sin, 0, sizeof(sin));
  sin.sin_len = sizeof(sin);
  sin.sin_family = AF_INET;
  sin.sin_port = htons(SINK_PORT);
  sin.sin_addr.s_addr = htonl(INADDR_ANY);
  if(bind(srv, (struct sockaddr *)&sin, sizeof(sin)) || listen(srv, 4)) {
    close(srv);
    return -1;
  }
  return srv;
}


int
main(void) {
  static const size_t blocks[] = {
    16U << 10, 64U << 10, 128U << 10, 256U << 10, 1U << 20, 4U << 20,
  };
  struct statfs fs;
  uint32_t seed = 0x9e3779b9;
  uint8_t *buf;
  int srv;

  signal(SIGPIPE, SIG_IGN);

  if(statfs("/data", &fs)) {
    printf("statfs: %s\n", strerror(errno));
    return 1;
  }
  uint64_t avail = (uint64_t)fs.f_bavail * fs.f_bsize;
  printf("/data %s, %.1f GB free\n", fs.f_fstypename, avail / 1e9);
  if(avail < MAX_BYTES * 2) {
    printf("not enough free space\n");
    return 1;
  }

  buf = mmap(NULL, BUF_SIZE, PROT_READ | PROT_WRITE,
             MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if(buf == MAP_FAILED) {
    printf("mmap: %s\n", strerror(errno));
    return 1;
  }
  /* Incompressible data, in case the storage path compresses. */
  for(size_t i = 0; i < BUF_SIZE; i += sizeof(seed)) {
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    memcpy(buf + i, &seed, sizeof(seed));
  }

  for(size_t i = 0; i < nitems(blocks); i++) {
    if(bench_disk(buf, blocks[i])) {
      break;
    }
  }

  if((srv = sink_listen()) < 0) {
    printf("listen: %s\n", strerror(errno));
    munmap(buf, BUF_SIZE);
    return 1;
  }
  bench_sink(srv, buf, 16U << 10);
  bench_sink(srv, buf, 1U << 20);

  close(srv);
  munmap(buf, BUF_SIZE);
  printf("done\n");
  return 0;
}
