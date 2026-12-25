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
  The plugin Wasm: routines which are functions of a component of
  WebAssembly, run by Wasmtime. They only run fenced: in the server the
  plugin does nothing but say so.
*/

#include "wasm_udf.h"
#include <mysql/service_psm_fence.h>
#include <my_sys.h>
#include <mysqld_error.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

wasm_engine_t *wasm_engine;


int wasm_report(const char *format, ...)
{
  char text[MYSQL_ERRMSG_SIZE];
  va_list args;
  va_start(args, format);
  vsnprintf(text, sizeof(text), format, args);
  va_end(args);
  my_printf_error(ER_ERROR_WHEN_EXECUTING_COMMAND, "Wasm: %s", MYF(0), text);
  return 1;
}


/*
  The message of a trap has the stack of the wasm code before it, a line
  for each call: the session gets the trap alone, and the error log all.
  Other messages are put on one line.
*/
int wasm_failed(wasmtime_error_t *error, const char *what)
{
  static const char trap[]= "wasm trap: ";
  wasm_name_t message;
  char text[MYSQL_ERRMSG_SIZE];
  size_t pos= 0, i, start= 0;

  if (!error)
    return 0;
  wasmtime_error_message(error, &message);
  wasmtime_error_delete(error);
  for (i= 0; i + sizeof(trap) - 1 <= message.size; i++)
    if (!memcmp(message.data + i, trap, sizeof(trap) - 1))
      start= i;
  if (start)
    my_printf_error(ER_ERROR_WHEN_EXECUTING_COMMAND, "Wasm: %s: %.*s",
                    MYF(ME_ERROR_LOG_ONLY | ME_NOTE), what,
                    (int) message.size, message.data);
  for (i= start; i < message.size && pos + 1 < sizeof(text); i++)
  {
    char c= message.data[i];
    if (c == '\n' || c == ' ')
    {
      if (pos && text[pos - 1] != ' ')
        text[pos++]= ' ';
    }
    else
      text[pos++]= c;
  }
  while (pos && text[pos - 1] == ' ')
    pos--;
  text[pos]= 0;
  wasm_name_delete(&message);
  return wasm_report("%s: %s", what, text);
}


static int wasm_find(MYSQL_THD thd __attribute__((unused)),
                     MYSQL_PSM_ROUTINE *handle __attribute__((unused)),
                     const char *name __attribute__((unused)),
                     size_t name_length __attribute__((unused)),
                     const struct st_mysql_psm_param *params
                       __attribute__((unused)),
                     int param_count __attribute__((unused)),
                     const struct st_mysql_psm_using *libs
                       __attribute__((unused)),
                     int lib_count __attribute__((unused)))
{
  return wasm_report("not implemented");
}


static int wasm_release(MYSQL_THD thd __attribute__((unused)),
                        MYSQL_PSM_ROUTINE routine __attribute__((unused)))
{
  return 0;
}


static int wasm_execute(MYSQL_PSM_ROUTINE routine __attribute__((unused)),
                        MYSQL_PSM_CONTEXT context __attribute__((unused)))
{
  return wasm_report("not implemented");
}


static int wasm_plugin_init(void *arg __attribute__((unused)))
{
  if (psm_in_fence())
    wasm_engine= wasm_engine_new();
  return 0;
}


static int wasm_plugin_deinit(void *arg __attribute__((unused)))
{
  if (wasm_engine)
    wasm_engine_delete(wasm_engine);
  wasm_engine= NULL;
  return 0;
}


static struct st_mysql_psmlanguage wasm_descriptor=
{
  MariaDB_PSM_INTERFACE_VERSION,
  NULL,
  PSM_FLAGS_FENCE_SUPPORTED | PSM_FLAGS_FENCE_REQUIRED,
  wasm_find,
  NULL,
  wasm_load_library,
  wasm_release,
  wasm_execute,
  NULL,
  NULL
};


maria_declare_plugin(psm_wasm)
{
  MariaDB_PSM_PLUGIN,
  &wasm_descriptor,
  "Wasm",
  "Antony T Curtis",
  "WebAssembly External Language, on Wasmtime",
  PLUGIN_LICENSE_GPL,
  wasm_plugin_init,
  wasm_plugin_deinit,
  0x0001,
  NULL,
  NULL,
  "0.1",
  MariaDB_PLUGIN_MATURITY_EXPERIMENTAL
}
maria_declare_plugin_end;
