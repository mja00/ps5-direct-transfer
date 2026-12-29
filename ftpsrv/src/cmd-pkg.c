/* SITE commands that hand a pkg URL to the PS5's own installer.

This program is free software; you can redistribute it and/or modify it
under the terms of the GNU General Public License as published by the
Free Software Foundation; either version 3, or (at your option) any
later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; see the file COPYING. If not, see
<http://www.gnu.org/licenses/>.  */

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

#include <ps5/kernel.h>

#include "cmd.h"

#define IPMI_PATH    "/system/common/lib/libSceIpmi.sprx"
#define APPINST_PATH "/system/common/lib/libSceAppInstUtil.sprx"


typedef struct pkg_metadata {
  const char *uri;
  const char *ex_uri;
  const char *playgo_scenario_id;
  const char *content_id;
  const char *content_name;
  const char *icon_url;
  uint32_t slot;
  uint32_t is_playgo;
  uint64_t reserved[7];
} pkg_metadata_t;


typedef struct pkg_info {
  char content_id[48];
  int type;
  int platform;
} pkg_info_t;


typedef struct playgo_info {
  char languages[30][8];
  char scenario_ids[64][3];
  char content_ids[64][48];
  char reserved[6480];
} playgo_info_t;


typedef struct install_status {
  char status[16];
  char src_type[8];
  uint32_t remain_time;
  uint64_t downloaded_size;
  uint64_t initial_chunk_size;
  uint64_t total_size;
  uint32_t promote_progress;
  struct {
    int32_t code;
    int32_t version;
    char description[512];
    char type[9];
  } error;
  int32_t local_copy_percent;
  bool is_copy_only;
  char reserved[256]; /* in case newer firmware writes a longer struct */
} install_status_t;


_Static_assert(sizeof(pkg_metadata_t) == 0x70, "pkg_metadata_t");
_Static_assert(sizeof(pkg_info_t) == 56, "pkg_info_t");
_Static_assert(sizeof(playgo_info_t) == 0x2700, "playgo_info_t");
_Static_assert(offsetof(install_status_t, error) == 60, "install_status_t");


int sceKernelLoadStartModule(const char*, size_t, const void*, uint32_t,
			     void*, int*);

static int (*appinst_init)(void);
static int (*appinst_install)(const pkg_metadata_t*, pkg_info_t*,
			      playgo_info_t*);
static int (*appinst_status)(const char*, install_status_t*);

static pthread_mutex_t appinst_lock = PTHREAD_MUTEX_INITIALIZER;
static bool appinst_ready = false;


/**
 * Load the installer library. Linking against it instead is reported to keep
 * payloads from starting on firmware 12.70 and later. Without libSceIpmi
 * loaded first, loading it freezes the whole process.
 **/
static int
appinst_load(void) {
  int handle;
  int err;

  if(appinst_ready) {
    return 0;
  }

  if((handle=sceKernelLoadStartModule(IPMI_PATH, 0, NULL, 0, NULL,
				      NULL)) < 0) {
    return handle;
  }
  if((handle=sceKernelLoadStartModule(APPINST_PATH, 0, NULL, 0, NULL,
				      NULL)) < 0) {
    return handle;
  }

  appinst_init = (void*)kernel_dynlib_dlsym(getpid(), handle,
					    "sceAppInstUtilInitialize");
  appinst_install = (void*)kernel_dynlib_dlsym(getpid(), handle,
					       "sceAppInstUtilInstallByPackage");
  appinst_status = (void*)kernel_dynlib_dlsym(getpid(), handle,
					      "sceAppInstUtilGetInstallStatus");
  if(!appinst_init || !appinst_install || !appinst_status) {
    return -1;
  }

  if((err=appinst_init())) {
    return err;
  }

  appinst_ready = true;
  return 0;
}


/**
 * Install a pkg from a URL. The rest of the line is the title shown on the
 * console. It downloads in the background; the reply carries the content ID
 * to use with PKGSTAT.
 **/
int
ftp_cmd_PKGINST(ftp_env_t *env, const char* arg) {
  size_t url_len = strcspn(arg, " ");
  playgo_info_t playgo = {0};
  pkg_info_t info = {0};
  char url[0x800];
  pkg_metadata_t meta = {
    .uri = url,
    .ex_uri = "",
    .playgo_scenario_id = "",
    .content_id = "",
    .content_name = arg[url_len] ? arg + url_len + 1 : url,
    .icon_url = "",
  };
  int err;

  if(!url_len || url_len >= sizeof(url)) {
    return ftp_active_printf(env, "501 Usage: PKGINST <URL> [TITLE]\r\n");
  }
  memcpy(url, arg, url_len);
  url[url_len] = 0;

  pthread_mutex_lock(&appinst_lock);
  if(!(err=appinst_load())) {
    err = appinst_install(&meta, &info, &playgo);
  }
  pthread_mutex_unlock(&appinst_lock);

  if(err) {
    return ftp_active_printf(env, "550 Install failed (0x%08X)\r\n", err);
  }

  return ftp_active_printf(env, "200 %.*s\r\n", (int)sizeof(info.content_id),
			   info.content_id);
}


/**
 * Report "<status> <downloaded bytes> <total bytes> <error code>".
 **/
int
ftp_cmd_PKGSTAT(ftp_env_t *env, const char* arg) {
  install_status_t st = {0};
  int err;

  if(!arg[0]) {
    return ftp_active_printf(env, "501 Usage: PKGSTAT <CONTENT ID>\r\n");
  }

  pthread_mutex_lock(&appinst_lock);
  if(!(err=appinst_load())) {
    err = appinst_status(arg, &st);
  }
  pthread_mutex_unlock(&appinst_lock);

  if(err) {
    return ftp_active_printf(env, "550 No status (0x%08X)\r\n", err);
  }

  return ftp_active_printf(env, "200 %.*s %llu %llu 0x%08X\r\n",
			   (int)sizeof(st.status),
			   st.status[0] ? st.status : "none",
			   (unsigned long long)st.downloaded_size,
			   (unsigned long long)st.total_size, st.error.code);
}


/*
  Local Variables:
  c-file-style: "gnu"
  End:
*/
