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
  Routines in C which run SQL. They use the client library like any program,
  and nothing else is needed: a connection to localhost is the session of the
  caller.
*/

/* Else plugin.h gives the names of the client library to a service */
#define MYSQL_SERVICE_SQL
#include <mysql/plugin.h>
#include <mysql/plugin_psm.h>
#include <mysqld_error.h>
#include <mysql.h>                              /* after plugin.h */
#include <errmsg.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MAX_TEXT 1024

typedef int (*dispatch_ptr)(MYSQL_PSM_CONTEXT context);

struct st_mysql_psmroutine
{
  dispatch_ptr dispatch;
  char found[MAX_TEXT];         /* for at_find: what its lookup read */
};


static int report(const char *text)
{
  my_printf_error(ER_ERROR_WHEN_EXECUTING_COMMAND, "Client: %s", 0, text);
  return -1;
}


static int report_mysql(MYSQL *mysql)
{
  /* A server must not send an error number of the client library */
  if (mysql_errno(mysql) >= CR_MIN_ERROR && mysql_errno(mysql) <= CR_MAX_ERROR)
    return report(mysql_error(mysql));
  my_printf_error(mysql_errno(mysql), "%s", 0, mysql_error(mysql));
  return -1;
}


/* Copy a parameter, an empty string for NULL */
static char *parameter(MYSQL_PSM_CONTEXT context, int idx, char *buffer)
{
  struct charset_info_st *cs;
  size_t length= 0;
  const char *str;

  buffer[0]= 0;
  if ((unsigned int) idx < context->arg_count &&
      (str= context->cb->val_string(context, idx, &length, (void*) &cs)))
  {
    if (length >= MAX_TEXT)
      length= MAX_TEXT - 1;
    memcpy(buffer, str, length);
    buffer[length]= 0;
  }
  return buffer;
}


/*
  Pass the result sets of a query on to the caller. The rows come all at once
  with mysql_store_result(), or one by one with mysql_use_result().
*/
static int send_results(MYSQL_PSM_CONTEXT context, MYSQL *mysql,
                        MYSQL_RES *(*get_result)(MYSQL *))
{
  MYSQL_RES *res= 0;
  MYSQL_FIELD *fields;
  MYSQL_ROW row;
  unsigned int num_fields, i;
  int result= -1, status= 0;

  do
  {
    if (!(res= get_result(mysql)))
    {
      if (mysql_field_count(mysql))
        return report_mysql(mysql);
      continue;
    }

    num_fields= mysql_num_fields(res);
    fields= mysql_fetch_fields(res);

    for (i= 0; i < num_fields; i++)
    {
      if (context->cb->row_field(context, fields[i].name, MYSQL_TYPE_STRING,
                                 fields[i].max_length ? fields[i].max_length :
                                 fields[i].length, 0))
        goto err;
    }

    while ((row= mysql_fetch_row(res)))
    {
      unsigned long *lengths;

      if (context->cb->row_prepare(context))
        goto err;
      lengths= mysql_fetch_lengths(res);

      for (i= 0; i < num_fields; i++)
      {
        if (row[i] ?
            context->cb->store_string(context, -1, row[i], lengths[i], NULL) :
            context->cb->store_null(context, -1))
          goto err;
      }

      if (context->cb->row_send(context))
        goto err;
    }
    if (mysql_errno(mysql))
    {
      report_mysql(mysql);
      goto err;
    }

    if (context->cb->row_send_eof(context))
      goto err;

    mysql_free_result(res);
    res= NULL;
  } while (!(status= mysql_next_result(mysql)));

  result= status > 0 ? report_mysql(mysql) : 0;

err:
  mysql_free_result(res);
  return result;
}


/* loopback(query) */
static int test_loopback(MYSQL_PSM_CONTEXT context)
{
  char query[MAX_TEXT];
  MYSQL mysql;
  int result;

  if (!mysql_init(&mysql))
    return report("Failed during call to mysql_init, should not happen");

  if (!mysql_real_connect(&mysql, 0, 0, 0, 0, 0, 0, CLIENT_MULTI_STATEMENTS) ||
      mysql_query(&mysql, parameter(context, 0, query)))
    result= report_mysql(&mysql);
  else
    result= send_results(context, &mysql, mysql_store_result);

  mysql_close(&mysql);
  return result;
}


/* One row for each column: its name, type name and format name */
static int send_field_types(MYSQL_PSM_CONTEXT context, const char *protocol,
                            MYSQL_FIELD *fields, unsigned int count)
{
  unsigned int i;
  for (i= 0; i < count; i++)
  {
    MARIADB_CONST_STRING type, format;
    /* A column without names has no attributes at all */
    if (mariadb_field_attr(&type, &fields[i],
                           MARIADB_FIELD_ATTR_DATA_TYPE_NAME))
      type.str= "", type.length= 0;
    if (mariadb_field_attr(&format, &fields[i], MARIADB_FIELD_ATTR_FORMAT_NAME))
      format.str= "", format.length= 0;
    if (context->cb->row_prepare(context) ||
        context->cb->store_string(context, -1, protocol, strlen(protocol),
                                  NULL) ||
        context->cb->store_string(context, -1, fields[i].name,
                                  strlen(fields[i].name), NULL) ||
        context->cb->store_string(context, -1, type.str, type.length, NULL) ||
        context->cb->store_string(context, -1, format.str, format.length,
                                  NULL) ||
        context->cb->row_send(context))
      return -1;
  }
  return 0;
}


/*
  field_types(query): the type and format names of the columns of the
  result, as the client library has them, from a query and from a prepared
  statement.
*/
static int test_field_types(MYSQL_PSM_CONTEXT context)
{
  char query[MAX_TEXT];
  MYSQL mysql;
  MYSQL_RES *res= NULL, *meta= NULL;
  MYSQL_STMT *stmt= NULL;
  int result= -1;

  if (!mysql_init(&mysql))
    return report("Failed during call to mysql_init, should not happen");
  parameter(context, 0, query);
  if (!mysql_real_connect(&mysql, 0, 0, 0, 0, 0, 0, 0) ||
      mysql_query(&mysql, query) || !(res= mysql_store_result(&mysql)))
  {
    result= report_mysql(&mysql);
    goto end;
  }
  if (!(stmt= mysql_stmt_init(&mysql)) ||
      mysql_stmt_prepare(stmt, query, strlen(query)) ||
      !(meta= mysql_stmt_result_metadata(stmt)))
  {
    result= stmt ? report(mysql_stmt_error(stmt)) : report_mysql(&mysql);
    goto end;
  }
  if (context->cb->row_field(context, "protocol", MYSQL_TYPE_STRING, 10, 0) ||
      context->cb->row_field(context, "name", MYSQL_TYPE_STRING, 64, 0) ||
      context->cb->row_field(context, "type", MYSQL_TYPE_STRING, 64, 0) ||
      context->cb->row_field(context, "format", MYSQL_TYPE_STRING, 64, 0) ||
      send_field_types(context, "text", mysql_fetch_fields(res),
                       mysql_num_fields(res)) ||
      send_field_types(context, "binary", mysql_fetch_fields(meta),
                       mysql_num_fields(meta)) ||
      context->cb->row_send_eof(context))
    goto end;
  result= 0;

end:
  mysql_free_result(meta);
  if (stmt)
    mysql_stmt_close(stmt);
  mysql_free_result(res);
  mysql_close(&mysql);
  return result;
}


/*
  both(port, query, ...): the queries run in the order of the parameters, in
  an independent connection if they start with '@', else in the session.
*/
static int test_both(MYSQL_PSM_CONTEXT context)
{
  char text[MAX_TEXT];
  MYSQL here, there;
  unsigned int i;
  int result= 0;

  mysql_init(&here);
  mysql_init(&there);

  if (!mysql_real_connect(&here, "localhost", "nobody", "wrong", "test",
                          1, "/no/such/socket", 0))
    result= report_mysql(&here);
  else if (!mysql_real_connect(&there, "127.0.0.1", "root", "", "test",
                               atoi(parameter(context, 0, text)), 0, 0))
    result= report_mysql(&there);

  for (i= 1; !result && i < context->arg_count; i++)
  {
    MYSQL *mysql= parameter(context, i, text)[0] == '@' ? &there : &here;
    if (mysql_query(mysql, text + (mysql == &there)))
      result= report_mysql(mysql);
    else
      result= send_results(context, mysql, mysql_use_result);
  }

  mysql_close(&there);
  mysql_close(&here);
  return result;
}


/* old_handle(query): the same connection for all calls, which can not work */
static int test_old_handle(MYSQL_PSM_CONTEXT context)
{
  static MYSQL *mysql;
  char query[MAX_TEXT];

  if (!mysql)
  {
    mysql= mysql_init(NULL);
    if (!mysql_real_connect(mysql, 0, 0, 0, 0, 0, 0, 0))
      return report_mysql(mysql);
  }
  if (mysql_query(mysql, parameter(context, 0, query)))
  {
    report_mysql(mysql);
    mysql_close(mysql);
    mysql= NULL;
    return -1;
  }
  return send_results(context, mysql, mysql_store_result);
}


struct st_thread
{
  char socket[MAX_TEXT];
  char user[MAX_TEXT];
  char answer[MAX_TEXT];
};

static void *thread_main(void *arg)
{
  struct st_thread *thread= arg;
  MYSQL mysql;
  MYSQL_RES *res= NULL;
  MYSQL_ROW row;

  mysql_init(&mysql);
  if (mysql_real_connect(&mysql, 0, thread->user[0] ? thread->user : "root", "",
                         0, 0, thread->socket, 0) &&
      !mysql_query(&mysql, "SELECT CONNECTION_ID()") &&
      (res= mysql_store_result(&mysql)) && (row= mysql_fetch_row(res)))
    snprintf(thread->answer, MAX_TEXT, "%s", row[0]);
  else
    snprintf(thread->answer, MAX_TEXT, "%s", mysql_error(&mysql));
  mysql_free_result(res);
  mysql_close(&mysql);
  mysql_thread_end();
  return NULL;
}

/* thread(socket[, user]): another thread is not in the session */
static int test_thread(MYSQL_PSM_CONTEXT context)
{
  struct st_thread thread;
  pthread_t id;

  parameter(context, 0, thread.socket);
  parameter(context, 1, thread.user);
  if (pthread_create(&id, NULL, thread_main, &thread))
    return report("no thread");
  pthread_join(id, NULL);
  return context->cb->store_string(context, -1, thread.answer,
                                   strlen(thread.answer), NULL);
}


/* other(path): a library which has a client library of its own */
static int test_other(MYSQL_PSM_CONTEXT context)
{
  char path[MAX_TEXT];
  const char *(*connect)(void);
  void *library= dlopen(parameter(context, 0, path), RTLD_NOW | RTLD_LOCAL);
  const char *answer;
  int result;

  if (!library ||
      !(connect= (const char *(*)(void)) dlsym(library, "other_connect")))
    return report("no library");
  answer= connect();
  result= context->cb->store_string(context, -1, answer, strlen(answer), NULL);
  dlclose(library);
  return result;
}


/*
  at_find(): what @at_find was when the routine was looked up. The value is
  in the handle, which client_psm_execute() stores; this marks the routine.
*/
static int test_at_find(MYSQL_PSM_CONTEXT context __attribute__((unused)))
{
  return -1;
}


/*
  The lookup of at_find reads @at_find with SQL, in the caller's session:
  a language which loads its code may run SQL then, as Perl's modules do
*/
static int find_at_find(struct st_mysql_psmroutine *routine)
{
  MYSQL mysql;
  MYSQL_RES *res= NULL;
  MYSQL_ROW row;
  int result= -1;
  if (!mysql_init(&mysql))
    return report("Failed during call to mysql_init, should not happen");
  if (!mysql_real_connect(&mysql, 0, 0, 0, 0, 0, 0, 0) ||
      mysql_query(&mysql, "SELECT @at_find") ||
      !(res= mysql_store_result(&mysql)))
    result= report_mysql(&mysql);
  else if ((row= mysql_fetch_row(res)))
  {
    snprintf(routine->found, sizeof(routine->found), "%s",
             row[0] ? row[0] : "NULL");
    result= 0;
  }
  mysql_free_result(res);
  mysql_close(&mysql);
  return result;
}


static const struct
{
  const char *name;
  dispatch_ptr dispatch;
} routines[]=
{
  {"loopback", test_loopback},
  {"both", test_both},
  {"old_handle", test_old_handle},
  {"thread", test_thread},
  {"other", test_other},
  {"field_types", test_field_types},
  {"at_find", test_at_find}
};


static int client_psm_find(MYSQL_THD thd __attribute__((unused)),
                           MYSQL_PSM_ROUTINE *handle,
                           const char *name, size_t name_length,
                           const struct st_mysql_psm_param *params __attribute__((unused)),
                           int param_count __attribute__((unused)),
                           const struct st_mysql_psm_using *libs __attribute__((unused)),
                           int lib_count __attribute__((unused)))
{
  size_t i;
  for (i= 0; i < sizeof(routines) / sizeof(routines[0]); i++)
  {
    if (name_length == strlen(routines[i].name) &&
        !strncasecmp(name, routines[i].name, name_length) &&
        (*handle= (MYSQL_PSM_ROUTINE) calloc(1, sizeof(**handle))))
    {
      (*handle)->dispatch= routines[i].dispatch;
      if (routines[i].dispatch == test_at_find && find_at_find(*handle))
      {
        free(*handle);
        return -1;
      }
      return 0;
    }
  }
  return -1;
}


static int client_psm_release(MYSQL_THD thd __attribute__((unused)),
                              MYSQL_PSM_ROUTINE handle)
{
  free(handle);
  return 0;
}


static int client_psm_execute(MYSQL_PSM_ROUTINE handle,
                              MYSQL_PSM_CONTEXT context)
{
  if (handle->dispatch == test_at_find)
    return context->cb->store_string(context, -1, handle->found,
                                     strlen(handle->found), NULL);
  return handle->dispatch(context);
}


static struct st_mysql_psmlanguage client_psm_descriptor=
{
  MariaDB_PSM_INTERFACE_VERSION,
  NULL,
  PSM_FLAGS_FENCE_SUPPORTED,
  client_psm_find,
  NULL,
  NULL,
  client_psm_release,
  client_psm_execute,
  NULL,
  NULL
};


maria_declare_plugin(psm_client_example)
{
  MariaDB_PSM_PLUGIN,
  &client_psm_descriptor,
  "Client_Example",
  "Antony T Curtis",
  "PSM Language Demo with the client library",
  PLUGIN_LICENSE_GPL,
  NULL,
  NULL,
  0x0001,
  NULL,
  NULL,
  "0.1",
  MariaDB_PLUGIN_MATURITY_EXPERIMENTAL
}
maria_declare_plugin_end;


/*
  An ordinary UDF: client_session(socket) connects to localhost and returns the
  id of its session. It is not a routine, so it always has one of its own.
*/

my_bool client_session_init(UDF_INIT *init, UDF_ARGS *args, char *message);
long long client_session(UDF_INIT *init, UDF_ARGS *args, char *is_null,
                         char *error);

my_bool client_session_init(UDF_INIT *init, UDF_ARGS *args, char *message)
{
  init->maybe_null= 1;
  if (args->arg_count == 1 && args->arg_type[0] == STRING_RESULT)
    return 0;
  strcpy(message, "client_session(socket)");
  return 1;
}

long long client_session(UDF_INIT *init __attribute__((unused)),
                         UDF_ARGS *args, char *is_null,
                         char *error __attribute__((unused)))
{
  char name[256];
  long long id= 0;
  MYSQL mysql;

  if (!args->args[0] || args->lengths[0] >= sizeof(name) || !mysql_init(&mysql))
  {
    *is_null= 1;
    return 0;
  }
  memcpy(name, args->args[0], args->lengths[0]);
  name[args->lengths[0]]= 0;
  if (mysql_real_connect(&mysql, "localhost", "root", NULL, NULL, 0, name, 0))
    id= (long long) mysql_thread_id(&mysql);
  else
    *is_null= 1;
  mysql_close(&mysql);
  return id;
}
