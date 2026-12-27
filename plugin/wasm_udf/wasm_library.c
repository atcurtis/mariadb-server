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
  Libraries of Wasm: a component in the text format after AS, or a file of
  one, in the binary format, by EXTERNAL NAME. What Wasmtime compiles of it
  is <psm_cache_dir>/wasm/<db>.<name>.<version>, the names encoded so that
  neither has a '.' or a '/', and the version that of the library's
  definition: a file of an older one is never taken for it.

  A load writes a file of its own and renames it over the old one, and
  removes those of the library's other versions. Wasmtime maps the file when
  it opens it, and what is mapped stays when the name goes, or goes to another
  file, so nothing needs to know who still uses the old one.

  A session which finds no usable file makes it again, from the library as it
  read it. Meanwhile another may load the library, whose file must stay: so
  each rename is done with the directory locked, that session's only if the
  name is still as it found it, and only files older than the load go.

  The files are machine code, which Wasmtime trusts: only the server's user
  can write them, and wasm code sees no files.
*/

#include "wasm_udf.h"
#include <mysql/service_psm_library.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <time.h>
#include <unistd.h>

/* A database or library name as encode() makes it */
#define ENCODED_LENGTH (NAME_CHAR_LEN * 2 * 5 + 1)


/*
  A database or library name as part of a file name, as the other languages
  make it: letters, digits and _ as they are, any other UTF-16 unit as @ and
  four hex digits. Returns the length, or -1 if it does not fit in size.
*/
static int encode(const char *name, size_t length, char *to, size_t size)
{
  const unsigned char *s= (const unsigned char *) name, *end= s + length;
  size_t pos= 0;

  while (s < end)
  {
    unsigned long c= *s++;
    int more= c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
    if (more)
      c&= 0x3f >> more;
    for (; more && s < end; more--)
      c= (c << 6) | (*s++ & 0x3f);
    if (pos + 11 >= size)
      return -1;
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
        (c >= '0' && c <= '9') || c == '_')
      to[pos++]= (char) c;
    else if (c > 0xffff)
      pos+= (size_t) sprintf(to + pos, "@%04lx@%04lx",
                             0xd800 + ((c - 0x10000) >> 10),
                             0xdc00 + ((c - 0x10000) & 0x3ff));
    else
      pos+= (size_t) sprintf(to + pos, "@%04lx", c);
  }
  to[pos]= 0;
  return (int) pos;
}


int wasm_library_path(const struct st_mysql_psm_using *library, char *path)
{
  char db[ENCODED_LENGTH], name[ENCODED_LENGTH];
  if (encode(library->db, library->db_length, db, sizeof(db)) < 0 ||
      encode(library->name, library->name_length, name, sizeof(name)) < 0 ||
      snprintf(path, WASM_PATH_LENGTH, "%s/wasm/%s.%s.%.*s", psm_cache_dir(),
               db, name, (int) library->version_length, library->version) >=
      WASM_PATH_LENGTH)
    return wasm_report("the name of the library is too long");
  return 0;
}


my_bool wasm_same_library(const char *a, const char *b)
{
  size_t length= (size_t) (strrchr(a, '.') - a);
  return length == (size_t) (strrchr(b, '.') - b) && !memcmp(a, b, length);
}


my_bool wasm_same_file(const struct stat *a, const struct stat *b)
{
  return a->st_dev == b->st_dev && a->st_ino == b->st_ino &&
         a->st_size == b->st_size && a->st_mtim.tv_sec == b->st_mtim.tv_sec &&
         a->st_mtim.tv_nsec == b->st_mtim.tv_nsec;
}


/* The name of import nth of a component; 0 if there is none */
static int import_name(const wasmtime_component_type_t *type, size_t nth,
                       const char **name, size_t *length)
{
#ifdef WASMTIME_EXTERN_ITEMS
  wasmtime_component_extern_t *item;
  if (!wasmtime_component_type_import_nth(type, wasm_engine, nth, name,
                                          length, &item))
    return 0;
  wasmtime_component_extern_delete(item);
#else
  wasmtime_component_item_t item;
  if (!wasmtime_component_type_import_nth(type, wasm_engine, nth, name,
                                          length, &item))
    return 0;
  wasmtime_component_item_delete(&item);
#endif
  return 1;
}


/* Non-zero with an error if the component imports more than WASI */
static int check_imports(const wasmtime_component_t *component)
{
  wasmtime_component_type_t *type= wasmtime_component_type(component);
  const char *name;
  size_t length, i;
  int failed= 0;

  for (i= 0; !failed && import_name(type, i, &name, &length); i++)
    if (length < 5 || memcmp(name, "wasi:", 5))
      failed= wasm_report("the component imports %.*s, and only WASI can be "
                          "imported", (int) length, name);
  wasmtime_component_type_delete(type);
  return failed;
}


wasmtime_component_t *wasm_compile_binary(const uint8_t *bytes, size_t length)
{
  wasmtime_component_t *component;
  if (wasm_failed(wasmtime_component_new(wasm_engine, bytes, length,
                                         &component), "compile"))
    return NULL;
  if (check_imports(component))
  {
    wasmtime_component_delete(component);
    return NULL;
  }
  return component;
}


wasmtime_component_t *wasm_compile_text(const char *text, size_t length)
{
  wasm_byte_vec_t binary;
  wasmtime_component_t *component;
  if (wasm_failed(wasmtime_wat2wasm(text, length, &binary), "text"))
    return NULL;
  component= wasm_compile_binary((const uint8_t *) binary.data, binary.size);
  wasm_byte_vec_delete(&binary);
  return component;
}


/* A whole file; NULL with errno set */
static char *read_file(const char *path, size_t *length)
{
  FILE *file= fopen(path, "rb");
  char *bytes= NULL;
  struct stat st;

  if (!file)
    return NULL;
  if (!fstat(fileno(file), &st) &&
      (bytes= (char *) malloc((size_t) st.st_size + 1)))
  {
    *length= fread(bytes, 1, (size_t) st.st_size, file);
    if (ferror(file))
    {
      free(bytes);
      bytes= NULL;
    }
  }
  fclose(file);
  return bytes;
}


static wasmtime_component_t *
compile_library(const struct st_mysql_psm_library *library)
{
  wasmtime_component_t *component;
  char path[WASM_PATH_LENGTH], *bytes;
  size_t length;

  if (!library->external)
    return wasm_compile_text(library->body, library->body_length);
  if (library->body_length >= sizeof(path))
  {
    wasm_report("the name of the file is too long");
    return NULL;
  }
  memcpy(path, library->body, library->body_length);
  path[library->body_length]= 0;
  if (!(bytes= read_file(path, &length)))
  {
    wasm_report("can not read the library's file: %s", strerror(errno));
    return NULL;
  }
  if (length < 4 || memcmp(bytes, "\0asm", 4))
  {
    wasm_report("the library's file is not a binary wasm file");
    component= NULL;
  }
  else
    component= wasm_compile_binary((const uint8_t *) bytes, length);
  free(bytes);
  return component;
}


/*
  Removes the files of the library at path which are of another version, or
  of before versions were in the names, and older than since; all of them,
  that at path too, if since is NULL
*/
static void remove_versions(const char *dir, const char *path,
                            const struct timespec *since)
{
  const char *own= strrchr(path, '/') + 1;
  size_t length= (size_t) (strrchr(own, '.') - own);
  struct dirent *entry;
  DIR *d= opendir(dir);

  if (!d)
    return;
  while ((entry= readdir(d)))
  {
    const char *name= entry->d_name;
    struct stat st;
    if (strncmp(name, own, length) || (name[length] && name[length] != '.') ||
        (since && !strcmp(name, own)))
      continue;
    if (since &&
        (fstatat(dirfd(d), name, &st, AT_SYMLINK_NOFOLLOW) ||
         st.st_mtim.tv_sec > since->tv_sec ||
         (st.st_mtim.tv_sec == since->tv_sec &&
          st.st_mtim.tv_nsec >= since->tv_nsec)))
      continue;
    unlinkat(dirfd(d), name, 0);
  }
  closedir(d);
}


/*
  Gives the name path to the file tmp. With found, only if what has the name
  is still that file, or nothing if its st_ino is 0; otherwise tmp is removed,
  which is no error. Non-zero with errno set, and then path is as it was.
  The library's other versions from before since go.
*/
static int publish(const char *dir, const char *tmp, const char *path,
                   const struct stat *found, const struct timespec *since)
{
  struct stat now;
  int saved= 0, fd= open(dir, O_RDONLY | O_CLOEXEC);

  if (fd < 0)
    return 1;
  while (flock(fd, LOCK_EX))
    if (errno != EINTR)
    {
      saved= errno;
      break;
    }
  if (!saved && found)
  {
    if (stat(path, &now))
      memset(&now, 0, sizeof(now));
    if (now.st_ino ? !wasm_same_file(&now, found) : found->st_ino != 0)
    {
      unlink(tmp);
      close(fd);
      return 0;
    }
  }
  if (!saved && rename(tmp, path))
    saved= errno;
  if (!saved)
    remove_versions(dir, path, since);
  close(fd);                            /* which unlocks it */
  errno= saved;
  return saved != 0;
}


/*
  Non-zero with errno set, and then the file at path is as it was. For found
  and since see publish().
*/
static int write_cache(const char *path, const wasm_byte_vec_t *bytes,
                       const struct stat *found, const struct timespec *since)
{
  char dir[WASM_PATH_LENGTH], tmp[WASM_PATH_LENGTH + 32];
  int fd, saved;
  size_t pos= 0;

  snprintf(dir, sizeof(dir), "%s/wasm", psm_cache_dir());
  if ((mkdir(psm_cache_dir(), 0700) && errno != EEXIST) ||
      (mkdir(dir, 0700) && errno != EEXIST))
    return 1;
  snprintf(tmp, sizeof(tmp), "%s/.tmp-%ld", dir, (long) getpid());
  unlink(tmp);
  if ((fd= open(tmp, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600)) < 0)
    return 1;
  while (pos < bytes->size)
  {
    ssize_t n= write(fd, bytes->data + pos, bytes->size - pos);
    if (n < 0 && errno == EINTR)
      continue;
    if (n <= 0)
      break;
    pos+= (size_t) n;
  }
  saved= pos < bytes->size ? (errno ? errno : ENOSPC) : 0;
  if (close(fd) && !saved)
    saved= errno;
  if (!saved && publish(dir, tmp, path, found, since))
    saved= errno;
  if (saved)
    unlink(tmp);
  errno= saved;
  return saved != 0;
}


/* Compiles a library into its file at path. For found see publish(). */
static int make_file(const struct st_mysql_psm_library *library,
                     const char *path, const struct stat *found)
{
  wasmtime_component_t *component;
  wasm_byte_vec_t bytes;
  struct timespec since;
  int failed;

  clock_gettime(CLOCK_REALTIME, &since);
  if (!(component= compile_library(library)))
    return 1;
  failed= wasm_failed(wasmtime_component_serialize(component, &bytes),
                      "compile");
  wasmtime_component_delete(component);
  if (failed)
    return 1;
  if (write_cache(path, &bytes, found, &since))
    failed= wasm_report("can not write the library's file in %s: %s",
                        psm_cache_dir(), strerror(errno));
  wasm_byte_vec_delete(&bytes);
  return failed;
}


/* wasm_library_path() of what the server gives to load */
static int source_path(const struct st_mysql_psm_library *library, char *path)
{
  struct st_mysql_psm_using name;

  memset(&name, 0, sizeof(name));
  name.db= library->db;
  name.db_length= library->db_length;
  name.name= library->name;
  name.name_length= library->name_length;
  name.version= library->version;
  name.version_length= library->version_length;
  return wasm_library_path(&name, path);
}


int wasm_load_library(MYSQL_THD thd __attribute__((unused)),
                      enum enum_psm_library_op op,
                      const struct st_mysql_psm_library *library)
{
  char path[WASM_PATH_LENGTH], dir[WASM_PATH_LENGTH];

  if (source_path(library, path))
    return 1;
  if (op == PSM_LIBRARY_DROP)
  {
    snprintf(dir, sizeof(dir), "%s/wasm", psm_cache_dir());
    remove_versions(dir, path, NULL);
    return 0;
  }
  return make_file(library, path, NULL);
}


wasmtime_component_t *wasm_library_open(MYSQL_THD thd,
                                        const struct st_mysql_psm_using *library,
                                        char *path, struct stat *file)
{
  int again;
  /* More than once if other sessions load the library meanwhile */
  for (again= 0;; again++)
  {
    wasmtime_component_t *component;
    struct st_mysql_psm_library source;
    char now[WASM_PATH_LENGTH];
    /*
      The file's own state comes first: if another session replaces the file
      before it is opened, the next look finds a difference
    */
    if (stat(path, file))
    {
      if (again == 3)
      {
        wasm_report("can not read the library's file in %s: %s",
                    psm_cache_dir(), strerror(errno));
        return NULL;
      }
      memset(file, 0, sizeof(*file));
    }
    else
    {
      wasmtime_error_t *error=
        wasmtime_component_deserialize_file(wasm_engine, path, &component);
      if (!error)
        return component;
      if (again)
      {
        wasm_failed(error, "the library's compiled file");
        return NULL;
      }
      /* Damaged, or of another Wasmtime */
      wasmtime_error_delete(error);
    }
    switch (psm_library(thd, library->db, library->db_length, library->name,
                        library->name_length, &source)) {
    case 0:
      break;
    case 1:
      wasm_report("library %.*s.%.*s does not exist",
                  (int) library->db_length, library->db,
                  (int) library->name_length, library->name);
      return NULL;
    default:
      return NULL;              /* the server has the error */
    }
    if (source_path(&source, now))
      return NULL;
    if (strcmp(now, path))
    {
      /* Another definition by now than when USING was read */
      strcpy(path, now);
      if (stat(path, file))
        memset(file, 0, sizeof(*file));
    }
    if (make_file(&source, path, file))
      return NULL;
  }
}
