/*
  Copyright (c) 2007-2026 Antony T Curtis

  This program is free software; you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation; version 2 of the License.

  This program is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this program; if not, write to the Free Software
  Foundation, Inc., 31 Milk Street, # 960789, Boston, MA 02196 USA
*/

/*
  The copies of JavaScript libraries, under <psm_cache_dir>/quickjs:

    libs/<db>.<name>      a symbolic link to ../cache/<copy>
    cache/<copy>/         <db>.<name>.<YYYYMMDD-HHMMSS>.<nanoseconds>
      main                the name of the library's module
      version             the version of the definition it is of
      files/...           its files
      lock.<pid>          a process which uses the copy
      zombie.<pid>        the copy is to go, once it has no locks

  The names are encoded, so that neither has a '.' or a '/'. A load
  writes a new copy and switches the link to it by a rename, so that a
  reader, in this process or another, has the old copy or the new one.
  Another cache directory can have a copy which a load here didn't reach:
  its version tells that it is of an older definition.
  The copy the link left becomes a zombie, and goes when no process holds
  a lock on it; a lock of a process which is gone does not count. A
  reader takes its lock before it looks for a zombie, and the one making
  a zombie writes it before it looks for locks, so that one of them sees
  the other.
*/

#include "quickjs_udf.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* The longest name of a copy: a key, a '.' and a time */
#define COPY_LENGTH (JS_KEY_LENGTH + 32)


/*
  The copies this process uses, and how many times: it has a lock file on
  each. Sessions share them, under the mutex.
*/
struct js_use
{
  struct js_use *next;
  int count;
  char copy[COPY_LENGTH];
};

static struct js_use *uses;
static pthread_mutex_t uses_mutex= PTHREAD_MUTEX_INITIALIZER;

/* The copies a session holds until its outermost call returns */
struct js_holds
{
  int count, allocated;
  struct js_hold
  {
    char key[JS_KEY_LENGTH];
    char copy[COPY_LENGTH];
  } *hold;
};


/* <psm_cache_dir>/quickjs/<sub>[/<name>[/<file>]]; non-zero if too long */
static int path_of(char *to, size_t size, const char *sub, const char *name,
                   const char *file)
{
  return snprintf(to, size, "%s/quickjs/%s%s%s%s%s", psm_cache_dir(), sub,
                  name ? "/" : "", name ? name : "", file ? "/" : "",
                  file ? file : "") >= (int) size;
}


char *js_read_file(const char *path, size_t *length)
{
  FILE *file= fopen(path, "rb");
  char *text= NULL;
  long size;

  if (!file)
    return NULL;
  if (!fseek(file, 0, SEEK_END) && (size= ftell(file)) >= 0 &&
      !fseek(file, 0, SEEK_SET) && (text= (char *) malloc((size_t) size + 1)))
  {
    if (fread(text, 1, (size_t) size, file) == (size_t) size)
    {
      text[size]= 0;
      *length= (size_t) size;
    }
    else
    {
      free(text);
      text= NULL;
    }
  }
  fclose(file);
  return text;
}


/* mkdir -p of the directory part of path; non-zero with errno set */
static int make_parents(char *path)
{
  char *slash;

  for (slash= strchr(path + 1, '/'); slash; slash= strchr(slash + 1, '/'))
  {
    int failed;
    *slash= 0;
    failed= mkdir(path, 0700) && errno != EEXIST;
    *slash= '/';
    if (failed)
      return 1;
  }
  return 0;
}


static int write_file(char *path, const char *text, size_t length)
{
  FILE *file;
  int failed;

  if (make_parents(path) || !(file= fopen(path, "wb")))
    return 1;
  failed= fwrite(text, 1, length, file) != length;
  return fclose(file) || failed;
}


/* What nftw() removes, files and directories alike */
static int remove_one(const char *path,
                      const struct stat *st __attribute__((unused)),
                      int flag __attribute__((unused)),
                      struct FTW *ftw __attribute__((unused)))
{
  remove(path);
  return 0;
}


static void remove_tree(const char *path)
{
  nftw(path, remove_one, 16, FTW_DEPTH | FTW_PHYS);
}


/* The copy the library's link names: 0, 1 when there is no link, -1 */
static int resolve(const char *key, char *copy)
{
  char path[JS_PATH_LENGTH], target[JS_PATH_LENGTH];
  ssize_t length;
  const char *slash;

  if (path_of(path, sizeof(path), "libs", key, NULL))
    return -1;
  if ((length= readlink(path, target, sizeof(target) - 1)) < 0)
    return errno == ENOENT ? 1 : -1;
  target[length]= 0;
  slash= strrchr(target, '/');
  slash= slash ? slash + 1 : target;
  if (strlen(slash) >= COPY_LENGTH)
    return -1;
  strcpy(copy, slash);
  return 0;
}


static int is_alive(long pid)
{
  return pid == (long) getpid() || !kill((pid_t) pid, 0) || errno == EPERM;
}


/* Whether this process uses copy; the caller has the mutex */
static struct js_use *use_of(const char *copy)
{
  struct js_use *use;
  for (use= uses; use; use= use->next)
    if (!strcmp(use->copy, copy))
      return use;
  return NULL;
}


/*
  The locks on a copy of processes which are alive; those of processes
  which are gone are removed, and so is one of this process which no
  longer uses it.
*/
static int live_locks(const char *copy)
{
  char path[JS_PATH_LENGTH];
  DIR *dir;
  struct dirent *entry;
  int live= 0;

  if (path_of(path, sizeof(path), "cache", copy, NULL) ||
      !(dir= opendir(path)))
    return 0;
  while ((entry= readdir(dir)))
  {
    char *end;
    long pid;
    if (strncmp(entry->d_name, "lock.", 5))
      continue;
    pid= strtol(entry->d_name + 5, &end, 10);
    if (*end || end == entry->d_name + 5)
      continue;
    if (pid == (long) getpid())
    {
      int used;
      pthread_mutex_lock(&uses_mutex);
      used= use_of(copy) != NULL;
      pthread_mutex_unlock(&uses_mutex);
      if (used)
      {
        live++;
        continue;
      }
    }
    else if (is_alive(pid))
    {
      live++;
      continue;
    }
    if (!path_of(path, sizeof(path), "cache", copy, entry->d_name))
      unlink(path);
  }
  closedir(dir);
  return live;
}


static int has_zombie(const char *copy)
{
  char path[JS_PATH_LENGTH];
  DIR *dir;
  struct dirent *entry;
  int found= 0;

  if (path_of(path, sizeof(path), "cache", copy, NULL) ||
      !(dir= opendir(path)))
    return 0;
  while (!found && (entry= readdir(dir)))
    found= !strncmp(entry->d_name, "zombie.", 7);
  closedir(dir);
  return found;
}


/*
  Removes a zombie copy without live locks: renamed first, so that no
  reader finds it half removed
*/
static void try_delete(const char *copy)
{
  char path[JS_PATH_LENGTH], dead[JS_PATH_LENGTH + 32];

  if (live_locks(copy) ||
      path_of(path, sizeof(path), "cache", copy, NULL))
    return;
  snprintf(dead, sizeof(dead), "%s/quickjs/cache/.dead-%s-%ld",
           psm_cache_dir(), copy, (long) getpid());
  if (!rename(path, dead))
    remove_tree(dead);
}


static void make_zombie(const char *copy)
{
  char name[32], path[JS_PATH_LENGTH];
  FILE *file;

  snprintf(name, sizeof(name), "zombie.%ld", (long) getpid());
  if (path_of(path, sizeof(path), "cache", copy, name))
    return;
  if ((file= fopen(path, "w")))
    fclose(file);
  try_delete(copy);
}


/* A use of a copy by this process, with its lock file for the first */
static int use_copy(const char *copy)
{
  struct js_use *use;
  int error= 0;

  pthread_mutex_lock(&uses_mutex);
  if ((use= use_of(copy)))
    use->count++;
  else if (!(use= (struct js_use *) calloc(1, sizeof(*use))))
    error= ENOMEM;
  else
  {
    char name[32], path[JS_PATH_LENGTH];
    int fd;
    snprintf(name, sizeof(name), "lock.%ld", (long) getpid());
    if (path_of(path, sizeof(path), "cache", copy, name))
      error= ENAMETOOLONG;
    else if ((fd= open(path, O_CREAT | O_WRONLY, 0600)) < 0)
      error= errno;
    else
      close(fd);
    if (error)
      free(use);
    else
    {
      strcpy(use->copy, copy);
      use->count= 1;
      use->next= uses;
      uses= use;
    }
  }
  pthread_mutex_unlock(&uses_mutex);
  errno= error;
  return error != 0;
}


/* Whether a copy is of that version; one made before versions has none */
static int has_version(const char *copy, const char *version)
{
  char path[JS_PATH_LENGTH], *text;
  size_t length;
  int same;

  if (path_of(path, sizeof(path), "cache", copy, "version") ||
      !(text= js_read_file(path, &length)))
    return 0;
  same= !strcmp(text, version);
  free(text);
  return same;
}


/* The end of a use; the last removes the lock, and a zombie may go then */
static void unuse_copy(const char *copy)
{
  struct js_use **at, *use= NULL;
  char name[32], path[JS_PATH_LENGTH];

  /* Under the mutex: another use would otherwise find a lock to go */
  pthread_mutex_lock(&uses_mutex);
  for (at= &uses; *at; at= &(*at)->next)
    if (!strcmp((*at)->copy, copy))
    {
      if (!--(*at)->count)
      {
        use= *at;
        *at= use->next;
        snprintf(name, sizeof(name), "lock.%ld", (long) getpid());
        if (!path_of(path, sizeof(path), "cache", copy, name))
          unlink(path);
      }
      break;
    }
  pthread_mutex_unlock(&uses_mutex);
  if (!use)
    return;
  free(use);
  if (has_zombie(copy))
    try_delete(copy);
}


int js_store_hold(struct js_session *session, const char *key,
                  const char *version, char *dir, size_t size)
{
  struct js_holds *holds= session->holds;
  char copy[COPY_LENGTH];
  int i, tries;

  /* The last one first: an outer call can hold an older version */
  for (i= holds ? holds->count - 1 : -1; i >= 0; i--)
    if (!strcmp(holds->hold[i].key, key) &&
        (!version || has_version(holds->hold[i].copy, version)))
      return path_of(dir, size, "cache", holds->hold[i].copy, NULL) ? -1 : 0;

  if (!holds)
  {
    if (!(holds= (struct js_holds *) calloc(1, sizeof(*holds))))
      return -1;
    session->holds= holds;
  }
  if (holds->count == holds->allocated)
  {
    int allocated= holds->allocated ? 2 * holds->allocated : 4;
    struct js_hold *hold= (struct js_hold *)
      realloc(holds->hold, allocated * sizeof(*hold));
    if (!hold)
      return -1;
    holds->hold= hold;
    holds->allocated= allocated;
  }

  /* A copy which became a zombie meanwhile: the link names a newer one */
  for (tries= 0; tries < 8; tries++)
  {
    int found= resolve(key, copy);
    if (found)
      return found;
    if (use_copy(copy))
    {
      if (errno == ENOENT)
        continue;
      return -1;
    }
    if (has_zombie(copy))
    {
      unuse_copy(copy);
      continue;
    }
    if (version && !has_version(copy, version))
    {
      unuse_copy(copy);
      return 1;
    }
    strcpy(holds->hold[holds->count].key, key);
    strcpy(holds->hold[holds->count].copy, copy);
    holds->count++;
    return path_of(dir, size, "cache", copy, NULL) ? -1 : 0;
  }
  errno= EAGAIN;
  return -1;
}


int js_store_holds(struct js_session *session, const char *key)
{
  struct js_holds *holds= session->holds;
  int i;

  for (i= 0; holds && i < holds->count; i++)
    if (!strcmp(holds->hold[i].key, key))
      return 1;
  return 0;
}


void js_store_release(struct js_session *session)
{
  struct js_holds *holds= session->holds;
  int i;

  if (!holds)
    return;
  for (i= 0; i < holds->count; i++)
    unuse_copy(holds->hold[i].copy);
  free(holds->hold);
  free(holds);
  session->holds= NULL;
}


/* The files nftw() counts, for same_files() */
static __thread int file_count;

static int count_files(const char *path __attribute__((unused)),
                       const struct stat *st __attribute__((unused)),
                       int flag, struct FTW *ftw __attribute__((unused)))
{
  if (flag == FTW_F)
    file_count++;
  return 0;
}

/* Whether a copy has just these files, so that a load changes nothing */
static int same_files(const char *copy, const struct js_file *files,
                      int count, const char *main)
{
  char path[JS_PATH_LENGTH], file[JS_PATH_LENGTH];
  char *text;
  size_t length;
  int i, same;

  if (path_of(path, sizeof(path), "cache", copy, "main") ||
      !(text= js_read_file(path, &length)))
    return 0;
  same= length == strlen(main) && !memcmp(text, main, length);
  free(text);
  for (i= 0; same && i < count; i++)
  {
    if (snprintf(file, sizeof(file), "files/%s", files[i].name) >=
        (int) sizeof(file) ||
        path_of(path, sizeof(path), "cache", copy, file) ||
        !(text= js_read_file(path, &length)))
      return 0;
    same= length == files[i].length && !memcmp(text, files[i].code, length);
    free(text);
  }
  if (!same || path_of(path, sizeof(path), "cache", copy, "files"))
    return 0;
  file_count= 0;
  nftw(path, count_files, 16, FTW_PHYS);
  return file_count == count;
}


int js_store_install(const char *key, const char *version,
                     const struct js_file *files, int count, const char *main)
{
  char current[COPY_LENGTH], copy[COPY_LENGTH], tmp[JS_PATH_LENGTH],
       path[JS_PATH_LENGTH], file[JS_PATH_LENGTH], link[JS_PATH_LENGTH];
  char tmp_name[COPY_LENGTH + 32], link_name[JS_KEY_LENGTH + 32];
  struct timespec ts;
  struct tm tm;
  struct js_use *use;
  int found, i, fd;

  if ((found= resolve(key, current)) < 0 && errno != EINVAL)
    return 1;
  if (!found && has_version(current, version) &&
      same_files(current, files, count, main))
    return 0;

  /* The new copy, with this process's lock, under a name of its own */
  clock_gettime(CLOCK_REALTIME, &ts);
  gmtime_r(&ts.tv_sec, &tm);
  snprintf(copy, sizeof(copy), "%s.%04d%02d%02d-%02d%02d%02d.%09ld", key,
           tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour,
           tm.tm_min, tm.tm_sec, (long) ts.tv_nsec);
  snprintf(tmp_name, sizeof(tmp_name), ".tmp-%s-%ld", copy, (long) getpid());
  if (path_of(tmp, sizeof(tmp), "cache", tmp_name, NULL))
  {
    errno= ENAMETOOLONG;
    return 1;
  }
  remove_tree(tmp);
  for (i= 0; i < count; i++)
    if (snprintf(file, sizeof(file), "files/%s", files[i].name) >=
        (int) sizeof(file) ||
        path_of(path, sizeof(path), "cache", tmp_name, file) ||
        write_file(path, files[i].code, files[i].length))
      goto err;
  if (path_of(path, sizeof(path), "cache", tmp_name, "main") ||
      write_file(path, main, strlen(main)) ||
      path_of(path, sizeof(path), "cache", tmp_name, "version") ||
      write_file(path, version, strlen(version)))
    goto err;
  snprintf(file, sizeof(file), "lock.%ld", (long) getpid());
  if (path_of(path, sizeof(path), "cache", tmp_name, file) ||
      (fd= open(path, O_CREAT | O_WRONLY, 0600)) < 0)
    goto err;
  close(fd);
  if (!(use= (struct js_use *) calloc(1, sizeof(*use))))
    goto err;
  for (;;)
  {
    if (path_of(path, sizeof(path), "cache", copy, NULL))
    {
      free(use);
      goto err;
    }
    if (!rename(tmp, path))
      break;
    if (errno != EEXIST && errno != ENOTEMPTY)
    {
      free(use);
      goto err;
    }
    /* Another load had the same nanosecond */
    ts.tv_nsec++;
    snprintf(copy, sizeof(copy), "%s.%04d%02d%02d-%02d%02d%02d.%09ld", key,
             tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour,
             tm.tm_min, tm.tm_sec, (long) ts.tv_nsec);
  }
  strcpy(use->copy, copy);
  use->count= 1;
  pthread_mutex_lock(&uses_mutex);
  use->next= uses;
  uses= use;
  pthread_mutex_unlock(&uses_mutex);

  /* The link, made under a name of this process's and renamed over */
  snprintf(link_name, sizeof(link_name), ".tmp-%s-%ld", key, (long) getpid());
  snprintf(file, sizeof(file), "../cache/%s", copy);
  if (path_of(link, sizeof(link), "libs", link_name, NULL) ||
      path_of(path, sizeof(path), "libs", key, NULL) ||
      make_parents(link))
    goto err_copy;
  unlink(link);
  if (symlink(file, link) || rename(link, path))
  {
    unlink(link);
    goto err_copy;
  }
  if (!found && strcmp(current, copy))
    make_zombie(current);
  unuse_copy(copy);
  return 0;

err_copy:
  i= errno;
  make_zombie(copy);
  unuse_copy(copy);
  errno= i;
  return 1;
err:
  i= errno;
  remove_tree(tmp);
  errno= i;
  return 1;
}


void js_store_drop(const char *key)
{
  char copy[COPY_LENGTH], path[JS_PATH_LENGTH];

  if (resolve(key, copy) || path_of(path, sizeof(path), "libs", key, NULL))
    return;
  unlink(path);
  make_zombie(copy);
}


/*
  Every copy which its library's link does not name, and which no live
  process holds, becomes a zombie and goes; so do the remains of loads and
  removals that a process which is gone left. The link is read after the
  locks are looked at: a load holds its lock on its copy until its link
  names it.
*/
void js_store_scan(void)
{
  char path[JS_PATH_LENGTH], current[COPY_LENGTH], key[JS_KEY_LENGTH];
  DIR *dir;
  struct dirent *entry;

  if (path_of(path, sizeof(path), "cache", NULL, NULL) ||
      !(dir= opendir(path)))
    return;
  while ((entry= readdir(dir)))
  {
    const char *name= entry->d_name, *dot;
    if (name[0] == '.')
    {
      const char *dash= strrchr(name, '-');
      long pid= dash ? strtol(dash + 1, NULL, 10) : 0;
      if ((!strncmp(name, ".dead-", 6) || !strncmp(name, ".tmp-", 5)) &&
          pid > 0 && !is_alive(pid) &&
          !path_of(path, sizeof(path), "cache", name, NULL))
        remove_tree(path);
      continue;
    }
    if (strlen(name) >= COPY_LENGTH || live_locks(name) ||
        !(dot= strchr(name, '.')) || !(dot= strchr(dot + 1, '.')) ||
        (size_t) (dot - name) >= sizeof(key))
      continue;
    memcpy(key, name, (size_t) (dot - name));
    key[dot - name]= 0;
    if (!resolve(key, current) && !strcmp(current, name))
      continue;
    make_zombie(name);
  }
  closedir(dir);
}


void js_store_init(void)
{
  if (!psm_in_fence())
    js_store_scan();
}


void js_store_deinit(void)
{
  for (;;)
  {
    char copy[COPY_LENGTH];
    pthread_mutex_lock(&uses_mutex);
    if (!uses)
    {
      pthread_mutex_unlock(&uses_mutex);
      break;
    }
    strcpy(copy, uses->copy);
    uses->count= 1;
    pthread_mutex_unlock(&uses_mutex);
    unuse_copy(copy);
  }
}
