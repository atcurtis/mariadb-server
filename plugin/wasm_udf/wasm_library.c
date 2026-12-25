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
  is <psm_cache_dir>/wasm/<db>.<name>, the names encoded so that neither has
  a '.' or a '/'.

  A load writes a file of its own and renames it over the old one. Wasmtime
  maps the file when it opens it, and what is mapped stays when the name goes
  to another file, so nothing needs to know who still uses the old one.

  The files are machine code, which Wasmtime trusts: only the server's user
  can write them, and wasm code sees no files.
*/

#include "wasm_udf.h"
#include <mysql/service_psm_library.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* A database or library name as encode() makes it, and the two as a key */
#define ENCODED_LENGTH (NAME_CHAR_LEN * 2 * 5 + 1)
#define KEY_LENGTH (2 * ENCODED_LENGTH)
#define PATH_LENGTH (2 * FN_REFLEN)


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


/* The library's file in the cache; non-zero with an error if too long */
static int path_of(const char *db, size_t db_length, const char *name,
                   size_t name_length, char *path)
{
  char edb[ENCODED_LENGTH], ename[ENCODED_LENGTH];
  if (encode(db, db_length, edb, sizeof(edb)) < 0 ||
      encode(name, name_length, ename, sizeof(ename)) < 0 ||
      snprintf(path, PATH_LENGTH, "%s/wasm/%s.%s", psm_cache_dir(), edb,
               ename) >= PATH_LENGTH)
    return wasm_report("the name of the library is too long");
  return 0;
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
  char path[PATH_LENGTH], *bytes;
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


/* Non-zero with errno set, and then the file at path is as it was */
static int write_cache(const char *path, const wasm_byte_vec_t *bytes)
{
  char dir[PATH_LENGTH], tmp[PATH_LENGTH + 32];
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
  if (!saved && rename(tmp, path))
    saved= errno;
  if (saved)
    unlink(tmp);
  errno= saved;
  return saved != 0;
}


int wasm_load_library(MYSQL_THD thd __attribute__((unused)),
                      enum enum_psm_library_op op,
                      const struct st_mysql_psm_library *library)
{
  char path[PATH_LENGTH];
  wasmtime_component_t *component;
  wasm_byte_vec_t bytes;
  int failed;

  if (path_of(library->db, library->db_length, library->name,
              library->name_length, path))
    return 1;
  if (op == PSM_LIBRARY_DROP)
  {
    unlink(path);
    return 0;
  }
  if (!(component= compile_library(library)))
    return 1;
  failed= wasm_failed(wasmtime_component_serialize(component, &bytes),
                      "compile");
  wasmtime_component_delete(component);
  if (failed)
    return 1;
  if (write_cache(path, &bytes))
    failed= wasm_report("can not write the library's file in %s: %s",
                        psm_cache_dir(), strerror(errno));
  wasm_byte_vec_delete(&bytes);
  return failed;
}
