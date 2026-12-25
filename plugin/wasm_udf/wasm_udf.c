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
#include <stdlib.h>
#include <string.h>

wasm_engine_t *wasm_engine;

/*
  A component which a session uses, and the instance which has its data. Both
  stay from one statement to the next. The handles of a statement can use one
  which the session has replaced meanwhile.
*/
struct wasm_library
{
  struct wasm_library *next;
  char *path;                   /* its file in the cache */
  struct stat file;             /* as it was when it was opened */
  int refs;                     /* the handles which use it */
  my_bool forgotten;            /* not in the session's list any more */
  wasmtime_component_t *component;
  wasmtime_store_t *store;      /* of the instance, NULL if there is none */
  wasmtime_component_instance_t instance;
};

struct wasm_session
{
  struct wasm_library *libraries;
};

/* The handle of find() */
struct wasm_routine
{
  struct wasm_library *library;
  char *name;
  wasmtime_component_export_index_t *export;
  struct wasm_signature signature;
};

static MYSQL_THDVAR_OPAQUE(session, struct wasm_session);

static struct st_mysql_sys_var *wasm_variables[]=
{
  MYSQL_SYSVAR(session),
  NULL
};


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


/*
  The linker with WASI, for every store; NULL after an error. It is made at
  the first call.
*/
static wasmtime_component_linker_t *the_linker(void)
{
  static wasmtime_component_linker_t *linker;
  if (!linker)
  {
    linker= wasmtime_component_linker_new(wasm_engine);
    if (wasm_failed(wasmtime_component_linker_add_wasip2(linker), "WASI"))
    {
      wasmtime_component_linker_delete(linker);
      linker= NULL;
    }
  }
  return linker;
}


static void drop_instance(struct wasm_library *library)
{
  if (library->store)
    wasmtime_store_delete(library->store);
  library->store= NULL;
}


/* An instance for the next call; non-zero after an error */
static int make_instance(struct wasm_library *library)
{
  wasmtime_component_linker_t *linker;
  wasmtime_context_t *context;

  if (library->store)
    return 0;
  if (!(linker= the_linker()))
    return 1;
  library->store= wasmtime_store_new(wasm_engine, NULL, NULL);
  context= wasmtime_store_context(library->store);
  if (wasm_failed(wasmtime_context_set_wasi(context, wasi_config_new()),
                  "WASI") ||
      wasm_failed(wasmtime_component_linker_instantiate(linker, context,
                                                        library->component,
                                                        &library->instance),
                  "start"))
  {
    drop_instance(library);
    return 1;
  }
  return 0;
}


static void free_library(struct wasm_library *library)
{
  drop_instance(library);
  wasmtime_component_delete(library->component);
  free(library->path);
  free(library);
}


/* Not the session's current one of its path any more; the handles go on */
static void forget_library(struct wasm_session *session,
                           struct wasm_library *library)
{
  struct wasm_library **at= &session->libraries;
  while (*at != library)
    at= &(*at)->next;
  *at= library->next;
  library->forgotten= 1;
  if (!library->refs)
    free_library(library);
}


static void release_library(struct wasm_library *library)
{
  if (!--library->refs && library->forgotten)
    free_library(library);
}


static struct wasm_session *session_of(MYSQL_THD thd)
{
  struct wasm_session *session= THDVAR(thd, session);
  if (!session)
  {
    if (!(session= calloc(1, sizeof(*session))))
      wasm_report("out of memory");
    THDVAR(thd, session)= session;
  }
  return session;
}


static my_bool same_file(const struct stat *a, const struct stat *b)
{
  return a->st_dev == b->st_dev && a->st_ino == b->st_ino &&
         a->st_size == b->st_size && a->st_mtim.tv_sec == b->st_mtim.tv_sec &&
         a->st_mtim.tv_nsec == b->st_mtim.tv_nsec;
}


/*
  A library as it is now. One that was replaced since the session last used
  it is opened again, and its data is lost with the old instance.
*/
static struct wasm_library *open_library(MYSQL_THD thd,
                                         const struct st_mysql_psm_using *use)
{
  struct wasm_session *session= session_of(thd);
  struct wasm_library *library;
  char path[WASM_PATH_LENGTH];
  struct stat file;

  if (!session || wasm_library_path(use, path))
    return NULL;
  for (library= session->libraries; library; library= library->next)
    if (!strcmp(library->path, path))
    {
      if (!stat(path, &file) && same_file(&file, &library->file))
        return library;
      forget_library(session, library);
      break;
    }
  if (!(library= calloc(1, sizeof(*library))) ||
      !(library->path= strdup(path)))
  {
    free(library);
    wasm_report("out of memory");
    return NULL;
  }
  if (!(library->component= wasm_library_open(thd, use, path,
                                              &library->file)))
  {
    free(library->path);
    free(library);
    return NULL;
  }
  library->next= session->libraries;
  session->libraries= library;
  return library;
}


/*
  The library whose function name is, in the order of USING; NULL after an
  error. type is set to the function's.
*/
static struct wasm_library *
find_export(MYSQL_THD thd, const char *name, size_t name_length,
            const struct st_mysql_psm_using *libs, int lib_count,
            wasmtime_component_func_type_t **type)
{
  struct wasm_library *found= NULL;
  const char *export= name + name_length;
  size_t alias_length= 0, length;
  my_bool dot;
  int i, other= 0, known= 0;

  *type= NULL;
  while (export > name && export[-1] != '.')
    export--;
  dot= export > name;
  if (dot)
    alias_length= (size_t) (export - name) - 1;
  length= name_length - (size_t) (export - name);
  for (i= 0; i < lib_count; i++)
  {
    wasmtime_component_type_t *component;
    wasmtime_component_func_type_t *func;
    struct wasm_library *library;
    int is_other;

    if (dot && (libs[i].alias_length != alias_length ||
                memcmp(libs[i].alias, name, alias_length)))
      continue;
    known= 1;
    if (!(library= open_library(thd, libs + i)))
      break;
    component= wasmtime_component_type(library->component);
    func= wasm_export(component, export, length, &is_other);
    wasmtime_component_type_delete(component);
    other|= is_other;
    if (!func)
      continue;
    if (found)
    {
      wasmtime_component_func_type_delete(func);
      wasm_report("%.*s is in more than one library of USING: name the "
                  "library, as in library.%.*s", (int) length, export,
                  (int) length, export);
      break;
    }
    /* Opening the next one can not free it */
    library->refs++;
    found= library;
    *type= func;
  }
  if (i < lib_count)
  {
    if (found)
    {
      wasmtime_component_func_type_delete(*type);
      release_library(found);
    }
    return NULL;
  }
  if (found)
    return found;
  if (!lib_count)
    wasm_report("%.*s needs a library: USING (library)", (int) name_length,
                name);
  else if (!known)
    wasm_report("no library of USING is called %.*s", (int) alias_length,
                name);
  else if (other)
    wasm_report("%.*s is not a function", (int) length, export);
  else
    wasm_report("no library of USING exports a function %.*s", (int) length,
                export);
  return NULL;
}


static int wasm_release(MYSQL_THD thd __attribute__((unused)),
                        MYSQL_PSM_ROUTINE handle)
{
  struct wasm_routine *routine= (struct wasm_routine *) handle;
  if (routine->export)
    wasmtime_component_export_index_delete(routine->export);
  release_library(routine->library);
  wasm_signature_free(&routine->signature);
  free(routine->name);
  free(routine);
  return 0;
}


static int wasm_find(MYSQL_THD thd, MYSQL_PSM_ROUTINE *handle,
                     const char *name, size_t name_length,
                     const struct st_mysql_psm_param *params, int param_count,
                     const struct st_mysql_psm_using *libs, int lib_count)
{
  struct wasm_routine *routine;
  struct wasm_library *library;
  wasmtime_component_func_type_t *type;
  const char *export;
  int failed;

  if (!(library= find_export(thd, name, name_length, libs, lib_count, &type)))
    return 1;
  if (!(routine= calloc(1, sizeof(*routine))) ||
      !(routine->name= strndup(name, name_length)))
  {
    wasmtime_component_func_type_delete(type);
    release_library(library);
    free(routine);
    return wasm_report("out of memory");
  }
  routine->library= library;
  export= strrchr(routine->name, '.');
  export= export ? export + 1 : routine->name;
  failed= wasm_bind(type, export, params, param_count, &routine->signature);
  wasmtime_component_func_type_delete(type);
  if (!failed &&
      !(routine->export=
        wasmtime_component_get_export_index(library->component, NULL, export,
                                            strlen(export))))
    failed= wasm_report("no function %s", export);
  if (failed)
    wasm_release(thd, (MYSQL_PSM_ROUTINE) routine);
  else
    *handle= (MYSQL_PSM_ROUTINE) routine;
  return failed;
}


/* Calls it; result is to be deleted if this returns 0 */
static int call(struct wasm_routine *routine,
                const wasmtime_component_val_t *args,
                wasmtime_component_val_t *result)
{
  struct wasm_library *library= routine->library;
  wasmtime_context_t *context;
  wasmtime_component_func_t func;

  if (make_instance(library))
    return 1;
  context= wasmtime_store_context(library->store);
  if (!wasmtime_component_instance_get_func(&library->instance, context,
                                            routine->export, &func))
    return wasm_report("no function %s", routine->name);
  if (wasm_failed(wasmtime_component_func_call(&func, context, args,
                    (size_t) routine->signature.arg_count, result,
                    routine->signature.returns ? 1 : 0), "trap"))
  {
    /* It refuses every other call from now on */
    drop_instance(library);
    return 1;
  }
  return 0;
}


static int wasm_execute(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context)
{
  struct wasm_routine *routine= (struct wasm_routine *) handle;
  wasmtime_component_val_t *args, result;
  int i, failed;

  if (!context->no_sql)
    return wasm_report("a routine must be declared NO SQL");
  if (!(args= calloc((size_t) routine->signature.arg_count + 1,
                     sizeof(*args))))
    return wasm_report("out of memory");
  /* Wasmtime frees what a result has before it sets it */
  memset(&result, 0, sizeof(result));
  if (!(failed= wasm_to_args(context, &routine->signature, args)) &&
      !(failed= call(routine, args, &result)))
  {
    failed= wasm_from_result(context, &routine->signature, &result);
    wasmtime_component_val_delete(&result);
  }
  for (i= 0; i < routine->signature.arg_count; i++)
    wasmtime_component_val_delete(args + i);
  free(args);
  return failed;
}


static void wasm_close_session(MYSQL_THD thd)
{
  struct wasm_session *session= THDVAR(thd, session);
  if (!session)
    return;
  THDVAR(thd, session)= NULL;
  while (session->libraries)
    forget_library(session, session->libraries);
  free(session);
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
  wasm_close_session,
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
  wasm_variables,
  "0.1",
  MariaDB_PLUGIN_MATURITY_EXPERIMENTAL
}
maria_declare_plugin_end;
