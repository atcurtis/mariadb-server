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
  SQL from JavaScript: the connection to the caller's session and the
  native functions the prelude's Session and SqlResult are made of.

  The connection is the client library's, to the session of the caller, as
  a routine in C has it. It is opened at the first statement of a call of
  execute() and closed before execute() returns, in utf8mb4 whatever the
  caller's character set is.

  A statement is read to its end at once: every result set, kept by the
  client library, and its warnings. So a result does not need the
  connection after the statement, another statement can run while a result
  is still being read, and a result can outlive the call that made it. The
  rows are converted to JavaScript as they are fetched.
*/

/*
  The client library's functions, not the macros of the server's SQL
  service, which plugin.h would make of their names
*/
#define MYSQL_SERVICE_SQL
#include "quickjs_udf.h"
#include <mysql.h>
#include <errmsg.h>
#include <mysqld_error.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* One result set of a statement, or the status of one without */
struct js_set
{
  MYSQL_RES *res;               /* NULL: no rows */
  unsigned long long affected, insert_id;
};

struct js_warning
{
  char level[8];
  unsigned int code;
  char *message;
};

/* What query() gives: all that the statement sent */
struct js_result
{
  struct js_set *sets;
  unsigned int count;
  unsigned int current;         /* count: past the last one */
  unsigned int warning_count;
  struct js_warning *warnings;
  unsigned int warnings_read;
  double seconds;
};

static JSClassID result_class;


static void free_result(struct js_result *result)
{
  unsigned int i;
  if (!result)
    return;
  for (i= 0; i < result->count; i++)
    mysql_free_result(result->sets[i].res);
  for (i= 0; i < result->warnings_read; i++)
    free(result->warnings[i].message);
  free(result->warnings);
  free(result->sets);
  free(result);
}


static void result_finalizer(JSRuntime *rt __attribute__((unused)),
                             JSValue value)
{
  free_result((struct js_result *) JS_GetOpaque(value, result_class));
}


static JSClassDef result_def= { "NativeResult", result_finalizer, NULL,
                                NULL, NULL };


void js_sql_init(void)
{
  JS_NewClassID(&result_class);
}


int js_sql_runtime(JSRuntime *rt)
{
  return JS_NewClass(rt, result_class, &result_def);
}


void js_sql_close(struct js_session *session)
{
  if (session->mysql)
  {
    mysql_close(session->mysql);
    session->mysql= NULL;
  }
}


/* new SqlError(sqlState, message, code) of the prelude, thrown */
static JSValue throw_sql_error(JSContext *ctx, unsigned int code,
                               const char *sqlstate, const char *message)
{
  struct js_context *data= (struct js_context *) JS_GetContextOpaque(ctx);
  JSValue ctor= JS_GetPropertyStr(ctx, data->internal, "SqlError"), error;
  JSValue args[3];

  if (JS_IsException(ctor))
    return ctor;
  args[0]= JS_NewString(ctx, sqlstate);
  args[1]= JS_NewString(ctx, message);
  args[2]= JS_NewUint32(ctx, code);
  error= JS_CallConstructor(ctx, ctor, 3, (JSValueConst *) args);
  JS_FreeValue(ctx, args[0]);
  JS_FreeValue(ctx, args[1]);
  JS_FreeValue(ctx, ctor);
  if (JS_IsException(error))
    return error;
  return JS_Throw(ctx, error);
}


static JSValue throw_mysql(JSContext *ctx, MYSQL *mysql)
{
  return throw_sql_error(ctx, mysql_errno(mysql), mysql_sqlstate(mysql),
                         mysql_error(mysql));
}


/* The connection of the running call, opened at its first statement */
static MYSQL *connection(JSContext *ctx)
{
  struct js_session *session= (struct js_session *)
    JS_GetRuntimeOpaque(JS_GetRuntime(ctx));
  MYSQL *mysql;

  if (session->mysql)
    return session->mysql;
  if (!session->context)
  {
    JS_ThrowTypeError(ctx, "SQL can run only while a routine runs");
    return NULL;
  }
  if (!(mysql= mysql_init(NULL)))
  {
    JS_ThrowOutOfMemory(ctx);
    return NULL;
  }
  mysql_options(mysql, MYSQL_SET_CHARSET_NAME, "utf8mb4");
  if (!mysql_real_connect(mysql, NULL, NULL, NULL, NULL, 0, NULL,
                          CLIENT_MULTI_RESULTS))
  {
    throw_mysql(ctx, mysql);
    mysql_close(mysql);
    return NULL;
  }
  session->mysql= mysql;
  return mysql;
}


static struct js_result *result_of(JSContext *ctx, JSValueConst value)
{
  /* NULL, with a TypeError, also for one free() has freed */
  return (struct js_result *) JS_GetOpaque2(ctx, value, result_class);
}


/* SHOW WARNINGS after the statement; an error is the statement's too */
static int read_warnings(JSContext *ctx, MYSQL *mysql,
                         struct js_result *result)
{
  MYSQL_RES *res;
  MYSQL_ROW row;
  unsigned long long rows;

  if (mysql_query(mysql, "SHOW WARNINGS") || !(res= mysql_store_result(mysql)))
  {
    throw_mysql(ctx, mysql);
    return -1;
  }
  rows= mysql_num_rows(res);
  if (rows && !(result->warnings= (struct js_warning *)
                calloc((size_t) rows, sizeof(struct js_warning))))
  {
    mysql_free_result(res);
    JS_ThrowOutOfMemory(ctx);
    return -1;
  }
  while ((row= mysql_fetch_row(res)))
  {
    struct js_warning *w= &result->warnings[result->warnings_read];
    strncpy(w->level, row[0] ? row[0] : "", sizeof(w->level) - 1);
    w->code= row[1] ? (unsigned int) strtoul(row[1], NULL, 10) : 0;
    if (!(w->message= strdup(row[2] ? row[2] : "")))
    {
      mysql_free_result(res);
      JS_ThrowOutOfMemory(ctx);
      return -1;
    }
    result->warnings_read++;
  }
  mysql_free_result(res);
  return 0;
}


static int add_set(struct js_result *result, MYSQL *mysql, MYSQL_RES *res)
{
  struct js_set *sets= (struct js_set *)
    realloc(result->sets, (result->count + 1) * sizeof(*sets));
  if (!sets)
    return -1;
  result->sets= sets;
  sets[result->count].res= res;
  sets[result->count].affected= res ? 0 : mysql_affected_rows(mysql);
  sets[result->count].insert_id= mysql_insert_id(mysql);
  result->count++;
  return 0;
}


/* The first set with rows from from on, count if none */
static unsigned int with_rows(const struct js_result *result,
                              unsigned int from)
{
  while (from < result->count && !result->sets[from].res)
    from++;
  return from;
}


/* query(sql) → NativeResult */
static JSValue native_query(JSContext *ctx,
                            JSValueConst this_val __attribute__((unused)),
                            int argc, JSValueConst *argv)
{
  struct js_result *result;
  struct timespec start, end;
  const char *sql;
  size_t length;
  MYSQL *mysql;
  JSValue object;
  int status;

  if (argc < 1 || !(sql= JS_ToCStringLen(ctx, &length, argv[0])))
    return JS_EXCEPTION;
  if (!(mysql= connection(ctx)))
  {
    JS_FreeCString(ctx, sql);
    return JS_EXCEPTION;
  }
  if (!(result= (struct js_result *) calloc(1, sizeof(*result))))
  {
    JS_FreeCString(ctx, sql);
    return JS_ThrowOutOfMemory(ctx);
  }
  clock_gettime(CLOCK_MONOTONIC, &start);
  status= mysql_real_query(mysql, sql, (unsigned long) length);
  JS_FreeCString(ctx, sql);
  if (status)
    goto err_mysql;
  for (;;)
  {
    MYSQL_RES *res= mysql_store_result(mysql);
    if (!res && mysql_field_count(mysql))
      goto err_mysql;
    if (add_set(result, mysql, res))
    {
      mysql_free_result(res);
      goto err_memory;
    }
    if ((status= mysql_next_result(mysql)) > 0)
      goto err_mysql;
    if (status < 0)
      break;
  }
  clock_gettime(CLOCK_MONOTONIC, &end);
  result->seconds= (double) (end.tv_sec - start.tv_sec) +
                   (double) (end.tv_nsec - start.tv_nsec) / 1e9;
  result->warning_count= mysql_warning_count(mysql);
  if (result->warning_count && read_warnings(ctx, mysql, result))
    goto err;
  result->current= with_rows(result, 0);
  if (result->current == result->count)
    result->current= 0;

  object= JS_NewObjectClass(ctx, (int) result_class);
  if (JS_IsException(object))
    goto err;
  JS_SetOpaque(object, result);
  return object;

err_mysql:
  throw_mysql(ctx, mysql);
  goto err;
err_memory:
  JS_ThrowOutOfMemory(ctx);
err:
  /* What the statement still has to send is read and dropped */
  while (!mysql_next_result(mysql))
    mysql_free_result(mysql_store_result(mysql));
  free_result(result);
  return JS_EXCEPTION;
}


static int set_str(JSContext *ctx, JSValue object, const char *name,
                   const char *str, size_t length)
{
  return JS_SetPropertyStr(ctx, object, name,
                           js_new_string(ctx, str ? str : "", str ? length : 0,
                                         NULL)) < 0;
}


/* fields(r) → [{name, orgName, ...}] of the result set */
static JSValue native_fields(JSContext *ctx,
                             JSValueConst this_val __attribute__((unused)),
                             int argc, JSValueConst *argv)
{
  struct js_result *result= argc ? result_of(ctx, argv[0]) : NULL;
  MYSQL_RES *res;
  MYSQL_FIELD *fields;
  unsigned int i, count;
  JSValue array;

  if (!result)
    return JS_EXCEPTION;
  array= JS_NewArray(ctx);
  if (JS_IsException(array) || result->current >= result->count ||
      !(res= result->sets[result->current].res))
    return array;
  fields= mysql_fetch_fields(res);
  count= mysql_num_fields(res);
  for (i= 0; i < count; i++)
  {
    MYSQL_FIELD *f= &fields[i];
    MARIADB_CONST_STRING type, format;
    JSValue field= JS_NewObject(ctx);
    if (JS_IsException(field))
      goto err;
    if (JS_SetPropertyUint32(ctx, array, i, field) < 0)
      goto err;
    /* A column without names has no attributes at all */
    if (mariadb_field_attr(&type, f, MARIADB_FIELD_ATTR_DATA_TYPE_NAME))
      type.str= "", type.length= 0;
    if (mariadb_field_attr(&format, f, MARIADB_FIELD_ATTR_FORMAT_NAME))
      format.str= "", format.length= 0;
    if (set_str(ctx, field, "name", f->name, f->name_length) ||
        set_str(ctx, field, "orgName", f->org_name, f->org_name_length) ||
        set_str(ctx, field, "table", f->table, f->table_length) ||
        set_str(ctx, field, "orgTable", f->org_table, f->org_table_length) ||
        set_str(ctx, field, "schema", f->db, f->db_length) ||
        set_str(ctx, field, "typeName", type.str, type.length) ||
        set_str(ctx, field, "format", format.str, format.length) ||
        JS_SetPropertyStr(ctx, field, "type", JS_NewInt32(ctx, f->type)) < 0 ||
        JS_SetPropertyStr(ctx, field, "length",
                          JS_NewInt64(ctx, (int64_t) f->length)) < 0 ||
        JS_SetPropertyStr(ctx, field, "decimals",
                          JS_NewUint32(ctx, f->decimals)) < 0 ||
        JS_SetPropertyStr(ctx, field, "charsetnr",
                          JS_NewUint32(ctx, f->charsetnr)) < 0 ||
        JS_SetPropertyStr(ctx, field, "flags",
                          JS_NewUint32(ctx, f->flags)) < 0)
      goto err;
  }
  return array;

err:
  JS_FreeValue(ctx, array);
  return JS_EXCEPTION;
}


/* What js_from_sql() needs to know of a column beyond its type */
static unsigned int field_flags(MYSQL_FIELD *field)
{
  MARIADB_CONST_STRING format;
  unsigned int flags= 0;
  if (field->flags & UNSIGNED_FLAG)
    flags|= JS_TYPE_UNSIGNED;
  if (field->flags & SET_FLAG)
    flags|= JS_TYPE_SET;
  if (!mariadb_field_attr(&format, field, MARIADB_FIELD_ATTR_FORMAT_NAME) &&
      format.length == 4 && !memcmp(format.str, "json", 4))
    flags|= JS_TYPE_JSON;
  return flags;
}


/* fetch(r) → [values] of the next row, null after the last */
static JSValue native_fetch(JSContext *ctx,
                            JSValueConst this_val __attribute__((unused)),
                            int argc, JSValueConst *argv)
{
  struct js_result *result= argc ? result_of(ctx, argv[0]) : NULL;
  MYSQL_PSM_CONTEXT context= js_current(ctx);
  MYSQL_RES *res;
  MYSQL_FIELD *fields;
  MYSQL_ROW row;
  unsigned long *lengths;
  unsigned int i, count;
  JSValue array;

  if (!result)
    return JS_EXCEPTION;
  if (result->current >= result->count ||
      !(res= result->sets[result->current].res) ||
      !(row= mysql_fetch_row(res)))
    return JS_NULL;
  lengths= mysql_fetch_lengths(res);
  fields= mysql_fetch_fields(res);
  count= mysql_num_fields(res);
  array= JS_NewArray(ctx);
  if (JS_IsException(array))
    return array;
  for (i= 0; i < count; i++)
  {
    JSValue value;
    if (!row[i])
      value= JS_NULL;
    else
      value= js_from_sql(ctx, fields[i].type, field_flags(&fields[i]),
                         row[i], lengths[i],
                         fields[i].charsetnr == 63 && context ?
                         context->binary : NULL,
                         &js_default_options);
    if (JS_IsException(value) || JS_SetPropertyUint32(ctx, array, i, value) < 0)
    {
      JS_FreeValue(ctx, array);
      return JS_EXCEPTION;
    }
  }
  return array;
}


/* next(r) → whether there is another result set with rows */
static JSValue native_next(JSContext *ctx,
                           JSValueConst this_val __attribute__((unused)),
                           int argc, JSValueConst *argv)
{
  struct js_result *result= argc ? result_of(ctx, argv[0]) : NULL;
  if (!result)
    return JS_EXCEPTION;
  if (result->current < result->count)
    result->current= with_rows(result, result->current + 1);
  return JS_NewBool(ctx, result->current < result->count);
}


/* info(r) → {hasData, affected, insertId, warningCount, seconds} */
static JSValue native_info(JSContext *ctx,
                           JSValueConst this_val __attribute__((unused)),
                           int argc, JSValueConst *argv)
{
  struct js_result *result= argc ? result_of(ctx, argv[0]) : NULL;
  const struct js_set *set, *last;
  unsigned long long affected= 0;
  unsigned int i;
  JSValue info;

  if (!result)
    return JS_EXCEPTION;
  last= &result->sets[result->count - 1];
  set= result->current < result->count ? &result->sets[result->current] : NULL;
  /* All the statement changed, as for the statements of a CALL */
  for (i= 0; i < result->count; i++)
    if (!result->sets[i].res && result->sets[i].affected != (unsigned long long) -1)
      affected+= result->sets[i].affected;
  info= JS_NewObject(ctx);
  if (JS_IsException(info) ||
      JS_SetPropertyStr(ctx, info, "hasData",
                        JS_NewBool(ctx, set && set->res)) < 0 ||
      JS_SetPropertyStr(ctx, info, "affected",
                        JS_NewInt64(ctx, (int64_t) affected)) < 0 ||
      JS_SetPropertyStr(ctx, info, "insertId",
                        JS_NewInt64(ctx, (int64_t) last->insert_id)) < 0 ||
      JS_SetPropertyStr(ctx, info, "warningCount",
                        JS_NewUint32(ctx, result->warning_count)) < 0 ||
      JS_SetPropertyStr(ctx, info, "seconds",
                        JS_NewFloat64(ctx, result->seconds)) < 0)
  {
    JS_FreeValue(ctx, info);
    return JS_EXCEPTION;
  }
  return info;
}


/* warnings(r) → [{level, code, message}] */
static JSValue native_warnings(JSContext *ctx,
                               JSValueConst this_val __attribute__((unused)),
                               int argc, JSValueConst *argv)
{
  struct js_result *result= argc ? result_of(ctx, argv[0]) : NULL;
  JSValue array;
  unsigned int i;

  if (!result)
    return JS_EXCEPTION;
  array= JS_NewArray(ctx);
  for (i= 0; !JS_IsException(array) && i < result->warnings_read; i++)
  {
    const struct js_warning *w= &result->warnings[i];
    JSValue warning= JS_NewObject(ctx);
    if (JS_IsException(warning) ||
        JS_SetPropertyUint32(ctx, array, i, warning) < 0 ||
        set_str(ctx, warning, "level", w->level, strlen(w->level)) ||
        JS_SetPropertyStr(ctx, warning, "code", JS_NewUint32(ctx, w->code)) < 0 ||
        set_str(ctx, warning, "message", w->message, strlen(w->message)))
    {
      JS_FreeValue(ctx, array);
      return JS_EXCEPTION;
    }
  }
  return array;
}


/* free(r): what it keeps is freed now, not when it is collected */
static JSValue native_free(JSContext *ctx,
                           JSValueConst this_val __attribute__((unused)),
                           int argc, JSValueConst *argv)
{
  struct js_result *result= argc ? (struct js_result *)
    JS_GetOpaque2(ctx, argv[0], result_class) : NULL;
  if (!result)
    return JS_EXCEPTION;
  JS_SetOpaque(argv[0], NULL);
  free_result(result);
  return JS_UNDEFINED;
}


static const JSCFunctionListEntry sql_natives[]=
{
  JS_CFUNC_DEF("query", 1, native_query),
  JS_CFUNC_DEF("fields", 1, native_fields),
  JS_CFUNC_DEF("fetch", 1, native_fetch),
  JS_CFUNC_DEF("next", 1, native_next),
  JS_CFUNC_DEF("info", 1, native_info),
  JS_CFUNC_DEF("warnings", 1, native_warnings),
  JS_CFUNC_DEF("free", 1, native_free)
};


void js_sql_natives(JSContext *ctx, JSValue native)
{
  JS_SetPropertyFunctionList(ctx, native, sql_natives,
                             (int) (sizeof(sql_natives) /
                                    sizeof(sql_natives[0])));
}
