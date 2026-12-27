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

#ifndef QUICKJS_UDF_INCLUDED
#define QUICKJS_UDF_INCLUDED

#include <my_global.h>
#include <mysql/plugin_psm.h>
#include <mysql_time.h>
#include <quickjs/quickjs.h>

/*
  What a session keeps: one runtime, for all the routines it calls. The
  routines of a statement each have a context of their own in it.
*/
struct js_session
{
  JSRuntime *rt;
  MYSQL_THD thd;
  /* The running execute(), NULL between calls; an inner call saves it */
  MYSQL_PSM_CONTEXT context;
  /* Calls of compile() and execute() which are running, one in another */
  int depth;
  /* The connection of the running execute(), NULL until its first SQL */
  struct st_mysql *mysql;
  /* The number of calls of execute(), for options which last one call */
  unsigned long long calls;
  /*
    A callback set an error in the session: the exception JavaScript has
    for it is not reported again, and the call fails
  */
  int server_error;
  /*
    Calls of compile() which are running: only then may a library be asked
    of the server, with psm_library()
  */
  int compiling;
  /* The libraries of USING of the innermost of them */
  const struct st_mysql_psm_using *libs;
  int lib_count;
  /* The copies of libraries it holds until its outermost call returns */
  struct js_holds *holds;
};

/*
  What the type text of a parameter tells, beyond param_type(): the result
  has no param_type(), and SET, JSON and UNSIGNED are not in it.
*/
enum js_category
{
  JS_CAT_UNKNOWN,               /* no type text, as for TYPE OF */
  JS_CAT_INTEGER, JS_CAT_REAL, JS_CAT_DATE, JS_CAT_TIME, JS_CAT_TEXT
};
#define JS_TYPE_UNSIGNED 1
#define JS_TYPE_JSON 2
#define JS_TYPE_SET 4
#define JS_TYPE_BIT 8
#define JS_TYPE_DECIMAL 16

struct js_type
{
  unsigned char category;       /* enum js_category */
  unsigned char flags;          /* JS_TYPE_* */
};

/* The values of mariadb.IntegerType and mariadb.DecimalType */
enum js_integer_type
{
  JS_INT_BIGINT, JS_INT_STRING, JS_INT_UNSAFE_BIGINT, JS_INT_UNSAFE_STRING
};
enum js_decimal_type { JS_DEC_STRING, JS_DEC_NUMBER };

/* How values of SQL become values of JavaScript */
struct js_options
{
  int integer_type;             /* enum js_integer_type */
  int decimal_type;             /* enum js_decimal_type */
};

/* UNSAFE_STRING and STRING */
extern const struct js_options js_default_options;

/* What a context keeps, its opaque: the prelude's helpers for the core */
struct js_context
{
  JSValue internal;
};

/* A compiled routine: the code after AS, in a context of its own */
struct st_mysql_psmroutine
{
  struct js_session *session;
  JSContext *ctx;
  JSValue function;             /* async (parameters) => [result, OUTs] */
  int param_count;
  int *out_params;              /* the OUT and INOUT ones, in order */
  int out_count;
  struct js_type *types;        /* of each parameter */
  struct js_type result;        /* of a function's result */
};

/* js_values.c */

/* The type of a parameter from its type text, as compile() gets it */
void js_type_of(const char *type, size_t length, struct js_type *to);
/* A string of the server, in its character set (NULL is utf8) */
JSValue js_new_string(JSContext *ctx, const char *str, size_t length,
                      const struct charset_info_st *cs);
/*
  A value from its text, as val_string() and the text protocol give it, of
  a field type of enum_field_types; JS_TYPE_* in flags.
*/
JSValue js_from_sql(JSContext *ctx, int field_type, unsigned int flags,
                    const char *str, size_t length,
                    const struct charset_info_st *cs,
                    const struct js_options *options);
/* An integer by the integer type of the options */
JSValue js_from_integer(JSContext *ctx, long long nr, int is_unsigned,
                        const struct js_options *options);
/*
  A BigInt as its 64 bits, without text: *is_unsigned when it is above
  2^63-1. Non-zero, with no exception, when it does not fit in 64 bits; -1
  with an exception when it is not a BigInt.
*/
int js_bigint_bits(JSContext *ctx, JSValueConst value, long long *bits,
                   int *is_unsigned);
/* A date, a time or a datetime; null for a zero date */
JSValue js_from_time(JSContext *ctx, MYSQL_PSM_CONTEXT context,
                     const MYSQL_TIME *ltime);
/* A helper of the prelude, by its name, called with one argument */
JSValue js_helper(JSContext *ctx, const char *name, JSValueConst arg);
/* Parameter idx; JS_EXCEPTION for an error, of JavaScript or the server */
JSValue js_argument(JSContext *ctx, MYSQL_PSM_CONTEXT context, int idx,
                    const struct js_type *type,
                    const struct js_options *options);
/*
  Store a value in parameter idx, -1 for the result, by its type. Non-zero
  for an error: an exception of ctx, or an error the server has set.
*/
int js_to_param(JSContext *ctx, MYSQL_PSM_CONTEXT context, int idx,
                const struct js_type *type, JSValueConst value);

/* quickjs_udf.c */

/* The stack JavaScript may use on this thread, as stack_size says */
size_t js_stack_size(MYSQL_THD thd);

/* js_library.c */

/* load_library() of the descriptor */
int js_load_library(MYSQL_THD thd, enum enum_psm_library_op op,
                    const struct st_mysql_psm_library *library);
/* The module loader of a session's runtime, for libraries */
void js_library_loader(JSRuntime *rt, struct js_session *session);
/*
  The name of a library's module, library:<db>/<name>, into to; non-zero
  if it does not fit. Its characters need no escape in a string of
  JavaScript.
*/
int js_library_module(const struct st_mysql_psm_using *lib, char *to,
                      size_t size);

/* js_store.c */

/* A database or library name as encode() makes it, and the two as a key */
#define JS_ENCODED_LENGTH (NAME_CHAR_LEN * 2 * 5 + 1)
#define JS_KEY_LENGTH (2 * JS_ENCODED_LENGTH)
/* A library's version, zero terminated */
#define JS_VERSION_LENGTH 65
/* The longest path of a library's file, as the server's paths */
#define JS_PATH_LENGTH (2 * FN_REFLEN)

/* A file of a library: its name relative to the library's directory */
struct js_file
{
  char *name;
  char *code;
  size_t length;
};

/* A whole file, zero terminated; NULL with errno set */
char *js_read_file(const char *path, size_t *length);
/*
  The library <key> as a new copy, unless its copy has this version and
  these files; the copy it had goes when nothing uses it. Non-zero with
  errno set.
*/
int js_store_install(const char *key, const char *version,
                     const struct js_file *files, int count,
                     const char *main);
/* The library <key> is no more */
void js_store_drop(const char *key);
/*
  The directory of the copy of the library <key> which the session holds,
  until js_store_release(): 0, 1 when there is none of that version, -1
  with errno set. With version NULL any does, first the one it holds.
*/
int js_store_hold(struct js_session *session, const char *key,
                  const char *version, char *dir, size_t size);
/* Whether the session holds a copy of the library <key> */
int js_store_holds(struct js_session *session, const char *key);
void js_store_release(struct js_session *session);
/* Removes the copies no library names and no process uses */
void js_store_scan(void);
/* At the plugin's init, in the server only, and deinit */
void js_store_init(void);
void js_store_deinit(void);

/* js_sql.c */

/* Once, at plugin start */
void js_sql_init(void);
/* For each new runtime: the class of a result; non-zero for an error */
int js_sql_runtime(JSRuntime *rt);
/* The native functions for SQL, into the object the prelude gets */
void js_sql_natives(JSContext *ctx, JSValue native);
/* Close the connection of the running execute(), if it has one */
void js_sql_close(struct js_session *session);

/* The context of the running execute(), for the native functions */
MYSQL_PSM_CONTEXT js_current(JSContext *ctx);

/*
  Turn the exception of ctx, or the value a promise was rejected with, into
  the error of the session. It frees the value.
*/
void js_report(JSContext *ctx, MYSQL_PSM_CONTEXT context, JSValue exception);

#endif
