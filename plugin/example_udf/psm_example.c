/*
Copyright (c) 2007-2012 Antony T Curtis
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are
met:

    * Redistributions of source code must retain the above copyright
notice, this list of conditions and the following disclaimer.

    * Neither the name of External Language Stored Procedures for
MySQL nor the names of its contributors may be used to endorse or
promote products derived from this software without specific prior
written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
"AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
*/

#include <my_global.h>
#include <my_sys.h>
#include <my_atomic.h>
#include <m_string.h>
#include <mysql.h>
#include <mysql/plugin_psm.h>
#include <mysqld_error.h>
#ifndef _WIN32
#include <time.h>
#endif
#ifdef _WIN32
#include <process.h>              /* _getpid() */
#else
#include <unistd.h>               /* getpid() */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>               /* kill() */
#include <sys/resource.h>         /* setrlimit() */
#endif
#include <stdlib.h>               /* abort() */

typedef int (*dispatch_ptr)(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);

struct st_mysql_psmroutine
{
  dispatch_ptr dispatch;
  char answer[64];
  /* Code after AS, see simple_psm_compile() */
  char *code, *names, *returns;
  size_t code_length;
  /* The parameters find() was given, as "name type, ... -> type" */
  char *signature;
  int name_count;
  int runs;                     /* of the handle, for code which says "runs" */
  /* What psm_library() said, for "libraries" and "library:", see below */
  char *libraries;
};

static char *ultimate_answer;

static MYSQL_THDVAR_ULONG(call_count,
  PLUGIN_VAR_RQCMDARG,
  "Count of executions",
  NULL, NULL, 0L, 0L, ~0L, 0);

struct st_session
{
  long long visits;
};

static MYSQL_THDVAR_OPAQUE(session, struct st_session);

static long number_of_finds= 0; /* for SHOW STATUS, see below */
static int32 open_sessions= 0;


static int test_func_1(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_answer(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_echo(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_fail_silently(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_no_result(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_types(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_more_types(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_numbers(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_misuse(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_param_types(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_half(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_visits(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_command(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_value(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_series(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_fail_after(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_endless(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_text_rows(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_named(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_unsigned(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_inline(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_signal(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_tz(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_untz(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_name(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_connection(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_status(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_cache_dir(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_library_dir(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_libraries(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_library_log(MYSQL_PSM_ROUTINE handle,
                            MYSQL_PSM_CONTEXT context);
static int test_loaded_version(MYSQL_PSM_ROUTINE handle,
                               MYSQL_PSM_CONTEXT context);
static int test_bytes(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_utf8mb4(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_signature(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_in_fence(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_raise(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_warn(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_pid(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_calls(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_crash(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_hang(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_wait_kill(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_stall(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_watch_stdin(MYSQL_PSM_ROUTINE handle,
                            MYSQL_PSM_CONTEXT context);
static int test_read_stdin(MYSQL_PSM_ROUTINE handle,
                           MYSQL_PSM_CONTEXT context);
static int test_open_file(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_probe(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);

static const struct
{
  const char *name;
  dispatch_ptr dispatch;
} routines[]=
{
  {"compute", test_func_1},
  {"answer", test_answer},
  {"echo", test_echo},
  {"fail_silently", test_fail_silently},
  {"no_result", test_no_result},
  {"types", test_types},
  {"more_types", test_more_types},
  {"numbers", test_numbers},
  {"misuse", test_misuse},
  {"param_types", test_param_types},
  {"half", test_half},
  {"command", test_command},
  {"value", test_value},
  {"series", test_series},
  {"fail_after", test_fail_after},
  {"endless", test_endless},
  {"text_rows", test_text_rows},
  {"named", test_named},
  {"unsigned", test_unsigned},
  {"signal", test_signal},
  {"tz", test_tz},
  {"untz", test_untz},
  {"name", test_name},
  {"connection", test_connection},
  {"status", test_status},
  {"cache_dir", test_cache_dir},
  {"library_dir", test_library_dir},
  {"library_log", test_library_log},
  {"loaded_version", test_loaded_version},
  {"bytes", test_bytes},
  {"utf8mb4", test_utf8mb4},
  {"signature", test_signature},
  {"in_fence", test_in_fence},
  {"raise", test_raise},
  {"warn", test_warn},
  {"pid", test_pid},
  {"calls", test_calls},
  {"crash", test_crash},
  {"hang", test_hang},
  {"wait_kill", test_wait_kill},
  {"stall", test_stall},
  {"watch_stdin", test_watch_stdin},
  {"read_stdin", test_read_stdin},
  {"open_file", test_open_file},
  {"probe", test_probe}
};


/*
  Initialize the PSM plugin at server start or plugin installation.

  SYNOPSIS
    simple_psm_plugin_init()

  DESCRIPTION
    Does nothing, unless in a fence process deep_thought_response is
    "no fence": then it fails, for the tests of a process which doesn't
    start.

  RETURN VALUE
    0                    success
    1                    failure
*/

static int simple_psm_plugin_init(void *arg __attribute__((unused)))
{
  if (psm_in_fence() && ultimate_answer &&
      !strcmp(ultimate_answer, "no fence"))
  {
    my_printf_error(ER_CANT_INITIALIZE_UDF,
                    "Deep_Thought: no answer in a fence process", MYF(0));
    return 1;
  }
  return(0);
}


/*
  Terminate the PSM plugin at server shutdown or plugin deinstallation.

  SYNOPSIS
    simple_psm_plugin_deinit()
    Does nothing.

  RETURN VALUE
    0                    success
    1                    failure (cannot happen)

*/

static int simple_psm_plugin_deinit(void *arg __attribute__((unused)))
{
  return(0);
}


/* "name type, ... -> type" of the parameters, malloc()ed */
static char *make_signature(const struct st_mysql_psm_param *params,
                            int param_count)
{
  size_t length= 1;
  char *text, *to;
  int i;
  for (i= 0; i < param_count; i++)
    length+= params[i].name_length + params[i].type_length + 6;
  if (!(text= to= (char *) malloc(length)))
    return NULL;
  for (i= 0; i < param_count; i++)
  {
    if (params[i].mode == MYSQL_PSM_PARAM_RETURN)
      to+= sprintf(to, " -> %.*s", (int) params[i].type_length,
                   params[i].type);
    else
      to+= sprintf(to, "%s%.*s %.*s", i ? ", " : "",
                   (int) params[i].name_length, params[i].name,
                   (int) params[i].type_length, params[i].type);
  }
  *to= 0;
  return text;
}


/*
  What psm_library() says of a library, appended to to (size room):
  "db.name:AS:<code>", "db.name:EXTERNAL:<path>" or "db.name:missing".
  Returns the length added, -1 after an error of psm_library().
*/
static int describe_library(MYSQL_THD thd, const char *db, size_t db_length,
                            const char *name, size_t name_length,
                            char *to, size_t room)
{
  struct st_mysql_psm_library library;
  int rc= psm_library(thd, db, db_length, name, name_length, &library);
  int length;
  if (rc < 0)
    return -1;
  if (rc)
    length= snprintf(to, room, "%.*s.%.*s:missing", (int) db_length, db,
                     (int) name_length, name);
  else
    length= snprintf(to, room, "%.*s.%.*s:%s:%.*s", (int) db_length, db,
                     (int) name_length, name,
                     library.external ? "EXTERNAL" : "AS",
                     (int) library.body_length, library.body);
  return length < 0 ? 0 : MY_MIN(length, (int) room - 1);
}


/*
  For "library_versions": the versions of USING, in order, joined by ", ".
  For "library_version:db.name": what psm_library() says is that one's, ""
  if it doesn't exist. NULL after an error.
*/
static char *describe_versions(MYSQL_THD thd, const char *what,
                               size_t what_length,
                               const struct st_mysql_psm_using *libs,
                               int lib_count)
{
  size_t length= 1;
  char *text, *to;
  int i;
  if (what_length > 16 && what[15] == ':')
  {
    struct st_mysql_psm_library library;
    const char *db= what + 16, *dot= memchr(db, '.', what_length - 16);
    int rc= dot ? psm_library(thd, db, dot - db, dot + 1,
                              what + what_length - dot - 1, &library) : -1;
    if (rc < 0 ||
        !(text= calloc(1, rc ? 1 : library.version_length + 1)))
      return NULL;
    if (!rc)
      memcpy(text, library.version, library.version_length);
    return text;
  }
  for (i= 0; i < lib_count; i++)
    length+= libs[i].version_length + 2;
  if (!(text= to= malloc(length)))
    return NULL;
  *to= 0;
  for (i= 0; i < lib_count; i++)
    to+= sprintf(to, "%s%.*s", i ? ", " : "", (int) libs[i].version_length,
                 libs[i].version);
  return text;
}


/*
  For "libraries": each library of USING, in order, as "alias=" and what
  describe_library() says, joined by ", ". For "library:db.name": what it
  says of that one, which needn't be in USING. NULL after an error.
*/
static char *describe_libraries(MYSQL_THD thd, const char *what,
                                size_t what_length,
                                const struct st_mysql_psm_using *libs,
                                int lib_count)
{
  size_t room= 4096, length= 0;
  char *text= malloc(room);
  int i, added;
  if (!text)
    return NULL;
  *text= 0;
  if (what_length > 8 && !memcmp(what, "library_", 8))
  {
    free(text);
    return describe_versions(thd, what, what_length, libs, lib_count);
  }
  if (what_length > 8 && !memcmp(what, "library:", 8))
  {
    const char *db= what + 8, *dot;
    if (!(dot= memchr(db, '.', what_length - 8)) ||
        describe_library(thd, db, dot - db, dot + 1,
                         what + what_length - dot - 1, text, room) < 0)
      goto err;
    return text;
  }
  for (i= 0; i < lib_count; i++)
  {
    added= snprintf(text + length, room - length, "%s%.*s=",
                    i ? ", " : "", (int) libs[i].alias_length, libs[i].alias);
    if (added > 0)
      length+= MY_MIN((size_t) added, room - length - 1);
    if ((added= describe_library(thd, libs[i].db, libs[i].db_length,
                                 libs[i].name, libs[i].name_length,
                                 text + length, room - length)) < 0)
      goto err;
    length+= added;
  }
  return text;
err:
  free(text);
  return NULL;
}


static int is_libraries(const char *name, size_t name_length)
{
  return (name_length == 9 && !memcmp(name, "libraries", 9)) ||
         (name_length > 8 && !memcmp(name, "library:", 8)) ||
         (name_length == 16 && !memcmp(name, "library_versions", 16)) ||
         (name_length > 16 && !memcmp(name, "library_version:", 16));
}


static int simple_psm_find(MYSQL_THD thd,
                           MYSQL_PSM_ROUTINE *handle,
                           const char *name, size_t name_length,
                           const struct st_mysql_psm_param *params,
                           int param_count,
                           const struct st_mysql_psm_using *libs,
                           int lib_count)
{
  dispatch_ptr dispatch= NULL;
  size_t i;
  number_of_finds++;

  if (is_libraries(name, name_length))
  {
    if (!(*handle= (MYSQL_PSM_ROUTINE) calloc(1, sizeof(**handle))))
      return -1;
    (*handle)->dispatch= test_libraries;
    if (!((*handle)->libraries= describe_libraries(thd, name, name_length,
                                                   libs, lib_count)))
    {
      free(*handle);
      *handle= NULL;
      return -1;
    }
    return 0;
  }

  for (i= 0; i < array_elements(routines); i++)
  {
    if (name_length == strlen(routines[i].name) &&
        !strncasecmp(name, routines[i].name, name_length))
      dispatch= routines[i].dispatch;
  }

  if (dispatch)
  {
    if (!(*handle= (MYSQL_PSM_ROUTINE) calloc(1, sizeof(**handle))))
      return -1;
    snprintf((*handle)->answer, sizeof((*handle)->answer), "%s",
             ultimate_answer ? ultimate_answer : "");
	(*handle)->dispatch= dispatch;
    if (!((*handle)->signature= make_signature(params, param_count)))
    {
      free(*handle);
      *handle= NULL;
      return -1;
    }
    return 0;
  }
  return -1;
}


static int simple_psm_execute(MYSQL_PSM_ROUTINE handle,
                              MYSQL_PSM_CONTEXT context)
{
  int result;
  THDVAR(context->thd, call_count)++;

  result= handle->dispatch(handle, context);

  return result;
}


/* Until the statement is killed, at most 30 seconds */
static void wait_for_kill(MYSQL_THD thd)
{
  int waited;
  for (waited= 0; thd_kill_level(thd) == THD_IS_NOT_KILLED && waited < 3000;
       waited++)
  {
    /* 10 ms; no service gives a plugin my_sleep() */
#ifdef _WIN32
    Sleep(10);
#else
    struct timespec pause= { 0, 10000000 };
    nanosleep(&pause, NULL);
#endif
  }
}


/* Code which says "release waits for KILL" waits so when it is released */
static int simple_psm_release(MYSQL_THD thd, MYSQL_PSM_ROUTINE handle)
{
  int i;
  for (i= 0; handle->code && i + 22 <= (int) handle->code_length; i++)
  {
    if (!memcmp(handle->code + i, "release waits for KILL", 22))
    {
      wait_for_kill(thd);
      break;
    }
  }
  free(handle->code);
  free(handle->names);
  free(handle->returns);
  free(handle->signature);
  free(handle->libraries);
  free(handle);
  return 0;
}


/*
  Code in CREATE, for the tests: any text compiles, unless it has "error" in
  it. The routine returns the text, then " (name=value, ...)" for its
  arguments and " -> type" for the type of the result. A procedure does
  nothing. Code which says "wait for KILL" waits until the statement is
  killed, at most 30 seconds, and fails without an error of its own.
*/
static int simple_psm_compile(MYSQL_THD thd,
                              MYSQL_PSM_ROUTINE *handle,
                              const char *body, size_t body_length,
                              const struct st_mysql_psm_param *params,
                              int param_count,
                              const struct st_mysql_psm_using *libs,
                              int lib_count)
{
  MYSQL_PSM_ROUTINE routine;
  size_t names_length= 0;
  int i;
  char *to;
  number_of_finds++;

  for (i= 0; i + 13 <= (int) body_length; i++)
  {
    if (!memcmp(body + i, "wait for KILL", 13))
    {
      wait_for_kill(thd);
      return -1;
    }
  }
  for (i= 0; i + 5 <= (int) body_length; i++)
  {
    if (!memcmp(body + i, "error", 5))
    {
      my_printf_error(ER_CANT_INITIALIZE_UDF,
                      "Deep_Thought: an error in '%.*s'", MYF(0),
                      (int) body_length, body);
      return -1;
    }
  }

  if (!(routine= (MYSQL_PSM_ROUTINE) calloc(1, sizeof(*routine))))
    return -1;
  routine->dispatch= test_inline;
  /* Code which is "libraries" is as EXTERNAL NAME 'libraries' */
  if (is_libraries(body, body_length))
  {
    routine->dispatch= test_libraries;
    if (!(routine->libraries= describe_libraries(thd, body, body_length,
                                                 libs, lib_count)))
      goto err;
  }
  for (i= 0; i < param_count; i++)
    names_length+= params[i].name_length + 1;
  if (!(routine->code= malloc(body_length + 1)) ||
      !(routine->names= malloc(names_length + 1)))
    goto err;
  memcpy(routine->code, body, body_length);
  routine->code_length= body_length;
  for (to= routine->names, i= 0; i < param_count; i++)
  {
    if (params[i].mode == MYSQL_PSM_PARAM_RETURN)
    {
      if (!(routine->returns= malloc(params[i].type_length + 1)))
        goto err;
      memcpy(routine->returns, params[i].type, params[i].type_length);
      routine->returns[params[i].type_length]= 0;
      continue;
    }
    memcpy(to, params[i].name, params[i].name_length);
    to+= params[i].name_length;
    *to++= 0;
    routine->name_count++;
  }
  *handle= routine;
  return 0;

err:
  simple_psm_release(thd, routine);
  return -1;
}


/* Deep_Session has one routine more */
static int session_psm_find(MYSQL_THD thd, MYSQL_PSM_ROUTINE *handle,
                            const char *name, size_t name_length,
                            const struct st_mysql_psm_param *params __attribute__((unused)),
                            int param_count __attribute__((unused)),
                            const struct st_mysql_psm_using *libs,
                            int lib_count)
{
  if (name_length != 6 || strncasecmp(name, "visits", 6))
    return simple_psm_find(thd, handle, name, name_length, params,
                           param_count, libs, lib_count);
  if (!(*handle= (MYSQL_PSM_ROUTINE) calloc(1, sizeof(**handle))))
    return -1;
  (*handle)->dispatch= test_visits;
  return 0;
}


static int session_psm_execute(MYSQL_PSM_ROUTINE handle,
                               MYSQL_PSM_CONTEXT context)
{
  return handle->dispatch(handle, context);
}


static void session_psm_close(MYSQL_THD thd)
{
  struct st_session *session= THDVAR(thd, session);
  if (session)
  {
    THDVAR(thd, session)= NULL;
    free(session);
    my_atomic_add32(&open_sessions, -1);
  }
}


static int test_func_1(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context)
{
  if (context->cb->row_field(context, 
                             "Answer to Life, the Universe and Everything",
                             MYSQL_TYPE_STRING, 64, 0))
    goto err;

  if (context->cb->row_prepare(context))
    goto err;

  if (context->cb->store_string(context, -1, handle->answer, 
                                strlen(handle->answer), NULL) ||
      context->cb->row_send(context) ||
      context->cb->row_send_eof(context))
    goto err;

  return 0;
err:
  return -1;
}


/* The same answer as a function result */
static int test_answer(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context)
{
  return context->cb->store_string(context, -1, handle->answer,
                                   strlen(handle->answer), NULL);
}


/* Copy the first parameter to the second one, or to the function result */
static int test_echo(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                     MYSQL_PSM_CONTEXT context)
{
  int to= context->arg_count > 1 ? 1 : -1;
  const struct charset_info_st *cs;
  const char *str;
  size_t length;

  switch (context->cb->val_null(context, 0)) {
  case 0:
    break;
  case 1:
    return context->cb->store_null(context, to);
  default:
    return -1;
  }

  if (!(str= context->cb->val_string(context, 0, &length, &cs)))
    return -1;
  return context->cb->store_string(context, to, str, length, cs);
}


/* Break the rules: fail without setting an error */
static int test_fail_silently(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                              MYSQL_PSM_CONTEXT context __attribute__((unused)))
{
  return 1;
}


/* Succeed without storing a result */
static int test_no_result(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                          MYSQL_PSM_CONTEXT context __attribute__((unused)))
{
  return 0;
}


/* Two result sets: all column types with a row of NULLs, then an empty one */
static int test_types(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                      MYSQL_PSM_CONTEXT context)
{
  const struct st_mysql_psmcallbacks *cb= context->cb;
  MYSQL_TIME ltime;
  int i;

  memset(&ltime, 0, sizeof(ltime));
  ltime.year= 1979;
  ltime.month= 10;
  ltime.day= 12;
  ltime.hour= 13;
  ltime.minute= 14;
  ltime.second= 15;
  ltime.second_part= 678901;
  ltime.time_type= MYSQL_TIMESTAMP_DATETIME;

  if (cb->row_field(context, "s", MYSQL_TYPE_STRING, 10, 0) ||
      cb->row_field(context, "i", MYSQL_TYPE_LONG, 11, 0) ||
      cb->row_field(context, "ll", MYSQL_TYPE_LONGLONG, 20, 0) ||
      cb->row_field(context, "d", MYSQL_TYPE_DOUBLE, 22, 0) ||
      cb->row_field(context, "dec", MYSQL_TYPE_NEWDECIMAL, 10, 2) ||
      cb->row_field(context, "dt", MYSQL_TYPE_DATETIME, 0, 6) ||
      cb->row_field(context, "dd", MYSQL_TYPE_DATE, 0, 0) ||
      cb->row_field(context, "b", MYSQL_TYPE_BLOB, 0, 0) ||
      cb->row_field(context, "txt", MYSQL_TYPE_STRING, 0, 0))
    return -1;

  if (cb->row_prepare(context) ||
      cb->store_string(context, -1, "gr\xC3\xBC\xF0\x9F\x90\xAC", 8, NULL) ||
      cb->store_integer(context, -1, -42, 0) ||
      cb->store_integer(context, -1, 9223372036854775807LL, 0) ||
      cb->store_double(context, -1, 4.2, -1) ||
      cb->store_string(context, -1, "42.42", 5, NULL) ||
      cb->store_time(context, -1, &ltime) ||
      cb->store_time(context, -1, &ltime) ||
      cb->store_string(context, -1, "bin", 3, NULL) ||
      cb->store_double(context, -1, 1.23456, 2) ||
      cb->row_send(context) ||
      cb->row_prepare(context))
    return -1;
  for (i= 0; i < 9; i++)
  {
    if (cb->store_null(context, -1))
      return -1;
  }
  return cb->row_send(context) ||
         cb->row_send_eof(context) ||
         cb->row_field(context, "empty", MYSQL_TYPE_LONG, 11, 0) ||
         cb->row_send_eof(context);
}


/*
  A result set of the column types beyond those of "types": YEAR, BIT,
  ENUM, SET and JSON, a row of values and a row of NULLs
*/
static int test_more_types(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                           MYSQL_PSM_CONTEXT context)
{
  const struct st_mysql_psmcallbacks *cb= context->cb;
  int i;

  if (cb->row_field(context, "y", MYSQL_TYPE_YEAR, 4, 0) ||
      cb->row_field(context, "bit", MYSQL_TYPE_BIT, 8, 0) ||
      cb->row_field(context, "e", MYSQL_TYPE_ENUM, 5, 0) ||
      cb->row_field(context, "st", MYSQL_TYPE_SET, 10, 0) ||
      cb->row_field(context, "j", MYSQL_TYPE_LONG_BLOB | MYSQL_PSM_JSON,
                    0, 0))
    return -1;
  if (cb->row_prepare(context) ||
      cb->store_integer(context, -1, 2026, 0) ||
      cb->store_integer(context, -1, 5, 1) ||
      cb->store_string(context, -1, "red", 3, NULL) ||
      cb->store_string(context, -1, "a,c", 3, NULL) ||
      cb->store_string(context, -1, "{\"k\": [1]}", 10, NULL) ||
      cb->row_send(context) ||
      cb->row_prepare(context))
    return -1;
  for (i= 0; i < 5; i++)
  {
    if (cb->store_null(context, -1))
      return -1;
  }
  return cb->row_send(context) || cb->row_send_eof(context);
}


/* Set the second parameter to the first one plus 1, with numeric callbacks */
static int test_numbers(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                        MYSQL_PSM_CONTEXT context)
{
  return context->cb->store_integer(context, 1,
                                    context->cb->val_integer(context, 0) + 1,
                                    0) ||
         context->cb->store_double(context, 2,
                                   context->cb->val_double(context, 0) + 1, -1);
}


/* Break a rule of the API, the parameter tells which one */
static int test_misuse(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                       MYSQL_PSM_CONTEXT context)
{
  const struct st_mysql_psmcallbacks *cb= context->cb;
  const struct charset_info_st *cs;
  size_t length;
  int rule= (int) cb->val_integer(context, 0);

  if (rule >= 10 && rule <= 16 &&
      (cb->row_field(context, "a", MYSQL_TYPE_LONG, 11, 0) ||
       cb->row_field(context, "b", MYSQL_TYPE_LONG, 11, 0) ||
       cb->row_prepare(context) ||
       cb->store_integer(context, -1, 1, 0)))
    return -1;

  switch (rule) {
  case 0:                                       /* no such parameter */
    return cb->store_integer(context, 1, 1, 0);
  case 1:
    return cb->val_null(context, 1) < 0;
  case 2:
    return cb->val_string(context, -2, &length, &cs) == NULL;
  case 3:                                       /* the error is ignored */
    cb->store_null(context, 99);
    return 0;
  case 4:                                       /* there is no result */
    return cb->store_null(context, -1);
  case 5:                                       /* no columns */
    return cb->row_prepare(context);
  case 6:
    return cb->row_send_eof(context);
  case 7:                                       /* no row */
    return cb->row_send(context);
  case 8:                                       /* bad column type */
    return cb->row_field(context, "a", MYSQL_TYPE_GEOMETRY, 0, 0);
  case 9:                                       /* only the columns */
    return cb->row_field(context, "a", MYSQL_TYPE_LONG, 11, 0);
  case 10:                                      /* a column is missing */
    return cb->row_send(context);
  case 11:                                      /* too many columns */
    return cb->store_null(context, -1) || cb->store_null(context, -1);
  case 12:                                      /* row not sent */
    return cb->row_send_eof(context);
  case 13:
    return cb->row_prepare(context);
  case 14:                                      /* columns after a row */
    return cb->store_null(context, -1) || cb->row_send(context) ||
           cb->row_field(context, "c", MYSQL_TYPE_LONG, 11, 0);
  case 15:                                      /* no eof */
    return cb->store_null(context, -1) || cb->row_send(context);
  case 16:                                      /* fails after a row */
    return cb->store_null(context, -1) || cb->row_send(context) || 1;
  case 17:                                      /* reads the result */
    return cb->val_null(context, -1) < 0;
  case 18:
    return cb->param_type(context, 1) < 0;
  }
  return 0;
}


/* A result set with the type of each parameter */
static int test_param_types(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                            MYSQL_PSM_CONTEXT context)
{
  const struct st_mysql_psmcallbacks *cb= context->cb;
  unsigned int i;

  if (cb->row_field(context, "type", MYSQL_TYPE_LONG, 11, 0))
    return -1;
  for (i= 0; i < context->arg_count; i++)
  {
    int type= cb->param_type(context, i);
    if (type < 0 || cb->row_prepare(context) ||
        cb->store_integer(context, -1, type, 0) || cb->row_send(context))
      return -1;
  }
  return cb->row_send_eof(context);
}


/* A parameter as a zero terminated string, cut to fit the buffer */
static int param_text(MYSQL_PSM_CONTEXT context, int idx,
                      char *buffer, size_t size)
{
  const struct charset_info_st *cs;
  size_t length;
  const char *str= context->cb->val_string(context, idx, &length, &cs);
  if (!str)
    return -1;
  if (length >= size)
    length= size - 1;
  memcpy(buffer, str, length);
  buffer[length]= 0;
  return 0;
}


/* SIGNAL from a routine: the SQLSTATE, the error number and the message */
static int test_signal(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                       MYSQL_PSM_CONTEXT context)
{
  char sqlstate[6], message[256];
  if (param_text(context, 0, sqlstate, sizeof(sqlstate)) ||
      param_text(context, 2, message, sizeof(message)))
    return -1;
  context->cb->set_error(context,
                         (unsigned int) context->cb->val_integer(context, 1),
                         sqlstate, message);
  return 1;
}


/* A DATETIME in the session's time zone to seconds since the epoch */
static int test_tz(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                   MYSQL_PSM_CONTEXT context)
{
  char text[32];
  MYSQL_TIME ltime;
  long long seconds;
  unsigned long microseconds;

  if (param_text(context, 0, text, sizeof(text)))
    return -1;
  memset(&ltime, 0, sizeof(ltime));
  if (sscanf(text, "%u-%u-%u %u:%u:%u", &ltime.year, &ltime.month,
             &ltime.day, &ltime.hour, &ltime.minute, &ltime.second) != 6)
    return context->cb->store_null(context, -1);
  ltime.time_type= MYSQL_TIMESTAMP_DATETIME;
  if (context->cb->time_to_seconds(context, &ltime, &seconds, &microseconds))
    return context->cb->store_null(context, -1);
  return context->cb->store_integer(context, -1, seconds, 0);
}


/* Seconds since the epoch to a DATETIME in the session's time zone */
static int test_untz(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                     MYSQL_PSM_CONTEXT context)
{
  MYSQL_TIME ltime;
  if (context->cb->seconds_to_time(context,
                                   context->cb->val_integer(context, 0), 0,
                                   &ltime))
    return context->cb->store_null(context, -1);
  return context->cb->store_time(context, -1, &ltime);
}


/* The routine's own name, db.name */
static int test_name(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                     MYSQL_PSM_CONTEXT context)
{
  return context->cb->store_string(context, -1, context->routine_name,
                                   strlen(context->routine_name), NULL);
}


/* The session's CONNECTION_ID() */
static int test_connection(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                           MYSQL_PSM_CONTEXT context)
{
  return context->cb->store_integer(context, -1,
                                    (long long) context->connection_id, 1);
}


/* The session's status flags, session_status() */
static int test_status(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                       MYSQL_PSM_CONTEXT context)
{
  return context->cb->store_integer(context, -1,
                                    context->cb->session_status(context), 1);
}


/* psm_cache_dir(): where a language keeps what it makes of its libraries */
static int test_cache_dir(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                          MYSQL_PSM_CONTEXT context)
{
  const char *dir= psm_cache_dir();
  return context->cb->store_string(context, -1, dir, strlen(dir), NULL);
}


/* psm_library_dir(): where the files of EXTERNAL NAME libraries are */
static int test_library_dir(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                            MYSQL_PSM_CONTEXT context)
{
  const char *dir= psm_library_dir();
  return context->cb->store_string(context, -1, dir, strlen(dir), NULL);
}


static int test_libraries(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context)
{
  return context->cb->store_string(context, -1, handle->libraries,
                                   strlen(handle->libraries), NULL);
}


/*
  Deep_Thought's libraries are only a list of the calls of load_library, as
  "<op> <db>.<name> <AS|EXTERNAL> <body>", which library_log() returns and
  empties. It is the process's, which the tests use from one session at a
  time. A library whose body is "fail" fails to load, one whose body is
  "warn" loads with a warning.
*/

static char library_log[4096];
static size_t library_log_length= 0;
/* The version load_library() was given last, for loaded_version() */
static char loaded_version[65];

/* Deep_Thought_fail_optimize: PSM_LIBRARY_OPTIMIZE fails, for the tests */
static my_bool fail_optimize= 0;

static int simple_psm_load_library(MYSQL_THD thd __attribute__((unused)),
                                   enum enum_psm_library_op op,
                                   const struct st_mysql_psm_library *library)
{
  static const char *ops[]= { "create", "optimize", "drop" };
  size_t room= sizeof(library_log) - library_log_length;
  int length;
  snprintf(loaded_version, sizeof(loaded_version), "%.*s",
           (int) library->version_length, library->version);
  if (op == PSM_LIBRARY_DROP)
    length= snprintf(library_log + library_log_length, room, "%s%s %.*s.%.*s",
                     library_log_length ? "; " : "", ops[op],
                     (int) library->db_length, library->db,
                     (int) library->name_length, library->name);
  else
    length= snprintf(library_log + library_log_length, room,
                     "%s%s %.*s.%.*s %s %.*s",
                     library_log_length ? "; " : "", ops[op],
                     (int) library->db_length, library->db,
                     (int) library->name_length, library->name,
                     library->external ? "EXTERNAL" : "AS",
                     (int) library->body_length, library->body);
  if (length > 0)
    library_log_length+= MY_MIN((size_t) length, room - 1);
  if (op == PSM_LIBRARY_DROP)
    return 0;
  if (op == PSM_LIBRARY_OPTIMIZE && fail_optimize)
  {
    my_printf_error(ER_CANT_INITIALIZE_UDF,
                    "Deep_Thought: library %.*s fails to load again", MYF(0),
                    (int) library->name_length, library->name);
    return 1;
  }
  if (library->body_length == 4 && !memcmp(library->body, "fail", 4))
  {
    my_printf_error(ER_CANT_INITIALIZE_UDF,
                    "Deep_Thought: library %.*s fails to load", MYF(0),
                    (int) library->name_length, library->name);
    return 1;
  }
  if (library->body_length == 4 && !memcmp(library->body, "warn", 4))
    my_printf_error(ER_UNKNOWN_ERROR,
                    "Deep_Thought: library %.*s has a warning",
                    MYF(ME_WARNING), (int) library->name_length,
                    library->name);
  return 0;
}


static int test_loaded_version(MYSQL_PSM_ROUTINE handle
                               __attribute__((unused)),
                               MYSQL_PSM_CONTEXT context)
{
  int rc= context->cb->store_string(context, -1, loaded_version,
                                    strlen(loaded_version), NULL);
  loaded_version[0]= 0;
  return rc;
}


/* The calls of load_library since the last call, see above */
static int test_library_log(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                            MYSQL_PSM_CONTEXT context)
{
  int rc= context->cb->store_string(context, -1, library_log,
                                    library_log_length, NULL);
  library_log_length= 0;
  return rc;
}


/* The bytes the hex digits of the first argument give, in cs */
static int store_hex(MYSQL_PSM_CONTEXT context,
                     const struct charset_info_st *cs)
{
  char hex[256], bytes[128];
  size_t i, length;

  if (param_text(context, 0, hex, sizeof(hex)))
    return -1;
  length= strlen(hex) / 2;
  for (i= 0; i < length; i++)
  {
    unsigned int byte;
    if (sscanf(hex + 2 * i, "%2x", &byte) != 1)
      return context->cb->set_error(context, ER_WRONG_ARGUMENTS, "HY000",
                                    "not hex digits");
    bytes[i]= (char) byte;
  }
  return context->cb->store_string(context, -1, bytes, length, cs);
}


/* bytes(hex): the bytes in the binary character set */
static int test_bytes(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                      MYSQL_PSM_CONTEXT context)
{
  return store_hex(context, context->binary);
}


/* utf8mb4(hex): the bytes as utf8mb4 text */
static int test_utf8mb4(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                        MYSQL_PSM_CONTEXT context)
{
  return store_hex(context, context->utf8mb4);
}


/* signature(...): the parameters find() was given */
static int test_signature(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context)
{
  return context->cb->store_string(context, -1, handle->signature,
                                   strlen(handle->signature), NULL);
}


/* in_fence(): 1 in a fence process, 0 in the server */
static int test_in_fence(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                         MYSQL_PSM_CONTEXT context)
{
  return context->cb->store_integer(context, -1, psm_in_fence(), 0);
}


/* An error with a message of the server, as my_error() formats it */
static int test_raise(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                      MYSQL_PSM_CONTEXT context __attribute__((unused)))
{
  my_error(ER_NO_SUCH_TABLE, MYF(0), "db", "t");
  return -1;
}


/* A warning, and the result 1 */
static int test_warn(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                     MYSQL_PSM_CONTEXT context)
{
  my_printf_error(ER_UNKNOWN_ERROR, "Deep_Thought: a warning",
                  MYF(ME_WARNING));
  return context->cb->store_integer(context, -1, 1, 0);
}


/* The process the routine runs in */
static int test_pid(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                    MYSQL_PSM_CONTEXT context)
{
#ifdef _WIN32
  return context->cb->store_integer(context, -1, (long long) _getpid(), 0);
#else
  return context->cb->store_integer(context, -1, (long long) getpid(), 0);
#endif
}


/*
  crash() and hang() are for the tests of fence processes, and run only in
  one, as in the server they would end it or hold its thread for ever.
*/
static int only_fenced(const char *name)
{
  if (psm_in_fence())
    return 0;
  my_printf_error(ER_UNKNOWN_ERROR, "Deep_Thought: %s only runs fenced",
                  MYF(0), name);
  return 1;
}


/* Ends its process with abort(), without a core file */
static int test_crash(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                      MYSQL_PSM_CONTEXT context __attribute__((unused)))
{
  if (only_fenced("crash"))
    return -1;
#ifndef _WIN32
  {
    struct rlimit none= { 0, 0 };
    setrlimit(RLIMIT_CORE, &none);
  }
#endif
  abort();
  return -1;
}


/* Sleeps a second at a time for ever, and never looks for a KILL */
static int test_hang(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                     MYSQL_PSM_CONTEXT context __attribute__((unused)))
{
  if (only_fenced("hang"))
    return -1;
  for (;;)
  {
#ifdef _WIN32
    Sleep(1000);
#else
    struct timespec pause= { 1, 0 };
    nanosleep(&pause, NULL);
#endif
  }
  return -1;
}


/* As code which says "wait for KILL", but at the call, not as it compiles */
static int test_wait_kill(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                          MYSQL_PSM_CONTEXT context)
{
  wait_for_kill(context->thd);
  return -1;
}


/*
  A fence process which stops in the middle of a message: two bytes of a
  header on its socket (fd 3), then nothing until the KILL
*/
static int test_stall(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                      MYSQL_PSM_CONTEXT context)
{
  if (only_fenced("stall"))
    return -1;
#ifndef _WIN32
  if (write(3, "\x10\x00", 2) != 2)
    return -1;
#endif
  wait_for_kill(context->thd);
  return -1;
}


#ifndef _WIN32
/* When stdin ends, the file exists: see watch_stdin() */
static void *watch_stdin_thread(void *path)
{
  char c;
  FILE *file;
  while (read(0, &c, 1) > 0)
    ;
  if ((file= fopen((char *) path, "w")))
    fclose(file);
  free(path);
  return NULL;
}
#endif


/*
  watch_stdin(path): from now on a thread of the fence process waits for the
  end of stdin, by which the process is told to shut down, and then makes
  the file. It is 1.
*/
static int test_watch_stdin(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                            MYSQL_PSM_CONTEXT context)
{
  char path[512];
  if (only_fenced("watch_stdin") || param_text(context, 0, path, sizeof(path)))
    return -1;
#ifndef _WIN32
  {
    pthread_t thread;
    char *copy= strdup(path);
    if (!copy || pthread_create(&thread, NULL, watch_stdin_thread, copy))
    {
      free(copy);
      return -1;
    }
    pthread_detach(thread);
  }
#endif
  return context->cb->store_integer(context, -1, 1, 0);
}


/* read_stdin(): what a read of stdin returns, once it does */
static int test_read_stdin(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                           MYSQL_PSM_CONTEXT context)
{
  long long got= -1;
  if (only_fenced("read_stdin"))
    return -1;
#ifndef _WIN32
  {
    char c;
    got= read(0, &c, 1);
  }
#endif
  return context->cb->store_integer(context, -1, got, 0);
}


/*
  open_file(path, how): 0 if the process may read ("r") or write ("w") the
  file, or make it ("c"), else the errno. Nothing is read or written, and a
  file it made is removed.
*/
static int test_open_file(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                          MYSQL_PSM_CONTEXT context)
{
  char path[512], how[2];
  int error= -1;
  if (only_fenced("open_file") ||
      param_text(context, 0, path, sizeof(path)) ||
      param_text(context, 1, how, sizeof(how)))
    return -1;
#ifndef _WIN32
  {
    int fd= open(path, *how == 'r' ? O_RDONLY : *how == 'w' ? O_WRONLY :
                 O_WRONLY | O_CREAT | O_EXCL, 0600);
    error= fd < 0 ? errno : 0;
    if (fd >= 0)
      close(fd);
    if (fd >= 0 && *how == 'c')
      unlink(path);
  }
#endif
  return context->cb->store_integer(context, -1, error, 0);
}


/* probe(pid): 0 if the process may send that one signals, else the errno */
static int test_probe(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                      MYSQL_PSM_CONTEXT context)
{
  char pid[32];
  int error= -1;
  if (only_fenced("probe") || param_text(context, 0, pid, sizeof(pid)))
    return -1;
#ifndef _WIN32
  error= kill((pid_t) atol(pid), 0) ? errno : 0;
#endif
  return context->cb->store_integer(context, -1, error, 0);
}


/* The session's call_count, which this call has counted */
static int test_calls(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                      MYSQL_PSM_CONTEXT context)
{
  return context->cb->store_integer(context, -1,
                                    (long long) THDVAR(context->thd,
                                                       call_count), 1);
}


/* A number as printf() writes it, which depends on the locale of the thread */
static int test_half(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                     MYSQL_PSM_CONTEXT context)
{
  char buffer[16];
  int length= snprintf(buffer, sizeof(buffer), "%.1f", 0.5);
  return context->cb->store_string(context, -1, buffer, length, NULL);
}


/* See simple_psm_compile() */
static int test_inline(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context)
{
  char buffer[1024];
  const char *name= handle->names;
  size_t length;
  int i;

  /* A procedure says nothing, unless its code starts with "row" */
  if (!handle->returns &&
      (handle->code_length < 3 || strncmp(handle->code, "row", 3)))
    return 0;
  length= (size_t) snprintf(buffer, sizeof(buffer), "%.*s",
                            (int) handle->code_length, handle->code);
  for (i= 0; i < handle->name_count && length < sizeof(buffer); i++)
  {
    const struct charset_info_st *cs;
    size_t value_length;
    const char *value= context->cb->val_null(context, i) ? "NULL" :
      context->cb->val_string(context, i, &value_length, &cs);
    if (!value)
      return -1;
    if (context->cb->val_null(context, i))
      value_length= 4;
    length+= (size_t) snprintf(buffer + length, sizeof(buffer) - length,
                               "%s%s=%.*s", i ? ", " : " (", name,
                               (int) value_length, value);
    name+= strlen(name) + 1;
  }
  if (i && length < sizeof(buffer))
    length+= (size_t) snprintf(buffer + length, sizeof(buffer) - length, ")");
  /* How often this handle ran: once more each time it is not compiled again */
  handle->runs++;
  for (i= 0; i + 4 <= (int) handle->code_length; i++)
  {
    if (!memcmp(handle->code + i, "runs", 4))
    {
      if (length < sizeof(buffer))
        length+= (size_t) snprintf(buffer + length, sizeof(buffer) - length,
                                   " runs=%d", handle->runs);
      break;
    }
  }
  if (handle->returns && length < sizeof(buffer))
    length+= (size_t) snprintf(buffer + length, sizeof(buffer) - length,
                               " -> %s", handle->returns);
  if (length > sizeof(buffer) - 1)
    length= sizeof(buffer) - 1;
  if (handle->returns)
    return context->cb->store_string(context, -1, buffer, length, NULL);
  /* One row, as a block shows what it got */
  return context->cb->row_field(context, "deep_thought", MYSQL_TYPE_STRING,
                                sizeof(buffer), 0) ||
         context->cb->row_prepare(context) ||
         context->cb->store_string(context, -1, buffer, length, NULL) ||
         context->cb->row_send(context) ||
         context->cb->row_send_eof(context) ? -1 : 0;
}


/* Count the calls in this session */
static int test_visits(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                       MYSQL_PSM_CONTEXT context)
{
  struct st_session *session= THDVAR(context->thd, session);
  if (!session)
  {
    if (!(session= (struct st_session *) calloc(1, sizeof(*session))))
      return -1;
    THDVAR(context->thd, session)= session;
    my_atomic_add32(&open_sessions, 1);
  }
  return context->cb->store_integer(context, -1, ++session->visits, 0);
}


/*
  SQL in the session of the caller, as a client library does it: command
  packets go to the server and it returns the packets which it would have sent
  over a network.
*/

struct st_reply
{
  const unsigned char *pos, *end;       /* the packets not read yet */
  const unsigned char *packet;          /* the current one */
  size_t length;
};


/* Short packets only, which is enough for a test. 0 if there is no more */
static int next_packet(struct st_reply *reply)
{
  if (reply->end - reply->pos < 4)
    return 0;
  reply->length= uint3korr(reply->pos);
  reply->packet= reply->pos + 4;
  reply->pos= reply->packet + reply->length;
  return 1;
}


static int is_eof(const struct st_reply *reply)
{
  return reply->packet[0] == 0xFE && reply->length < 9;
}


/* A string with its length in front of it. NULL for an SQL NULL */
static const unsigned char *read_string(const unsigned char **pos,
                                        size_t *length)
{
  const unsigned char *str= *pos + 1;
  *length= **pos;
  switch (**pos) {
  case 251:
    *length= 0;
    *pos= str;
    return NULL;
  case 252:
    *length= uint2korr(str);
    str+= 2;
    break;
  case 253:
    *length= uint3korr(str);
    str+= 3;
    break;
  case 254:
    *length= (size_t) uint8korr(str);
    str+= 8;
    break;
  }
  *pos= str + *length;
  return str;
}


static int print(MYSQL_PSM_CONTEXT context, const char *what,
                 const unsigned char *text, size_t length)
{
  char buffer[512];
  size_t what_length= strlen(what);
  if (length > sizeof(buffer) - what_length)
    length= sizeof(buffer) - what_length;
  memcpy(buffer, what, what_length);
  memcpy(buffer + what_length, text, length);
  return context->cb->row_prepare(context) ||
         context->cb->store_string(context, -1, buffer, what_length + length,
                                   NULL) ||
         context->cb->row_send(context);
}


/* Write one row for what a packet says */
static int print_packet(MYSQL_PSM_CONTEXT context,
                        const struct st_reply *reply, int columns, int binary)
{
  const unsigned char *pos= reply->packet;
  const unsigned char *str;
  char buffer[512];
  size_t length;
  int i, used= 0;

  if (pos[0] == 0xFF)
  {
    char number[32];
    snprintf(number, sizeof(number), "error %u ", uint2korr(pos + 1));
    return print(context, number, pos + 3, reply->length - 3);
  }
  if (is_eof(reply))
    return print(context, (uint2korr(pos + 3) & SERVER_MORE_RESULTS_EXISTS) ?
                 "end, more" : "end", pos, 0);
  if (!columns)
  {
    /* The numbers are small here */
    snprintf(buffer, sizeof(buffer), "ok affected=%u id=%u warnings=%u%s",
             pos[1], pos[2], uint2korr(pos + 5),
             (uint2korr(pos + 3) & SERVER_MORE_RESULTS_EXISTS) ? ", more" : "");
    return print(context, buffer, pos, 0);
  }
  if (binary)
  {
    for (length= 0; length < reply->length && used < 480; length++)
      used+= snprintf(buffer + used, sizeof(buffer) - used, "%02x",
                      pos[length]);
    return print(context, "binary ", (unsigned char *) buffer, used);
  }
  for (i= 0; i < columns && used < 400; i++)
  {
    str= read_string(&pos, &length);
    used+= snprintf(buffer + used, sizeof(buffer) - used, "%s%.*s",
                    i ? "|" : "", str ? (int) MY_MIN(length, 64) : 4,
                    str ? (const char *) str : "NULL");
    if (length > 64)
      used+= snprintf(buffer + used, sizeof(buffer) - used, "... (%lu)",
                      (unsigned long) length);
  }
  return print(context, "row ", (unsigned char *) buffer, used);
}


/*
  Run each parameter as a command and write down the replies. It is a query,
  or one of

    =prepare <query>    =execute <n>    =cursor <n>    =fetch <n>
    =reset <n>    =close <n>    =db <name>    =ping    =raw <number>
    =status (no command: a row with what session_status() gives)

  where n counts the prepared statements from 1.
*/
static int test_command(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                        MYSQL_PSM_CONTEXT context)
{
  const struct st_mysql_psmcallbacks *cb= context->cb;
  unsigned char ids[8][4], *packet= NULL;
  unsigned int i, statements= 0;
  MYSQL_PSM_SQL sql;
  int columns, more, result= -1;

  if (cb->row_field(context, "reply", MYSQL_TYPE_STRING, 512, 0))
    return -1;
  if (cb->sql_open(context, CLIENT_MULTI_STATEMENTS, 0, &sql))
    return print(context, "no SQL here", NULL, 0) || cb->row_send_eof(context);

  for (i= 0; i < context->arg_count; i++)
  {
    const struct charset_info_st *cs;
    struct st_reply reply;
    const unsigned char *data;
    const char *text, *rest;
    size_t length, packet_length;
    int command= COM_QUERY, binary= 0, n;

    if (!(text= cb->val_string(context, i, &length, &cs)))
      goto err;
    if (length == 7 && !memcmp(text, "=status", 7))
    {
      char line[64];
      unsigned int status= cb->session_status(context);
      snprintf(line, sizeof(line), "autocommit=%d in_trans=%d",
               (status & SERVER_STATUS_AUTOCOMMIT) != 0,
               (status & SERVER_STATUS_IN_TRANS) != 0);
      if (print(context, "status ", (unsigned char *) line, strlen(line)))
        goto err;
      continue;
    }
    free(packet);
    if (!(packet= (unsigned char *) calloc(1, length + 32)))
      goto err;
    if (text[0] == '=')
    {
      char word[16]= "";
      for (n= 0; n < 15 && n < (int) length && text[n] != ' '; n++)
        word[n]= text[n];
      rest= text + n + (n < (int) length);
      length-= rest - text;
      memcpy(packet + 1, rest, length);
      n= atoi((char *) packet + 1) - 1;
      command= !strcmp(word, "=prepare") ? COM_STMT_PREPARE :
               !strcmp(word, "=execute") ? COM_STMT_EXECUTE :
               !strcmp(word, "=cursor") ? COM_STMT_EXECUTE :
               !strcmp(word, "=fetch") ? COM_STMT_FETCH :
               !strcmp(word, "=reset") ? COM_STMT_RESET :
               !strcmp(word, "=close") ? COM_STMT_CLOSE :
               !strcmp(word, "=db") ? COM_INIT_DB :
               !strcmp(word, "=ping") ? COM_PING : n + 1;
      packet_length= length + 1;
      if (command == COM_STMT_EXECUTE || command == COM_STMT_FETCH ||
          command == COM_STMT_RESET || command == COM_STMT_CLOSE)
      {
        memset(packet + 1, 0, 31);
        if (n >= 0 && n < (int) statements)
          memcpy(packet + 1, ids[n], 4);
        packet_length= 5;
        if (command == COM_STMT_EXECUTE)
        {
          packet[5]= !strcmp(word, "=cursor");  /* CURSOR_TYPE_READ_ONLY */
          packet[6]= 1;
          packet_length= 10;
        }
        else if (command == COM_STMT_FETCH)
        {
          packet[5]= 2;                         /* rows */
          packet_length= 9;
        }
      }
      binary= command == COM_STMT_EXECUTE;
    }
    else
    {
      memcpy(packet + 1, text, length);
      packet_length= length + 1;
    }
    packet[0]= (unsigned char) command;

    if (cb->sql_command(context, sql, packet, packet_length, &data, &length))
    {
      if (print(context, "no connection", NULL, 0))
        goto err;
      continue;
    }
    reply.pos= data;
    reply.end= data + length;

    if (command == COM_STMT_PREPARE && next_packet(&reply))
    {
      char buffer[64];
      if (reply.packet[0])
      {
        if (print_packet(context, &reply, 0, 0))
          goto err;
        continue;
      }
      if (statements < 8)
        memcpy(ids[statements++], reply.packet + 1, 4);
      snprintf(buffer, sizeof(buffer), "prepared columns=%u parameters=%u",
               uint2korr(reply.packet + 5), uint2korr(reply.packet + 7));
      if (print(context, buffer, NULL, 0))
        goto err;
      continue;
    }
    if (command == COM_STMT_FETCH)
    {
      while (next_packet(&reply))
        if (print_packet(context, &reply, 1, 1))
          goto err;
      continue;
    }

    do
    {
      more= 0;
      if (!next_packet(&reply))
        break;
      columns= reply.packet[0] == 0xFF ? 0 : reply.packet[0];
      if (columns)
      {
        char names[256];
        int used= 0;
        while (next_packet(&reply) && !is_eof(&reply))
        {
          const unsigned char *pos= reply.packet, *name= NULL;
          int part;
          /* catalog, database, table, original table, name */
          for (part= 0; part < 5; part++)
            name= read_string(&pos, &length);
          if (used < 128)
            used+= snprintf(names + used, sizeof(names) - used, "%s%.*s",
                            used ? "|" : "", (int) MY_MIN(length, 64), name);
        }
        if (print(context, "columns ", (unsigned char *) names, used))
          goto err;
        if (binary && (uint2korr(reply.packet + 3) &
                       SERVER_STATUS_CURSOR_EXISTS))
        {
          if (print(context, "cursor", NULL, 0))
            goto err;
          break;
        }
        while (next_packet(&reply))
        {
          if (print_packet(context, &reply, columns, binary))
            goto err;
          if (is_eof(&reply) || reply.packet[0] == 0xFF)
            break;
        }
        more= is_eof(&reply) &&
              (uint2korr(reply.packet + 3) & SERVER_MORE_RESULTS_EXISTS);
      }
      else
      {
        if (print_packet(context, &reply, 0, 0))
          goto err;
        more= reply.packet[0] == 0 &&
              (uint2korr(reply.packet + 3) & SERVER_MORE_RESULTS_EXISTS);
      }
    } while (more);
    if (reply.pos != reply.end && print(context, "more packets", NULL, 0))
      goto err;
  }
  result= cb->row_send_eof(context);

err:
  free(packet);
  /* An even number of parameters: the server has to close the connection */
  if (context->arg_count & 1)
    cb->sql_close(context, sql);
  return result;
}


/* The first value of a query as the result of a function, or its error */
static int test_value(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                      MYSQL_PSM_CONTEXT context)
{
  const struct st_mysql_psmcallbacks *cb= context->cb;
  const struct charset_info_st *cs;
  const unsigned char *data;
  unsigned char *packet;
  struct st_reply reply;
  MYSQL_PSM_SQL sql;
  const char *text;
  size_t length;
  int result;

  if (!(text= cb->val_string(context, 0, &length, &cs)) ||
      cb->sql_open(context, 0, 0, &sql) ||
      !(packet= (unsigned char *) malloc(length + 1)))
    return -1;
  packet[0]= COM_QUERY;
  memcpy(packet + 1, text, length);
  result= cb->sql_command(context, sql, packet, length + 1, &data, &length);
  free(packet);
  reply.pos= data;
  reply.end= data + length;
  if (result || !next_packet(&reply))
    return -1;
  if (reply.packet[0] == 0xFF)
    return cb->store_string(context, -1, (const char *) reply.packet + 9,
                            reply.length - 9, NULL);
  if (reply.packet[0] == 0)
    return cb->store_string(context, -1, "ok", 2, NULL);
  while (next_packet(&reply) && !is_eof(&reply))
  {}
  if (!next_packet(&reply) || is_eof(&reply))
    return cb->store_null(context, -1);
  data= read_string(&reply.packet, &length);
  return data ? cb->store_string(context, -1, (const char *) data, length,
                                 NULL) :
                cb->store_null(context, -1);
}


/* Routines for RETURNS TABLE. They do not describe the columns */

static int send_number(MYSQL_PSM_CONTEXT context, long long nr)
{
  return context->cb->row_prepare(context) ||
         context->cb->store_integer(context, -1, nr, 0) ||
         context->cb->row_send(context);
}


/* The numbers from the first parameter to the second one */
static int test_series(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                       MYSQL_PSM_CONTEXT context)
{
  long long nr= context->cb->val_integer(context, 0);
  long long to= context->cb->val_integer(context, 1);

  if (context->cb->val_null(context, 0) || context->cb->val_null(context, 1))
    return context->cb->row_send_eof(context);  /* an empty table */
  for (; nr <= to; nr++)
  {
    if (send_number(context, nr))
      return -1;
  }
  return context->cb->row_send_eof(context);
}


/* Some rows and then a failure */
static int test_fail_after(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                           MYSQL_PSM_CONTEXT context)
{
  long long nr, rows= context->cb->val_integer(context, 0);
  for (nr= 1; nr <= rows; nr++)
  {
    if (send_number(context, nr))
      return -1;
  }
  return -1;
}


/* Rows until somebody stops it */
static int test_endless(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                        MYSQL_PSM_CONTEXT context)
{
  while (!send_number(context, 1))
#ifdef _WIN32
    Sleep(1);
#else
    usleep(1000);
#endif
  return -1;
}


/*
  One row for each parameter after the first one: its number, its text, and
  the length of the text. The first parameter says how many of these columns,
  up to 4 as the last one is repeated.
*/
static int test_text_rows(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                          MYSQL_PSM_CONTEXT context)
{
  const struct st_mysql_psmcallbacks *cb= context->cb;
  long long columns= cb->val_integer(context, 0);
  unsigned int i;

  for (i= 1; i < context->arg_count; i++)
  {
    const struct charset_info_st *cs;
    const char *str;
    size_t length= 0;

    if (cb->row_prepare(context) ||
        (columns > 0 && cb->store_integer(context, -1, i, 0)))
      return -1;
    str= cb->val_string(context, i, &length, &cs);
    if (columns > 1 &&
        (str ? cb->store_string(context, -1, str, length, cs) :
               cb->store_null(context, -1)))
      return -1;
    if ((columns > 2 && cb->store_integer(context, -1, length, 0)) ||
        (columns > 3 && cb->store_integer(context, -1, length, 0)) ||
        cb->row_send(context))
      return -1;
  }
  return cb->row_send_eof(context);
}


/* The parameters are the titles of the columns, the values are 1, 2, ... */
static int test_named(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                      MYSQL_PSM_CONTEXT context)
{
  const struct st_mysql_psmcallbacks *cb= context->cb;
  const struct charset_info_st *cs;
  const char *title;
  size_t length;
  unsigned int i;

  for (i= 0; i < context->arg_count; i++)
  {
    if (!(title= cb->val_string(context, i, &length, &cs)) ||
        cb->row_field(context, title, MYSQL_TYPE_STRING, 10, 0))
      return -1;
  }
  if (cb->row_prepare(context))
    return -1;
  for (i= 0; i < context->arg_count; i++)
  {
    if (cb->store_integer(context, -1, i + 1, 0))
      return -1;
  }
  return cb->row_send(context) || cb->row_send_eof(context);
}


/* Unsigned columns. The parameter is the type of the last one */
static int test_unsigned(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                         MYSQL_PSM_CONTEXT context)
{
  static const int types[]= { MYSQL_TYPE_LONGLONG, MYSQL_TYPE_LONG,
    MYSQL_TYPE_INT24, MYSQL_TYPE_SHORT, MYSQL_TYPE_TINY,
    MYSQL_TYPE_NEWDECIMAL, MYSQL_TYPE_DOUBLE, MYSQL_TYPE_FLOAT };
  static const long long values[]= { -1, 4294967295LL, 16777215, 65535, 255,
    12345, 7, 8 };
  const struct st_mysql_psmcallbacks *cb= context->cb;
  char title[8];
  unsigned int i;

  for (i= 0; i < array_elements(types); i++)
  {
    snprintf(title, sizeof(title), "u%u", i);
    if (cb->row_field(context, title, types[i] | MYSQL_PSM_UNSIGNED, 20, 2))
      return -1;
  }
  if (cb->row_field(context, "last", (int) cb->val_integer(context, 0), 0, 0) ||
      cb->row_prepare(context))
    return -1;
  for (i= 0; i < array_elements(types); i++)
  {
    if (cb->store_integer(context, -1, values[i], 1))
      return -1;
  }
  return cb->store_null(context, -1) || cb->row_send(context) ||
         cb->row_send_eof(context);
}


/*
  Plugin type-specific descriptor
*/

static struct st_mysql_psmlanguage simple_psm_descriptor=
{
  MariaDB_PSM_INTERFACE_VERSION,    /* interface version           */
  NULL,                             /* language: the plugin's name */
  PSM_FLAGS_FENCE_SUPPORTED,        /* psm_flags                   */
  simple_psm_find,                  /* function resolution function */
  simple_psm_compile,               /* compile function */
  simple_psm_load_library,          /* load_library function */
  simple_psm_release,               /* function release function   */
  simple_psm_execute,               /* execute function */
  NULL,                             /* close session function */
  NULL
};

/*
  The same language for a plugin which keeps something for each session
*/

static struct st_mysql_psmlanguage session_psm_descriptor=
{
  MariaDB_PSM_INTERFACE_VERSION,    /* interface version           */
  NULL,                             /* language: the plugin's name */
  PSM_FLAGS_FENCE_SUPPORTED,        /* psm_flags                   */
  session_psm_find,                 /* function resolution function */
  NULL,                             /* compile function */
  NULL,                             /* load_library: no libraries */
  simple_psm_release,               /* function release function   */
  session_psm_execute,              /* execute function */
  session_psm_close,                /* close session function */
  NULL
};

/*
  A plugin which says it is the language Deep_Session: it is found by that
  name only while no plugin is named Deep_Session. It has one routine,
  alias, which says which plugin runs it.
*/

static int alias_psm_find(MYSQL_THD thd __attribute__((unused)),
                          MYSQL_PSM_ROUTINE *handle,
                          const char *name, size_t name_length,
                          const struct st_mysql_psm_param *params __attribute__((unused)),
                          int param_count __attribute__((unused)),
                          const struct st_mysql_psm_using *libs __attribute__((unused)),
                          int lib_count __attribute__((unused)))
{
  if (name_length != 5 || strncasecmp(name, "alias", 5))
  {
    my_printf_error(ER_ERROR_WHEN_EXECUTING_COMMAND,
                    "Deep_Alias has no routine %.*s", MYF(0),
                    (int) name_length, name);
    return -1;
  }
  if (!(*handle= (MYSQL_PSM_ROUTINE) calloc(1, sizeof(**handle))))
    return -1;
  return 0;
}


static int alias_psm_execute(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                             MYSQL_PSM_CONTEXT context)
{
  return context->cb->store_string(context, -1, "Deep_Alias", 10, NULL);
}


static struct st_mysql_psmlanguage alias_psm_descriptor=
{
  MariaDB_PSM_INTERFACE_VERSION,
  "Deep_Session",
  0,
  alias_psm_find,
  NULL,
  NULL,
  simple_psm_release,
  alias_psm_execute,
  NULL,
  NULL
};

/* The language of Deep_Thought, but its routines are only run fenced */
static struct st_mysql_psmlanguage fenced_psm_descriptor=
{
  MariaDB_PSM_INTERFACE_VERSION,
  NULL,
  PSM_FLAGS_FENCE_SUPPORTED | PSM_FLAGS_FENCE_REQUIRED,
  simple_psm_find,
  simple_psm_compile,
  simple_psm_load_library,
  simple_psm_release,
  simple_psm_execute,
  NULL,
  NULL
};

/*
  Plugin status variables for SHOW STATUS
*/

static struct st_mysql_show_var simple_status[]=
{
  {"find_count", (char *)&number_of_finds,         SHOW_LONG},
  {0,0,0}
};

static struct st_mysql_show_var session_status[]=
{
  {"open", (char *)&open_sessions,                 SHOW_INT},
  {0,0,0}
};

/*
  Plugin system variables.
*/

static MYSQL_SYSVAR_STR(response, ultimate_answer,
  PLUGIN_VAR_RQCMDARG | PLUGIN_VAR_MEMALLOC,
  "The answer of Deep Thought's calculation",
  NULL, NULL, "Forty-Two");

static MYSQL_SYSVAR_BOOL(fail_optimize, fail_optimize, PLUGIN_VAR_OPCMDARG,
  "OPTIMIZE LIBRARY fails for every library of Deep_Thought, for the tests",
  NULL, NULL, 0);

static struct st_mysql_sys_var* system_variables[]= {
  MYSQL_SYSVAR(call_count),
  MYSQL_SYSVAR(response),
  MYSQL_SYSVAR(fail_optimize),
  NULL
};

static struct st_mysql_sys_var* session_variables[]= {
  MYSQL_SYSVAR(session),
  NULL
};

/*
  Plugin library descriptor
*/

maria_declare_plugin(psm_example)
{
  MariaDB_PSM_PLUGIN,         /* type                            */
  &simple_psm_descriptor,     /* descriptor                      */
  "Deep_Thought",             /* name                            */
  "MySQL AB",                 /* author                          */
  "Simple PSM Language Demo", /* description                     */
  PLUGIN_LICENSE_GPL,
  simple_psm_plugin_init,     /* init function (when loaded)     */
  simple_psm_plugin_deinit,   /* deinit function (when unloaded) */
  0x0001,                     /* version                         */
  simple_status,              /* status variables                */
  system_variables,           /* system variables                */
  "0.1",                      /* version as a string             */
  MariaDB_PLUGIN_MATURITY_EXPERIMENTAL
},
{
  MariaDB_PSM_PLUGIN,
  &session_psm_descriptor,
  "Deep_Session",
  "MySQL AB",
  "PSM Language Demo with data for each session",
  PLUGIN_LICENSE_GPL,
  simple_psm_plugin_init,
  simple_psm_plugin_deinit,
  0x0001,
  session_status,
  session_variables,
  "0.1",
  MariaDB_PLUGIN_MATURITY_EXPERIMENTAL
},
{
  MariaDB_PSM_PLUGIN,
  &alias_psm_descriptor,
  "Deep_Alias",
  "Antony T Curtis",
  "PSM Language Demo found by the name of its language",
  PLUGIN_LICENSE_GPL,
  simple_psm_plugin_init,
  simple_psm_plugin_deinit,
  0x0001,
  NULL,
  NULL,
  "0.1",
  MariaDB_PLUGIN_MATURITY_EXPERIMENTAL
},
{
  MariaDB_PSM_PLUGIN,
  &fenced_psm_descriptor,
  "Deep_Fenced",
  "Antony T Curtis",
  "PSM Language Demo whose routines are only run fenced",
  PLUGIN_LICENSE_GPL,
  simple_psm_plugin_init,
  simple_psm_plugin_deinit,
  0x0001,
  NULL,
  NULL,
  "0.1",
  MariaDB_PLUGIN_MATURITY_EXPERIMENTAL
}
maria_declare_plugin_end;

