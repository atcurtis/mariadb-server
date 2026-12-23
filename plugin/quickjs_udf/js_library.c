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


int js_load_library(MYSQL_THD thd, enum enum_psm_library_op op,
                    const struct st_mysql_psm_library *library)
{
  char key[JS_KEY_LENGTH], root[PATH_LENGTH], main[PATH_LENGTH];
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
  if (!failed && js_store_install(key, check.files, check.count, main))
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

