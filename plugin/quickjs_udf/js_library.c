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
  Libraries of JavaScript: a module after AS, or a module file by EXTERNAL
  NAME with the files it imports from its own directory. load_library()
  checks a library without running it, then keeps a copy of its files in
  the plugin's cache, as js_store.c does.
*/

#include "quickjs_udf.h"
#include <mysqld_error.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <ftw.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* The name of the library's module in a tree of AS code */
#define ENTRY "index.js"
#define PATH_LENGTH JS_PATH_LENGTH


static int report(const char *message)
{
  my_printf_error(ER_ERROR_WHEN_EXECUTING_COMMAND, "JavaScript: %s", MYF(0),
                  message);
  return -1;
}


/*
  A database or library name as one path segment, as the Java plugin makes
  it: letters, digits and _ as they are, any other UTF-16 unit as @ and four
  hex digits. Returns the length, or -1 if it does not fit in size.
*/
static int encode(const char *name, size_t length, char *to, size_t size)
{
  const unsigned char *s= (const unsigned char *) name,
                      *end= s + length;
  size_t pos= 0;

  while (s < end)
  {
    unsigned long c= *s++;
    int more= c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
    if (more)
      c&= 0x3f >> more;
    for (; more && s < end; more--)
      c= (c << 6) | (*s++ & 0x3f);
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
        (c >= '0' && c <= '9') || c == '_')
    {
      if (pos + 1 >= size)
        return -1;
      to[pos++]= (char) c;
    }
    else
    {
      unsigned long units[2];
      int count= 1, i;
      if (c > 0xffff)
      {
        c-= 0x10000;
        units[0]= 0xd800 + (c >> 10);
        units[1]= 0xdc00 + (c & 0x3ff);
        count= 2;
      }
      else
        units[0]= c;
      for (i= 0; i < count; i++)
      {
        if (pos + 6 >= size)
          return -1;
        pos+= (size_t) sprintf(to + pos, "@%04lx", units[i]);
      }
    }
  }
  to[pos]= 0;
  return (int) pos;
}


/* <db>.<name>, encoded, as the store knows a library; non-zero if too long */
static int key_of(const char *db, size_t db_length, const char *name,
                  size_t name_length, char *key)
{
  int length= encode(db, db_length, key, JS_ENCODED_LENGTH);
  if (length < 0)
    return 1;
  key[length]= '.';
  return encode(name, name_length, key + length + 1, JS_ENCODED_LENGTH) < 0;
}


/* realpath() into a buffer of size; non-zero with errno set */
static int real_path(const char *path, char *to, size_t size)
{
  char *real= realpath(path, NULL);
  int failed;

  if (!real)
    return 1;
  if ((failed= strlen(real) >= size))
    errno= ENAMETOOLONG;
  else
    strcpy(to, real);
  free(real);
  return failed;
}


/*
  The check of a library: a runtime of its own, whose loader reads the
  files the module imports and keeps them for the tree. A library another
  one imports is an empty module here: it may not exist yet, and nothing is
  linked or run.
*/
struct js_check
{
  const char *root;             /* the library file's directory, or NULL */
  size_t root_length;
  struct js_file *files;
  int count, allocated;
};


/* Takes code, which is freed with the check */
static int keep_file(struct js_check *check, const char *name, char *code,
                     size_t length)
{
  if (check->count == check->allocated)
  {
    int allocated= check->allocated ? 2 * check->allocated : 8;
    struct js_file *files= (struct js_file *)
      realloc(check->files, allocated * sizeof(*files));
    if (!files)
      return 1;
    check->files= files;
    check->allocated= allocated;
  }
  if (!(check->files[check->count].name= strdup(name)))
    return 1;
  check->files[check->count].code= code;
  check->files[check->count].length= length;
  check->count++;
  return 0;
}


static void free_check(struct js_check *check)
{
  int i;
  for (i= 0; i < check->count; i++)
  {
    free(check->files[i].name);
    free(check->files[i].code);
  }
  free(check->files);
}


/*
  A bare specifier, name or db.name, is a library; ./ and ../ are files of
  the importing one's directory, where symbolic links lead. The name of a
  file is its path from the directory of the library's file.
*/
static char *check_normalize(JSContext *ctx, const char *base,
                             const char *spec, void *opaque)
{
  struct js_check *check= (struct js_check *) opaque;
  char path[PATH_LENGTH], real[PATH_LENGTH];
  const char *slash, *s;

  if (!strncmp(spec, "./", 2) || !strncmp(spec, "../", 3))
  {
    if (!check->root || !strncmp(base, "library:", 8))
    {
      JS_ThrowReferenceError(ctx, "cannot import %s: a library after AS has "
                             "no files", spec);
      return NULL;
    }
    slash= strrchr(base, '/');
    if (snprintf(path, sizeof(path), "%s/%.*s%s", check->root,
                 slash ? (int) (slash - base + 1) : 0, base, spec) >=
        (int) sizeof(path) || real_path(path, real, sizeof(real)))
    {
      JS_ThrowReferenceError(ctx, "cannot import %s: %s", spec,
                             strerror(errno));
      return NULL;
    }
    if (strncmp(real, check->root, check->root_length) ||
        real[check->root_length] != '/')
    {
      JS_ThrowReferenceError(ctx, "cannot import %s: it is outside the "
                             "directory of the library's file", spec);
      return NULL;
    }
    return js_strdup(ctx, real + check->root_length + 1);
  }
  for (s= spec; *s; s++)
    if (!(isalnum((unsigned char) *s) || *s == '_' || *s == '$' ||
          (*s == '.' && s != spec && s[1] && !strchr(s + 1, '.'))))
    {
      JS_ThrowReferenceError(ctx, "cannot import %s", spec);
      return NULL;
    }
  if (!*spec)
  {
    JS_ThrowReferenceError(ctx, "cannot import an empty name");
    return NULL;
  }
  snprintf(path, sizeof(path), "library:%s", spec);
  return js_strdup(ctx, path);
}


static int empty_module(JSContext *ctx __attribute__((unused)),
                        JSModuleDef *m __attribute__((unused)))
{
  return 0;
}


static JSModuleDef *check_loader(JSContext *ctx, const char *name,
                                 void *opaque)
{
  struct js_check *check= (struct js_check *) opaque;
  char path[PATH_LENGTH];
  char *code;
  size_t length;
  JSValue module;
  JSModuleDef *m;

  if (!strncmp(name, "library:", 8))
    return JS_NewCModule(ctx, name, empty_module);
  if (snprintf(path, sizeof(path), "%s/%s", check->root, name) >=
      (int) sizeof(path) || !(code= js_read_file(path, &length)))
  {
    JS_ThrowReferenceError(ctx, "cannot read %s: %s", name, strerror(errno));
    return NULL;
  }
  if (keep_file(check, name, code, length))
  {
    free(code);
    JS_ThrowOutOfMemory(ctx);
    return NULL;
  }
  module= JS_Eval(ctx, code, length, name,
                  JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
  if (JS_IsException(module))
    return NULL;
  /* The context keeps the module */
  m= (JSModuleDef *) JS_VALUE_GET_PTR(module);
  JS_FreeValue(ctx, module);
  return m;
}


/* The exception of a check, with where it is when it is a SyntaxError */
static void report_check(JSContext *ctx, int external)
{
  JSValue exception= JS_GetException(ctx);
  const char *text= NULL, *name= NULL, *file= NULL;
  int line= 0;

  if (JS_IsError(ctx, exception))
  {
    JSValue value= JS_GetPropertyStr(ctx, exception, "name");
    name= JS_ToCString(ctx, value);
    JS_FreeValue(ctx, value);
    value= JS_GetPropertyStr(ctx, exception, "message");
    text= JS_ToCString(ctx, value);
    JS_FreeValue(ctx, value);
    value= JS_GetPropertyStr(ctx, exception, "fileName");
    file= JS_IsString(value) ? JS_ToCString(ctx, value) : NULL;
    JS_FreeValue(ctx, value);
    value= JS_GetPropertyStr(ctx, exception, "lineNumber");
    if (!JS_IsNumber(value) || JS_ToInt32(ctx, &line, value))
      line= 0;
    JS_FreeValue(ctx, value);
  }
  else
    text= JS_ToCString(ctx, exception);
  if (line > 0 && file && external)
    my_printf_error(ER_ERROR_WHEN_EXECUTING_COMMAND,
                    "JavaScript: %s: %s at line %d of %s", MYF(0),
                    name ? name : "Error", text ? text : "", line, file);
  else if (line > 0)
    my_printf_error(ER_ERROR_WHEN_EXECUTING_COMMAND,
                    "JavaScript: %s: %s at line %d", MYF(0),
                    name ? name : "Error", text ? text : "", line);
  else
    my_printf_error(ER_ERROR_WHEN_EXECUTING_COMMAND,
                    "JavaScript: %s%s%s", MYF(0), name ? name : "",
                    name ? ": " : "", text ? text : "an exception");
  JS_FreeCString(ctx, name);
  JS_FreeCString(ctx, text);
  JS_FreeCString(ctx, file);
  JS_FreeValue(ctx, exception);
}


/*
  Compiles the library's module and those it imports, without running
  anything. *main is the module's name in the tree. Non-zero after an
  error it reports.
*/
static int check_library(MYSQL_THD thd,
                         const struct st_mysql_psm_library *library,
                         struct js_check *check, char *root, char *main)
{
  JSRuntime *rt;
  JSContext *ctx;
  JSValue module;
  char *code;
  size_t length;
  int failed= 1;

  if (library->external)
  {
    char path[PATH_LENGTH], *slash;
    if (library->body_length >= sizeof(path))
      return report("the path of the library's file is too long");
    memcpy(path, library->body, library->body_length);
    path[library->body_length]= 0;
    if (real_path(path, root, PATH_LENGTH) || !(slash= strrchr(root, '/')))
    {
      my_printf_error(ER_ERROR_WHEN_EXECUTING_COMMAND,
                      "JavaScript: cannot read %s: %s", MYF(0), path,
                      strerror(errno));
      return 1;
    }
    strcpy(main, slash + 1);
    *slash= 0;
    check->root= root;
    check->root_length= strlen(root);
    if (!(code= js_read_file(path, &length)))
    {
      my_printf_error(ER_ERROR_WHEN_EXECUTING_COMMAND,
                      "JavaScript: cannot read %s: %s", MYF(0), path,
                      strerror(errno));
      return 1;
    }
  }
  else
  {
    strcpy(main, ENTRY);
    if (!(code= (char *) malloc(library->body_length + 1)))
      return report("out of memory");
    memcpy(code, library->body, library->body_length);
    code[library->body_length]= 0;
    length= library->body_length;
  }
  if (keep_file(check, main, code, length))
  {
    free(code);
    return report("out of memory");
  }
  if (!(rt= JS_NewRuntime()))
    return report("out of memory");
  JS_SetMaxStackSize(rt, js_stack_size(thd));
  JS_SetModuleLoaderFunc(rt, check_normalize, check_loader, check);
  if (!(ctx= JS_NewContext(rt)))
  {
    JS_FreeRuntime(rt);
    return report("out of memory");
  }
  module= JS_Eval(ctx, code, length, main,
                  JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
  if (JS_IsException(module) || JS_ResolveModule(ctx, module) < 0)
    report_check(ctx, library->external);
  else
    failed= 0;
  JS_FreeValue(ctx, module);
  JS_FreeContext(ctx);
  JS_FreeRuntime(rt);
  return failed;
}


/* A version as the server gives it, which isn't zero terminated */
static void copy_version(char *to, const char *version, size_t length)
{
  snprintf(to, JS_VERSION_LENGTH, "%.*s", (int) length, version);
}


int js_load_library(MYSQL_THD thd, enum enum_psm_library_op op,
                    const struct st_mysql_psm_library *library)
{
  char key[JS_KEY_LENGTH], root[PATH_LENGTH], main[PATH_LENGTH],
       version[JS_VERSION_LENGTH];
  struct js_check check;
  int failed;

  if (key_of(library->db, library->db_length, library->name,
             library->name_length, key))
    return report("the name of the library is too long") != 0;
  if (op == PSM_LIBRARY_DROP)
  {
    js_store_drop(key);
    return 0;
  }
  memset(&check, 0, sizeof(check));
  failed= check_library(thd, library, &check, root, main);
  copy_version(version, library->version, library->version_length);
  if (!failed && js_store_install(key, version, check.files, check.count,
                                  main))
  {
    my_printf_error(ER_ERROR_WHEN_EXECUTING_COMMAND,
                    "JavaScript: can not write the library's files in %s: "
                    "%s", MYF(0), psm_cache_dir(), strerror(errno));
    failed= 1;
  }
  free_check(&check);
  /* What a load left behind, and what others left, may go now */
  if (op == PSM_LIBRARY_OPTIMIZE)
    js_store_scan();
  return failed;
}


/*
  The modules of a session's runtime. A library is library:<db>/<name> and
  a file of it library:<db>/<name>/<path>, with the names encoded as in the
  trees, so that a name holds no '/'. A bare specifier is a library of the
  importing one's database, db.name one of that database; from a routine's
  own code, which has no database here, only db.name. ./ and ../ are files
  of the importing library's tree, which must stay in it.
*/

#define LIBRARY_PREFIX "library:"
#define LIBRARY_PREFIX_LENGTH (sizeof(LIBRARY_PREFIX) - 1)


static void put_utf8(char *to, size_t *pos, unsigned long c)
{
  if (c < 0x80)
    to[(*pos)++]= (char) c;
  else if (c < 0x800)
  {
    to[(*pos)++]= (char) (0xc0 | (c >> 6));
    to[(*pos)++]= (char) (0x80 | (c & 0x3f));
  }
  else if (c < 0x10000)
  {
    to[(*pos)++]= (char) (0xe0 | (c >> 12));
    to[(*pos)++]= (char) (0x80 | ((c >> 6) & 0x3f));
    to[(*pos)++]= (char) (0x80 | (c & 0x3f));
  }
  else
  {
    to[(*pos)++]= (char) (0xf0 | (c >> 18));
    to[(*pos)++]= (char) (0x80 | ((c >> 12) & 0x3f));
    to[(*pos)++]= (char) (0x80 | ((c >> 6) & 0x3f));
    to[(*pos)++]= (char) (0x80 | (c & 0x3f));
  }
}


/* encode() back into to, which has length + 1 bytes or more */
static size_t decode(const char *name, size_t length, char *to)
{
  size_t pos= 0, i= 0;
  unsigned long high= 0;

  while (i < length)
  {
    unsigned long c= (unsigned char) name[i];
    char hex[5];
    if (c == '@' && i + 5 <= length)
    {
      memcpy(hex, name + i + 1, 4);
      hex[4]= 0;
      c= strtoul(hex, NULL, 16);
      i+= 5;
      if (c >= 0xd800 && c < 0xdc00)
      {
        high= c;
        continue;
      }
      if (high && c >= 0xdc00 && c < 0xe000)
        c= 0x10000 + ((high - 0xd800) << 10) + (c - 0xdc00);
      high= 0;
    }
    else
      i++;
    put_utf8(to, &pos, c);
  }
  to[pos]= 0;
  return pos;
}


/* Whether a name is as encode() makes it, so it is one segment of a path */
static int is_encoded(const char *name, size_t length)
{
  size_t i;
  for (i= 0; i < length; i++)
  {
    if (name[i] == '@')
    {
      size_t j;
      for (j= 1; j <= 4; j++)
        if (i + j >= length || !isxdigit((unsigned char) name[i + j]))
          return 0;
      i+= 4;
    }
    else if (!isalnum((unsigned char) name[i]) && name[i] != '_')
      return 0;
  }
  return length > 0;
}


/*
  Splits library:<db>/<name>[/<path>]: the lengths of the encoded db and
  name, and the path, NULL for the library's own module. Non-zero if name
  is not one of a library: a routine's code can name a module so, and
  only names encode() makes stay in the plugin's directory.
*/
static int split_name(const char *name, size_t *db_length,
                      size_t *name_length, const char **path)
{
  const char *db, *slash, *end;

  if (strncmp(name, LIBRARY_PREFIX, LIBRARY_PREFIX_LENGTH))
    return 1;
  db= name + LIBRARY_PREFIX_LENGTH;
  if (!(slash= strchr(db, '/')) || slash == db)
    return 1;
  *db_length= (size_t) (slash - db);
  end= strchr(slash + 1, '/');
  *name_length= end ? (size_t) (end - slash - 1) : strlen(slash + 1);
  *path= end ? end + 1 : NULL;
  return !is_encoded(db, *db_length) || !is_encoded(slash + 1, *name_length);
}


/*
  What psm_library() says of a library, from encoded names; db and name
  get them as they are, NAME_LEN * 4 + 1 long
*/
static int ask_library(struct js_session *session, const char *edb,
                       size_t edb_length, const char *ename,
                       size_t ename_length, char *db, char *name,
                       struct st_mysql_psm_library *library)
{
  size_t db_length= decode(edb, edb_length, db),
         name_length= decode(ename, ename_length, name);
  return psm_library(session->thd, db, db_length, name, name_length,
                     library);
}


/* The version of a library in the USING of the routine; 1 if it isn't there */
static int using_version(struct js_session *session, const char *key,
                         char *version)
{
  char lib_key[JS_KEY_LENGTH];
  int i;

  for (i= 0; i < session->lib_count; i++)
  {
    const struct st_mysql_psm_using *lib= &session->libs[i];
    if (!key_of(lib->db, lib->db_length, lib->name, lib->name_length,
                lib_key) && !strcmp(lib_key, key))
    {
      copy_version(version, lib->version, lib->version_length);
      return 0;
    }
  }
  return 1;
}


/*
  The directory of the library's copy, from encoded names, which the
  session holds until its outermost call returns: 0, 1 when the library
  has no copy of its version, -1 with errno set, or with server_error set
  when the server has the error.

  The version is version, if it isn't NULL, or that of USING. Of a library
  which another imports the server is asked, the first time the session
  needs it; but it can be asked only while a routine compiles, so an
  import() of a running routine takes the copy there is.
*/
static int tree_dir(struct js_session *session, const char *edb,
                    size_t edb_length, const char *ename, size_t ename_length,
                    const char *version, char *path, size_t size)
{
  char key[JS_KEY_LENGTH], db[NAME_LEN * 4 + 1], name[NAME_LEN * 4 + 1],
       now[JS_VERSION_LENGTH];
  struct st_mysql_psm_library library;

  if (edb_length + 1 + ename_length >= sizeof(key))
    return 1;
  memcpy(key, edb, edb_length);
  key[edb_length]= '.';
  memcpy(key + edb_length + 1, ename, ename_length);
  key[edb_length + 1 + ename_length]= 0;
  if (version || !session->compiling)
    ;
  else if (!using_version(session, key, now))
    version= now;
  else if (!js_store_holds(session, key) &&
           edb_length <= NAME_LEN * 5 && ename_length <= NAME_LEN * 5)
  {
    switch (ask_library(session, edb, edb_length, ename, ename_length, db,
                        name, &library)) {
    case 0:
      copy_version(now, library.version, library.version_length);
      version= now;
      break;
    case 1:
      return 1;
    default:
      session->server_error= 1;
      return -1;
    }
  }
  return js_store_hold(session, key, version, path, size);
}


/* The name of the module of the copy in dir, from its file main */
static int main_of(const char *dir, char *main, size_t size)
{
  char path[PATH_LENGTH];
  char *text;
  size_t length;

  if (snprintf(path, sizeof(path), "%s/main", dir) >= (int) sizeof(path) ||
      !(text= js_read_file(path, &length)))
    return 1;
  if (length >= size)
  {
    free(text);
    return 1;
  }
  memcpy(main, text, length + 1);
  free(text);
  return 0;
}


static char *session_normalize(JSContext *ctx, const char *base,
                               const char *spec, void *opaque)
{
  struct js_session *session= (struct js_session *) opaque;
  char edb[NAME_LEN * 5 + 1], ename[NAME_LEN * 5 + 1];
  char path[PATH_LENGTH], dir[PATH_LENGTH], real[PATH_LENGTH],
       real_dir[PATH_LENGTH], main[PATH_LENGTH];
  size_t db_length, name_length, real_length;
  const char *file, *dot, *slash, *s;
  int is_library= !split_name(base, &db_length, &name_length, &file);

  if (!strncmp(spec, "./", 2) || !strncmp(spec, "../", 3))
  {
    const char *name= base + LIBRARY_PREFIX_LENGTH + db_length + 1;
    if (!is_library ||
        tree_dir(session, base + LIBRARY_PREFIX_LENGTH, db_length, name,
                 name_length, NULL, dir, sizeof(dir)) ||
        main_of(dir, main, sizeof(main)) ||
        strlen(dir) + sizeof("/files") > sizeof(dir))
    {
      JS_ThrowReferenceError(ctx, "cannot import %s", spec);
      return NULL;
    }
    strcat(dir, "/files");
    if (!file)
      file= main;
    slash= strrchr(file, '/');
    if (snprintf(path, sizeof(path), "%s/%.*s%s", dir,
                 slash ? (int) (slash - file + 1) : 0, file, spec) >=
        (int) sizeof(path) || real_path(path, real, sizeof(real)) ||
        real_path(dir, real_dir, sizeof(real_dir)))
    {
      JS_ThrowReferenceError(ctx, "cannot import %s: %s", spec,
                             strerror(errno));
      return NULL;
    }
    real_length= strlen(real_dir);
    if (strncmp(real, real_dir, real_length) || real[real_length] != '/')
    {
      JS_ThrowReferenceError(ctx, "cannot import %s: it is outside the "
                             "library", spec);
      return NULL;
    }
    /* The library's own module is one, by whichever name it is imported */
    if (!strcmp(real + real_length + 1, main))
      snprintf(path, sizeof(path), LIBRARY_PREFIX "%.*s",
               (int) (db_length + 1 + name_length),
               base + LIBRARY_PREFIX_LENGTH);
    else
      snprintf(path, sizeof(path), LIBRARY_PREFIX "%.*s/%s",
               (int) (db_length + 1 + name_length),
               base + LIBRARY_PREFIX_LENGTH, real + real_length + 1);
    return js_strdup(ctx, path);
  }

  /* A library by its module's name, as USING imports one */
  if (!split_name(spec, &db_length, &name_length, &file) && !file)
    return js_strdup(ctx, spec);

  for (s= spec; *s; s++)
    if (!(isalnum((unsigned char) *s) || *s == '_' || *s == '$' ||
          (*s == '.' && s != spec && s[1] && !strchr(s + 1, '.'))))
    {
      JS_ThrowReferenceError(ctx, "cannot import %s", spec);
      return NULL;
    }
  if (!*spec)
  {
    JS_ThrowReferenceError(ctx, "cannot import an empty name");
    return NULL;
  }
  if ((dot= strchr(spec, '.')))
  {
    if (encode(spec, (size_t) (dot - spec), edb, sizeof(edb)) < 0)
    {
      JS_ThrowReferenceError(ctx, "cannot import %s", spec);
      return NULL;
    }
    spec= dot + 1;
  }
  else if (is_library)
  {
    split_name(base, &db_length, &name_length, &file);
    memcpy(edb, base + LIBRARY_PREFIX_LENGTH, db_length);
    edb[db_length]= 0;
  }
  else
  {
    JS_ThrowReferenceError(ctx, "cannot import %s: a routine names the "
                           "database of the library, or has it in USING",
                           spec);
    return NULL;
  }
  if (encode(spec, strlen(spec), ename, sizeof(ename)) < 0)
  {
    JS_ThrowReferenceError(ctx, "cannot import %s", spec);
    return NULL;
  }
  snprintf(path, sizeof(path), LIBRARY_PREFIX "%s/%s", edb, ename);
  return js_strdup(ctx, path);
}


/*
  A library without a tree of its version in this process's view, as one
  created before the cache was emptied, is asked of the server and loaded;
  that is allowed only while a routine compiles. version gets that of what
  was loaded. Non-zero with an exception.
*/
static int load_missing(JSContext *ctx, struct js_session *session,
                        const char *edb, size_t edb_length,
                        const char *ename, size_t ename_length,
                        char *version)
{
  char db[NAME_LEN * 4 + 1], name[NAME_LEN * 4 + 1];
  struct st_mysql_psm_library library;

  if (edb_length > NAME_LEN * 5 || ename_length > NAME_LEN * 5)
  {
    JS_ThrowReferenceError(ctx, "the name of the library is too long");
    return 1;
  }
  if (!session->compiling)
  {
    decode(edb, edb_length, db);
    decode(ename, ename_length, name);
    JS_ThrowReferenceError(ctx, "LIBRARY %s.%s does not exist, or is not "
                           "loaded: OPTIMIZE LIBRARY loads it", db, name);
    return 1;
  }
  switch (ask_library(session, edb, edb_length, ename, ename_length, db,
                      name, &library)) {
  case 0:
    copy_version(version, library.version, library.version_length);
    if (!js_load_library(session->thd, PSM_LIBRARY_OPTIMIZE, &library))
      return 0;
    break;
  case 1:
    JS_ThrowReferenceError(ctx, "LIBRARY %s.%s does not exist", db, name);
    return 1;
  default:
    break;
  }
  /* The server has the error */
  session->server_error= 1;
  JS_ThrowReferenceError(ctx, "LIBRARY %s.%s can not be loaded", db, name);
  return 1;
}


static JSModuleDef *session_loader(JSContext *ctx, const char *module_name,
                                   void *opaque)
{
  struct js_session *session= (struct js_session *) opaque;
  char dir[PATH_LENGTH], path[PATH_LENGTH], main[PATH_LENGTH],
       version[JS_VERSION_LENGTH];
  size_t db_length, name_length, length;
  const char *file, *edb, *ename;
  char *code;
  int found, tries;
  JSValue module, meta;
  JSModuleDef *m;

  if (split_name(module_name, &db_length, &name_length, &file))
  {
    JS_ThrowReferenceError(ctx, "cannot import %s", module_name);
    return NULL;
  }
  edb= module_name + LIBRARY_PREFIX_LENGTH;
  ename= edb + db_length + 1;
  /* Again if another session loaded another version meanwhile */
  for (tries= 0;
       (found= tree_dir(session, edb, db_length, ename, name_length,
                        tries ? version : NULL, dir, sizeof(dir))); tries++)
  {
    if (found < 0)
    {
      JS_ThrowReferenceError(ctx, "cannot read the library %s: %s",
                             module_name, strerror(errno));
      return NULL;
    }
    if (tries == 3)
    {
      JS_ThrowReferenceError(ctx, "cannot import %s", module_name);
      return NULL;
    }
    if (load_missing(ctx, session, edb, db_length, ename, name_length,
                     version))
      return NULL;
  }
  if (!file)
  {
    if (main_of(dir, main, sizeof(main)))
    {
      JS_ThrowReferenceError(ctx, "cannot read the library %s",
                             module_name);
      return NULL;
    }
    file= main;
  }
  if (snprintf(path, sizeof(path), "%s/files/%s", dir, file) >=
      (int) sizeof(path) ||
      !(code= js_read_file(path, &length)))
  {
    JS_ThrowReferenceError(ctx, "cannot read %s: %s", module_name,
                           strerror(errno));
    return NULL;
  }
  module= JS_Eval(ctx, code, length, module_name,
                  JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
  free(code);
  if (JS_IsException(module))
    return NULL;
  /* The context keeps the module */
  m= (JSModuleDef *) JS_VALUE_GET_PTR(module);
  JS_FreeValue(ctx, module);
  meta= JS_GetImportMeta(ctx, m);
  if (JS_IsException(meta) ||
      JS_SetPropertyStr(ctx, meta, "url",
                        JS_NewString(ctx, module_name)) < 0)
  {
    JS_FreeValue(ctx, meta);
    return NULL;
  }
  JS_FreeValue(ctx, meta);
  return m;
}


void js_library_loader(JSRuntime *rt, struct js_session *session)
{
  JS_SetModuleLoaderFunc(rt, session_normalize, session_loader, session);
}


int js_library_module(const struct st_mysql_psm_using *lib, char *to,
                      size_t size)
{
  char edb[NAME_LEN * 5 + 1], ename[NAME_LEN * 5 + 1];
  if (encode(lib->db, lib->db_length, edb, sizeof(edb)) < 0 ||
      encode(lib->name, lib->name_length, ename, sizeof(ename)) < 0)
    return 1;
  return snprintf(to, size, LIBRARY_PREFIX "%s/%s", edb, ename) >= (int) size;
}
