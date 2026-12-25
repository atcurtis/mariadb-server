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
/*
  0 if there is no error. Else 1, with the error set in the session as what
  and Wasmtime's message, and the error freed.
*/
int wasm_failed(wasmtime_error_t *error, const char *what);

/* wasm_library.c */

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

#endif
