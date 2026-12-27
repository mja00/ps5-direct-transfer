/* Copyright (C) 2026 ethftp contributors

This program is free software; you can redistribute it and/or modify it
under the terms of the GNU General Public License as published by the
Free Software Foundation; either version 3, or (at your option) any
later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; see the file COPYING. If not, see
<http://www.gnu.org/licenses/>.  */

#include <errno.h>
#include <pthread.h>
#include <stddef.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/types.h>

#include "io.h"


/**
 * PS5 writes to /data cost milliseconds each regardless of size, so block size
 * decides throughput: 128K gives 44 MB/s, 1M 145 MB/s and 4M 221 MB/s.
 **/
#define RECV_BLOCK 0x400000


typedef struct writer {
  pthread_t       thread;
  pthread_mutex_t lock;
  pthread_cond_t  cond;
  const void     *buf;  // block being written, NULL when idle
  size_t          len;
  size_t          total;
  int             fd;
  int             err;
  int             quit;
} writer_t;


static void*
writer_thread(void *arg) {
  writer_t *w = arg;
  int err;

  pthread_mutex_lock(&w->lock);
  while(1) {
    while(!w->buf && !w->quit) {
      pthread_cond_wait(&w->cond, &w->lock);
    }
    if(!w->buf) {
      break;
    }

    pthread_mutex_unlock(&w->lock);
    err = io_nwrite(w->fd, w->buf, w->len) ? errno : 0;
    pthread_mutex_lock(&w->lock);

    if(err) {
      w->err = err;
    } else {
      w->total += w->len;
    }
    w->buf = NULL;
    pthread_cond_broadcast(&w->cond);
  }
  pthread_mutex_unlock(&w->lock);

  return NULL;
}


/**
 * Hand a block to the writer once it is done with the previous one.
 **/
static int
writer_submit(writer_t *w, const void *buf, size_t len) {
  int err;

  pthread_mutex_lock(&w->lock);
  while(w->buf) {
    pthread_cond_wait(&w->cond, &w->lock);
  }
  if(!(err=w->err) && len) {
    w->buf = buf;
    w->len = len;
    pthread_cond_broadcast(&w->cond);
  }
  pthread_mutex_unlock(&w->lock);

  return err;
}


static void
writer_finish(writer_t *w) {
  pthread_mutex_lock(&w->lock);
  w->quit = 1;
  pthread_cond_broadcast(&w->cond);
  pthread_mutex_unlock(&w->lock);
  pthread_join(w->thread, NULL);
}


/**
 * Receive until the block is full. Returns 1 if there may be more data, 0 on
 * end of stream, and -1 on error. Sets len to the bytes received in all cases.
 **/
static int
recv_block(int sock, char *buf, size_t *len) {
  ssize_t r;

  *len = 0;
  while(*len < RECV_BLOCK) {
    // no MSG_WAITALL: on PS5 it sometimes misses the end of the stream and
    // sleeps until the socket timeout
    r = recv(sock, buf + *len, RECV_BLOCK - *len, 0);
    if(r < 0 && errno == EINTR) {
      continue;
    }
    if(r <= 0) {
      return r;
    }
    *len += r;
  }

  return 1;
}


int
io_recv_file(int sock, int fd, off_t *off) {
  writer_t w = {.fd = fd};
  char *bufs;
  int recv_err = 0;
  int cur = 0;
  size_t len;
  int more;
  int err;

  // the second half is only touched by files larger than one block
  bufs = mmap(NULL, 2 * RECV_BLOCK, PROT_READ | PROT_WRITE,
	      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if(bufs == MAP_FAILED) {
    return -1;
  }

  more = recv_block(sock, bufs, &len);
  if(more < 0) {
    recv_err = errno;
  }

  if(more <= 0) {
    // fits in one block, not worth a thread
    if((err=io_nwrite(fd, bufs, len) ? errno : 0) == 0) {
      *off += len;
    }
  } else {
    pthread_mutex_init(&w.lock, NULL);
    pthread_cond_init(&w.cond, NULL);

    if((err=pthread_create(&w.thread, NULL, writer_thread, &w)) == 0) {
      while(!(err=writer_submit(&w, bufs + cur * RECV_BLOCK, len)) &&
	    more > 0) {
	cur = !cur;
	more = recv_block(sock, bufs + cur * RECV_BLOCK, &len);
	if(more < 0) {
	  recv_err = errno;
	}
      }
      writer_finish(&w);
      err = w.err;
      *off += w.total;
    }

    pthread_cond_destroy(&w.cond);
    pthread_mutex_destroy(&w.lock);
  }

  munmap(bufs, 2 * RECV_BLOCK);

  if(err || recv_err) {
    errno = err ? err : recv_err;
    return -1;
  }

  return 0;
}
