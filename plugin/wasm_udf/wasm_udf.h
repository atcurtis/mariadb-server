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

#ifndef WASM_UDF_INCLUDED
#define WASM_UDF_INCLUDED

/* Before my_global.h, which makes bool an error in C */
#include <wasm.h>
#include <wasi.h>
#include <wasmtime.h>
#include <my_global.h>
#include <mysql/plugin.h>
#include <mysql/plugin_psm.h>
#include <sys/stat.h>

/* wasm_udf.c */

/* Only in a fence process; NULL in the server, which never runs Wasmtime */
extern wasm_engine_t *wasm_engine;
/* Set an error in the session; always 1 */
int wasm_report(const char *format, ...)
  __attribute__((format(printf, 1, 2)));
/* What a line of wasm_log() can have: a message is no longer than this */
#define WASM_LOG_LINE 480
/*
  A line for the error log, which may come from a component: what could look
  like a line of its own there is made ?
*/
void wasm_log(const char *text, size_t length);
/*
  0 if there is no error. Else 1, with the error set in the session as what
  and Wasmtime's message, and the error freed.
*/
int wasm_failed(wasmtime_error_t *error, const char *what);

/* wasm_library.c */

/* <psm_cache_dir>/wasm/<db>.<name>.<version>, names encoded, fits in this */
#define WASM_PATH_LENGTH (2 * FN_REFLEN)
/* The library's file in the cache; non-zero with an error if too long */
int wasm_library_path(const struct st_mysql_psm_using *library, char *path);
/* If two such paths are of one library, of whatever versions */
my_bool wasm_same_library(const char *a, const char *b);
/* If two looks at a name in the cache found the same file */
my_bool wasm_same_file(const struct stat *a, const struct stat *b);
/*
  The compiled component in the file at path, which is made again if it is
  missing or no file of this Wasmtime; file is set to what fstat() would say
  of it, or of one older, and path to its name if the library is of another
  version by now. NULL after an error.
*/
wasmtime_component_t *wasm_library_open(MYSQL_THD thd,
                                        const struct st_mysql_psm_using *library,
                                        char *path, struct stat *file);

/* load_library() of the descriptor */
int wasm_load_library(MYSQL_THD thd, enum enum_psm_library_op op,
                      const struct st_mysql_psm_library *library);
/*
  A component in the binary or the text format, compiled, with no imports
  but WASI's; NULL after an error
*/
wasmtime_component_t *wasm_compile_binary(const uint8_t *bytes,
                                          size_t length);
wasmtime_component_t *wasm_compile_text(const char *text, size_t length);

/* wasm_bind.c */

/* What a value is in SQL, by its type's name */
enum wasm_sql
{
  WASM_SQL_INTEGER, WASM_SQL_REAL, WASM_SQL_TEXT, WASM_SQL_BYTES,
  WASM_SQL_ANY                  /* a table's column: only the server knows */
};

/* A parameter, a result or a table's column, on both sides */
struct wasm_slot
{
  int idx;                      /* in the context, -1 for the result */
  enum wasm_sql sql;
  my_bool is_unsigned, is_tinyint;
  uint8_t kind;                 /* WASMTIME_COMPONENT_xxx, inside an option */
  my_bool option;
  char *name;                   /* for messages, and a column's title */
};

/* How a routine's declaration and the function of the component meet */
struct wasm_signature
{
  struct wasm_slot *args, *results;
  int arg_count, result_count;
  my_bool returns;              /* the function has a result at all */
  my_bool fallible;             /* result<..., string> around it */
  my_bool tuple;                /* the results are in a tuple */
  my_bool table;                /* list<record>, results are its fields */
};

/*
  The type of an exported function, for the caller to delete; NULL if there
  is none, with other set if the export is something else
*/
wasmtime_component_func_type_t *
wasm_export(const wasmtime_component_type_t *type, const char *name,
            size_t name_length, int *other);
/*
  The name of the only function a component exports, for the caller to
  free(); NULL after an error, which is also for none and more than one
*/
char *wasm_only_function(const wasmtime_component_type_t *type);
/* Non-zero after an error, which names the export and what doesn't fit */
int wasm_bind(const wasmtime_component_func_type_t *type, const char *name,
              const struct st_mysql_psm_param *params, int param_count,
              struct wasm_signature *to);
void wasm_signature_free(struct wasm_signature *signature);

/* wasm_values.c: non-zero after an error */

/*
  The most bytes of one binary value, each way: Wasmtime counts 40 bytes or
  more for each in a list<u8>, and refuses a call with over 128 MB of them.
  That is 3.3 MB in version 48 and 2.8 MB in 52. This is less than both, so
  that a routine does not depend on which it is.
*/
#define WASM_MAX_BYTES (5 * 512 * 1024)

/* args has room for arg_count, zeroed; the caller deletes them, always */
int wasm_to_args(MYSQL_PSM_CONTEXT context,
                 const struct wasm_signature *signature,
                 wasmtime_component_val_t *args);
int wasm_from_result(MYSQL_PSM_CONTEXT context,
                     const struct wasm_signature *signature,
                     const wasmtime_component_val_t *result);

#endif
