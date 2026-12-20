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

typedef int (*dispatch_ptr)(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);

struct st_mysql_psmroutine
{
  dispatch_ptr dispatch;
  char answer[64];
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
#ifdef PSM_INLINE_SQL
static int test_func_2(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
#endif
static int test_answer(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_echo(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_fail_silently(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_no_result(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_types(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_numbers(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_misuse(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_param_types(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_half(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
static int test_visits(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);

static const struct
{
  const char *name;
  dispatch_ptr dispatch;
} routines[]=
{
  {"compute", test_func_1},
#ifdef PSM_INLINE_SQL
  {"loopback", test_func_2},
#endif
  {"answer", test_answer},
  {"echo", test_echo},
  {"fail_silently", test_fail_silently},
  {"no_result", test_no_result},
  {"types", test_types},
  {"numbers", test_numbers},
  {"misuse", test_misuse},
  {"param_types", test_param_types},
  {"half", test_half}
};


/*
  Initialize the PSM plugin at server start or plugin installation.

  SYNOPSIS
    simple_psm_plugin_init()

  DESCRIPTION
    Does nothing.

  RETURN VALUE
    0                    success
    1                    failure (cannot happen)
*/

static int simple_psm_plugin_init(void *arg __attribute__((unused)))
{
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


static int simple_psm_find(MYSQL_THD thd __attribute__((unused)),
                           MYSQL_PSM_ROUTINE *handle,
                           const char *name, size_t name_length)
{
  dispatch_ptr dispatch= NULL;
  size_t i;
  number_of_finds++;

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

static int simple_psm_release(MYSQL_THD thd __attribute__((unused)),
                              MYSQL_PSM_ROUTINE handle)
{
  free(handle);
  return 0;
}


/* Deep_Session has one routine more */
static int session_psm_find(MYSQL_THD thd, MYSQL_PSM_ROUTINE *handle,
                            const char *name, size_t name_length)
{
  if (name_length != 6 || strncasecmp(name, "visits", 6))
    return simple_psm_find(thd, handle, name, name_length);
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


#ifdef PSM_INLINE_SQL
static int test_func_2(MYSQL_PSM_ROUTINE handle __attribute__ ((unused)),
                       MYSQL_PSM_CONTEXT context)
{
  MYSQL mysql;
  MYSQL_RES *res= 0;
  MYSQL_FIELD *fields;
  MYSQL_ROW row;
  unsigned int num_fields, i;
  int result= -1;

  if (!mysql_init(&mysql))
  {
    my_error(ER_ERROR_WHEN_EXECUTING_COMMAND, MYF(0), 
             "Failed during call to mysql_init, should not happen");
    goto err;
  }

  mysql_options(&mysql, MYSQL_OPT_USE_INLINE_CONNECTION, NULL);

  if (context->arg_count == 1)
  {
    char buffer[FN_REFLEN+1];
    const char *query;
    unsigned int query_length= sizeof(buffer) - 1;
    CHARSET_INFO *cs;

    query= context->cb->val_string(context, 0, buffer, (int*) &query_length, &cs);
    if (query != buffer && query_length < sizeof(buffer) - 1)
    {
      strmake(buffer, query, query_length);
      query= buffer;
    }

    if (query != buffer)
    {
      my_error(ER_ERROR_WHEN_EXECUTING_COMMAND, MYF(0), 
               "Query too large");
      goto err;
    }

    if (!mysql_real_connect(&mysql, 0, 0, 0, 0, 0, 0, CLIENT_MULTI_STATEMENTS))
    {
      my_error(mysql_errno(&mysql), MYF(0), mysql_error(&mysql));
      goto err;
    }

    if (mysql_query(&mysql, query))
    {
      my_error(mysql_errno(&mysql), MYF(0), mysql_error(&mysql));
      goto err;
    }
  }
  else
  {
    my_error(ER_ERROR_WHEN_EXECUTING_COMMAND, MYF(0), 
             "Only 1 parameter accepted");
    goto err;
  }

  for (;;)
  {
    if (!(res= mysql_store_result(&mysql)))
      break;

    num_fields= mysql_num_fields(res);
    fields= mysql_fetch_fields(res);

    for (i= 0; i < num_fields; i++)
    {  
      if (context->cb->row_field(context, fields[i].name,
                            	 MYSQL_TYPE_STRING, fields[i].max_length, 0))
      {
        my_error(ER_ERROR_WHEN_EXECUTING_COMMAND, MYF(0), 
                 "Failed during call to row_field()");
    	goto err;
      }
    }

    while ((row= mysql_fetch_row(res)))
    {
      unsigned long *lengths;

      if (context->cb->row_prepare(context))
      {
        my_error(ER_ERROR_WHEN_EXECUTING_COMMAND, MYF(0), 
                 "Failed during call to row_prepare()");
    	goto err;
      }
      lengths= mysql_fetch_lengths(res);

      for (i= 0; i < num_fields; i++)
      {
        if (!row[i])
          context->cb->store_null(context, -1);
        else
        {
          CHARSET_INFO *cs= &my_charset_latin1;
          context->cb->store_string(context, -1, row[i], lengths[i], cs);
        }
      }	

      context->cb->row_send(context);
    }

    context->cb->row_send_eof(context);

    if (!mysql_more_results(&mysql))
      break;

    mysql_free_result(res);
    res= NULL;

    if (mysql_next_result(&mysql))
      break;
  } 
	
  result= 0;

err:
  mysql_free_result(res);
  mysql_close(&mysql);
  return result;
}


#endif /* PSM_INLINE_SQL */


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


/* A number as printf() writes it, which depends on the locale of the thread */
static int test_half(MYSQL_PSM_ROUTINE handle __attribute__((unused)),
                     MYSQL_PSM_CONTEXT context)
{
  char buffer[16];
  int length= snprintf(buffer, sizeof(buffer), "%.1f", 0.5);
  return context->cb->store_string(context, -1, buffer, length, NULL);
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
  Plugin type-specific descriptor
*/

static struct st_mysql_psmlanguage simple_psm_descriptor=
{
  MariaDB_PSM_INTERFACE_VERSION,    /* interface version           */
  simple_psm_find,                  /* function resolution function */
  simple_psm_release,               /* function release function   */
  simple_psm_execute,               /* execute function */
  NULL                              /* close session function */
};

/*
  The same language for a plugin which keeps something for each session
*/

static struct st_mysql_psmlanguage session_psm_descriptor=
{
  MariaDB_PSM_INTERFACE_VERSION,    /* interface version           */
  session_psm_find,                 /* function resolution function */
  simple_psm_release,               /* function release function   */
  session_psm_execute,              /* execute function */
  session_psm_close                 /* close session function */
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

static struct st_mysql_sys_var* system_variables[]= {
  MYSQL_SYSVAR(call_count),
  MYSQL_SYSVAR(response),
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
}
maria_declare_plugin_end;

