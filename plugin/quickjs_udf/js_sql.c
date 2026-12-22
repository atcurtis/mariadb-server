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
  native functions the prelude's Session, SqlResult and PreparedStatement
  are made of.

  The connection is the client library's, to the session of the caller, as
  a routine in C has it. It is opened at the first statement of a call of
  execute() and closed before execute() returns, in utf8mb4 whatever the
  caller's character set is. A statement can run in another character set:
  the client and connection character sets are set for it, and its text and
  its string parameters are converted into it by the client library.
  Results are always in utf8mb4.

  A statement is read to its end at once: every result set and its
  warnings, the rows of a query kept by the client library, those of a
  prepared statement copied as text. So a result does not need the
  connection after the statement, another statement can run while a result
  is still being read, and a result can outlive the call that made it. The
  rows are converted to JavaScript as they are fetched, each column by its
  type.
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
#include <ctype.h>
#include <iconv.h>
#include <errno.h>
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define BINARY_CHARSET 63

/* A column, copied: the client library's belong to the statement */
struct js_field
{
  char *name, *org_name, *table, *org_table, *db, *type_name, *format;
  int type;
  unsigned int flags, decimals, charsetnr;
  unsigned long length;
};

/*
  One result set of a statement, or the status of one without. The rows of
  a prepared statement are each one block: the lengths of the values, -1
  for NULL, then the values.
*/
struct js_set
{
  struct js_field *fields;      /* NULL for no columns */
  unsigned int field_count;
  MYSQL_RES *res;               /* the rows of a query */
  char **rows;                  /* of a prepared statement */
  unsigned long long row_count, next_row;
  unsigned long long affected, insert_id;
};

struct js_warning
{
  char level[8];
  unsigned int code;
  char *message;
};

/* What a statement gives: all that it sent */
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

/* A prepared statement; the client library frees it with its connection */
struct js_stmt
{
  MYSQL_STMT *stmt;
  unsigned long param_count;
};

static JSClassID result_class, stmt_class;


static void free_fields(struct js_field *fields, unsigned int count)
{
  unsigned int i;
  for (i= 0; fields && i < count; i++)
  {
    free(fields[i].name);
    free(fields[i].org_name);
    free(fields[i].table);
    free(fields[i].org_table);
    free(fields[i].db);
    free(fields[i].type_name);
    free(fields[i].format);
  }
  free(fields);
}


static char *copy_text(const char *str, size_t length)
{
  char *to= (char *) malloc(length + 1);
  if (to)
  {
    if (length)
      memcpy(to, str, length);
    to[length]= 0;
  }
  return to;
}


/* The columns of res into the set; non-zero when out of memory */
static int copy_fields(struct js_set *set, MYSQL_RES *res)
{
  unsigned int i, count= mysql_num_fields(res);
  MYSQL_FIELD *fields= mysql_fetch_fields(res);

  if (!(set->fields= (struct js_field *) calloc(count + 1,
                                                sizeof(struct js_field))))
    return -1;
  set->field_count= count;
  for (i= 0; i < count; i++)
  {
    MYSQL_FIELD *f= &fields[i];
    struct js_field *to= &set->fields[i];
    MARIADB_CONST_STRING type, format;
    /* A column without names has no attributes at all */
    if (mariadb_field_attr(&type, f, MARIADB_FIELD_ATTR_DATA_TYPE_NAME))
      type.str= "", type.length= 0;
    if (mariadb_field_attr(&format, f, MARIADB_FIELD_ATTR_FORMAT_NAME))
      format.str= "", format.length= 0;
    to->type= f->type;
    to->flags= f->flags;
    to->decimals= f->decimals;
    to->charsetnr= f->charsetnr;
    to->length= f->length;
    if (!(to->name= copy_text(f->name, f->name_length)) ||
        !(to->org_name= copy_text(f->org_name, f->org_name_length)) ||
        !(to->table= copy_text(f->table, f->table_length)) ||
        !(to->org_table= copy_text(f->org_table, f->org_table_length)) ||
        !(to->db= copy_text(f->db, f->db_length)) ||
        !(to->type_name= copy_text(type.str, type.length)) ||
        !(to->format= copy_text(format.str, format.length)))
      return -1;
  }
  return 0;
}


static void free_set(struct js_set *set)
{
  unsigned long long i;
  for (i= 0; set->rows && i < set->row_count; i++)
    free(set->rows[i]);
  free(set->rows);
  mysql_free_result(set->res);
  free_fields(set->fields, set->field_count);
}


static void free_result(struct js_result *result)
{
  unsigned int i;
  if (!result)
    return;
  for (i= 0; i < result->count; i++)
    free_set(&result->sets[i]);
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


static void free_stmt(struct js_stmt *stmt)
{
  if (stmt)
  {
    mysql_stmt_close(stmt->stmt);
    free(stmt);
  }
}


static void stmt_finalizer(JSRuntime *rt __attribute__((unused)),
                           JSValue value)
{
  free_stmt((struct js_stmt *) JS_GetOpaque(value, stmt_class));
}


static JSClassDef result_def= { "NativeResult", result_finalizer, NULL,
                                NULL, NULL };
static JSClassDef stmt_def= { "NativeStatement", stmt_finalizer, NULL,
                              NULL, NULL };


void js_sql_init(void)
{
  JS_NewClassID(&result_class);
  JS_NewClassID(&stmt_class);
}


int js_sql_runtime(JSRuntime *rt)
{
  return JS_NewClass(rt, result_class, &result_def) ||
         JS_NewClass(rt, stmt_class, &stmt_def);
}


void js_sql_close(struct js_session *session)
{
  if (session->mysql)
  {
    mysql_close(session->mysql);
    session->mysql= NULL;
  }
}


static struct js_session *session_of(JSContext *ctx)
{
  return (struct js_session *) JS_GetRuntimeOpaque(JS_GetRuntime(ctx));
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


static JSValue throw_stmt(JSContext *ctx, MYSQL_STMT *stmt)
{
  return throw_sql_error(ctx, mysql_stmt_errno(stmt),
                         mysql_stmt_sqlstate(stmt), mysql_stmt_error(stmt));
}


/*
  A callback has set an error in the session: an exception which is not
  reported again
*/
static JSValue throw_server_error(JSContext *ctx)
{
  session_of(ctx)->server_error= 1;
  return JS_ThrowInternalError(ctx, "the statement failed");
}


/* The connection of the running call, opened at its first statement */
static MYSQL *connection(JSContext *ctx)
{
  struct js_session *session= session_of(ctx);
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


typedef MARIADB_CHARSET_INFO js_charset;

/* SET of the character sets the text of a statement is in */
static int set_client_charset(MYSQL *mysql, const char *name)
{
  char sql[128];
  snprintf(sql, sizeof(sql), "SET character_set_client= %s, "
           "character_set_connection= %s", name, name);
  return mysql_query(mysql, sql);
}


/*
  The character set a statement runs in: name is a String, or undefined for
  utf8mb4. *cs is NULL for utf8mb4. Non-zero with an exception.
*/
static int begin_charset(JSContext *ctx, MYSQL *mysql, JSValueConst name,
                         js_charset **cs)
{
  const char *text, *pos;
  int failed= 0;

  *cs= NULL;
  if (JS_IsUndefined(name) || JS_IsNull(name))
    return 0;
  if (!(text= JS_ToCString(ctx, name)))
    return -1;
  /* A name only, as it goes into the text of a SET */
  for (pos= text; *pos && (isalnum((unsigned char) *pos) || *pos == '_'); pos++)
    ;
  if (*pos || pos == text || pos - text > 32 ||
      !mariadb_get_charset_by_name(text) ||
      !*mariadb_get_charset_by_name(text)->encoding)
  {
    JS_ThrowTypeError(ctx, "unknown character set: %s", text);
    failed= -1;
  }
  else if (strcmp(text, "utf8mb4"))
  {
    if (set_client_charset(mysql, text))
    {
      throw_mysql(ctx, mysql);
      failed= -1;
    }
    else
      *cs= mariadb_get_charset_by_name(text);
  }
  JS_FreeCString(ctx, text);
  return failed;
}


/* Back to utf8mb4 after a statement in another character set */
static void end_charset(MYSQL *mysql, js_charset *cs)
{
  if (cs)
    set_client_charset(mysql, "utf8mb4");
}


/* Text into the statement's character set: malloc()ed, NULL on failure */
static char *statement_text(JSContext *ctx, JSValueConst value,
                            js_charset *cs, size_t *length)
{
  size_t utf8_length;
  const char *utf8= JS_ToCStringLen(ctx, &utf8_length, value);
  char *text;

  if (!utf8)
    return NULL;
  if (cs)
  {
    /* iconv() of the C library, with the name the client library has */
    size_t from_left= utf8_length, size= utf8_length * cs->char_maxlen + 1;
    size_t to_left= size;
    char *from= (char *) utf8, *to;
    iconv_t conv= iconv_open(cs->encoding, "UTF-8");
    if (conv == (iconv_t) -1)
    {
      JS_ThrowTypeError(ctx, "the character set %s can not be converted to",
                        cs->csname);
      JS_FreeCString(ctx, utf8);
      return NULL;
    }
    if ((text= to= (char *) malloc(size)))
    {
      if (iconv(conv, &from, &from_left, &to, &to_left) == (size_t) -1)
      {
        free(text);
        iconv_close(conv);
        JS_ThrowRangeError(ctx, "the text has a character which %s does not",
                           cs->csname);
        JS_FreeCString(ctx, utf8);
        return NULL;
      }
      *length= size - to_left;
    }
    iconv_close(conv);
  }
  else if ((text= (char *) malloc(utf8_length + 1)))
  {
    memcpy(text, utf8, utf8_length + 1);
    *length= utf8_length;
  }
  JS_FreeCString(ctx, utf8);
  if (!text)
    JS_ThrowOutOfMemory(ctx);
  return text;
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


/* The set is the result's then, also on failure */
static int add_set(struct js_result *result, const struct js_set *set)
{
  struct js_set *sets= (struct js_set *)
    realloc(result->sets, (result->count + 1) * sizeof(*sets));
  if (!sets)
  {
    struct js_set copy= *set;
    free_set(&copy);
    return -1;
  }
  result->sets= sets;
  sets[result->count++]= *set;
  return 0;
}


/* The first set with columns from from on, count if none */
static unsigned int with_rows(const struct js_result *result,
                              unsigned int from)
{
  while (from < result->count && !result->sets[from].fields)
    from++;
  return from;
}


static double since(const struct timespec *start)
{
  struct timespec end;
  clock_gettime(CLOCK_MONOTONIC, &end);
  return (double) (end.tv_sec - start->tv_sec) +
         (double) (end.tv_nsec - start->tv_nsec) / 1e9;
}


/* The end of a statement: its warnings, and the result as an object */
static JSValue finish(JSContext *ctx, MYSQL *mysql, struct js_result *result,
                      const struct timespec *start)
{
  JSValue object;

  result->seconds= since(start);
  result->warning_count= mysql_warning_count(mysql);
  if (result->warning_count && read_warnings(ctx, mysql, result))
  {
    free_result(result);
    return JS_EXCEPTION;
  }
  result->current= with_rows(result, 0);
  if (result->current == result->count)
    result->current= 0;
  object= JS_NewObjectClass(ctx, (int) result_class);
  if (JS_IsException(object))
  {
    free_result(result);
    return object;
  }
  JS_SetOpaque(object, result);
  return object;
}


/* query(sql, charsetName) → NativeResult */
static JSValue native_query(JSContext *ctx,
                            JSValueConst this_val __attribute__((unused)),
                            int argc, JSValueConst *argv)
{
  js_charset *cs;
  struct js_result *result;
  struct timespec start;
  char *sql;
  size_t length;
  MYSQL *mysql;
  JSValue object;
  int status;

  if (argc < 2)
    return JS_ThrowTypeError(ctx, "query(sql, charsetName)");
  if (!(mysql= connection(ctx)) || begin_charset(ctx, mysql, argv[1], &cs))
    return JS_EXCEPTION;
  if (!(sql= statement_text(ctx, argv[0], cs, &length)))
  {
    end_charset(mysql, cs);
    return JS_EXCEPTION;
  }
  if (!(result= (struct js_result *) calloc(1, sizeof(*result))))
  {
    free(sql);
    end_charset(mysql, cs);
    return JS_ThrowOutOfMemory(ctx);
  }
  clock_gettime(CLOCK_MONOTONIC, &start);
  status= mysql_real_query(mysql, sql, (unsigned long) length);
  free(sql);
  if (status)
    goto err_mysql;
  for (;;)
  {
    struct js_set set;
    memset(&set, 0, sizeof(set));
    set.res= mysql_store_result(mysql);
    if (!set.res && mysql_field_count(mysql))
      goto err_mysql;
    if (set.res && copy_fields(&set, set.res))
    {
      free_set(&set);
      goto err_memory;
    }
    set.affected= set.res ? 0 : mysql_affected_rows(mysql);
    set.insert_id= mysql_insert_id(mysql);
    if (add_set(result, &set))
      goto err_memory;
    if ((status= mysql_next_result(mysql)) > 0)
      goto err_mysql;
    if (status < 0)
      break;
  }
  object= finish(ctx, mysql, result, &start);
  end_charset(mysql, cs);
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
  end_charset(mysql, cs);
  return JS_EXCEPTION;
}


static struct js_stmt *stmt_of(JSContext *ctx, JSValueConst value)
{
  struct js_stmt *stmt= (struct js_stmt *)
    JS_GetOpaque2(ctx, value, stmt_class);
  if (stmt && !stmt->stmt->mysql)
  {
    JS_ThrowTypeError(ctx, "the connection of the prepared statement has "
                      "closed: a statement lasts as long as its call");
    return NULL;
  }
  return stmt;
}


/* prepare(sql, charsetName) → NativeStatement */
static JSValue native_prepare(JSContext *ctx,
                              JSValueConst this_val __attribute__((unused)),
                              int argc, JSValueConst *argv)
{
  js_charset *cs;
  struct js_stmt *stmt;
  my_bool update= 1;
  char *sql;
  size_t length;
  MYSQL *mysql;
  JSValue object;

  if (argc < 2)
    return JS_ThrowTypeError(ctx, "prepare(sql, charsetName)");
  if (!(mysql= connection(ctx)) || begin_charset(ctx, mysql, argv[1], &cs))
    return JS_EXCEPTION;
  if (!(sql= statement_text(ctx, argv[0], cs, &length)))
  {
    end_charset(mysql, cs);
    return JS_EXCEPTION;
  }
  if (!(stmt= (struct js_stmt *) calloc(1, sizeof(*stmt))) ||
      !(stmt->stmt= mysql_stmt_init(mysql)))
  {
    free(stmt);
    free(sql);
    end_charset(mysql, cs);
    return JS_ThrowOutOfMemory(ctx);
  }
  /* The rows are copied as text: the lengths size the buffers */
  mysql_stmt_attr_set(stmt->stmt, STMT_ATTR_UPDATE_MAX_LENGTH, &update);
  if (mysql_stmt_prepare(stmt->stmt, sql, (unsigned long) length))
  {
    throw_stmt(ctx, stmt->stmt);
    free(sql);
    free_stmt(stmt);
    end_charset(mysql, cs);
    return JS_EXCEPTION;
  }
  free(sql);
  end_charset(mysql, cs);
  stmt->param_count= mysql_stmt_param_count(stmt->stmt);
  object= JS_NewObjectClass(ctx, (int) stmt_class);
  if (JS_IsException(object))
  {
    free_stmt(stmt);
    return object;
  }
  JS_SetOpaque(object, stmt);
  return object;
}


/* paramCount(s) */
static JSValue native_param_count(JSContext *ctx,
                                  JSValueConst this_val __attribute__((unused)),
                                  int argc, JSValueConst *argv)
{
  struct js_stmt *stmt= argc ? stmt_of(ctx, argv[0]) : NULL;
  if (!stmt)
    return JS_EXCEPTION;
  return JS_NewUint32(ctx, (uint32_t) stmt->param_count);
}


/* What a bound value keeps until the statement has run */
struct js_bound
{
  union
  {
    long long integer;
    double real;
    MYSQL_TIME time;
  } value;
  char *text;                   /* malloc()ed */
  const char *js_text;          /* of JS_ToCStringLen() */
  JSValue keep;                 /* the ArrayBuffer of bytes */
  char is_null;
};


static void free_bound(JSContext *ctx, struct js_bound *bound, size_t count)
{
  size_t i;
  for (i= 0; i < count; i++)
  {
    free(bound[i].text);
    JS_FreeCString(ctx, bound[i].js_text);
    JS_FreeValue(ctx, bound[i].keep);
  }
  free(bound);
}


/* A string value, in the statement's character set */
static int bind_text(JSContext *ctx, JSValueConst value,
                     js_charset *cs, MYSQL_BIND *bind,
                     struct js_bound *bound)
{
  size_t length;
  if (!(bound->text= statement_text(ctx, value, cs, &length)))
    return -1;
  bind->buffer_type= MYSQL_TYPE_STRING;
  bind->buffer= bound->text;
  bind->buffer_length= (unsigned long) length;
  return 0;
}


/* A helper's result, freed; JS_UNDEFINED if it is not that kind */
static JSValue ask(JSContext *ctx, const char *name, JSValueConst value)
{
  return js_helper(ctx, name, value);
}


/*
  A value of JavaScript into a parameter, by its type: null and undefined
  NULL, a boolean or an integral Number an integer, other Numbers a
  double, a BigInt an integer, unsigned above 2^63-1, a String a string, a
  Date a DATETIME in the session's time zone, bytes a BLOB, a Set its
  members, other objects JSON.
*/
static int bind_value(JSContext *ctx, JSValueConst value,
                      js_charset *cs, MYSQL_BIND *bind,
                      struct js_bound *bound)
{
  int tag= JS_VALUE_GET_NORM_TAG(value);
  JSValue other;

  memset(bind, 0, sizeof(*bind));
  bind->is_null= &bound->is_null;
  if (JS_IsNull(value) || JS_IsUndefined(value))
  {
    bind->buffer_type= MYSQL_TYPE_NULL;
    bound->is_null= 1;
    return 0;
  }
  if (JS_IsBool(value))
  {
    bound->value.integer= JS_ToBool(ctx, value);
    bind->buffer_type= MYSQL_TYPE_LONGLONG;
    bind->buffer= &bound->value.integer;
    return 0;
  }
  if (JS_IsNumber(value))
  {
    double d;
    if (JS_ToFloat64(ctx, &d, value))
      return -1;
    if (d == floor(d) && fabs(d) < 9223372036854775808.0)
    {
      bound->value.integer= (long long) d;
      bind->buffer_type= MYSQL_TYPE_LONGLONG;
      bind->buffer= &bound->value.integer;
    }
    else
    {
      bound->value.real= d;
      bind->buffer_type= MYSQL_TYPE_DOUBLE;
      bind->buffer= &bound->value.real;
    }
    return 0;
  }
  if (tag == JS_TAG_BIG_INT || tag == JS_TAG_SHORT_BIG_INT)
  {
    int is_unsigned, res= js_bigint_bits(ctx, value, &bound->value.integer,
                                         &is_unsigned);
    if (res < 0)
      return -1;
    if (res)
    {
      JS_ThrowRangeError(ctx, "the BigInt does not fit in 64 bits");
      return -1;
    }
    bind->is_unsigned= is_unsigned;
    bind->buffer_type= MYSQL_TYPE_LONGLONG;
    bind->buffer= &bound->value.integer;
    return 0;
  }
  if (JS_IsString(value))
    return bind_text(ctx, value, cs, bind, bound);
  if (JS_IsFunction(ctx, value) || JS_IsSymbol(value))
  {
    JS_ThrowTypeError(ctx, "a %s can not be bound",
                      JS_IsSymbol(value) ? "symbol" : "function");
    return -1;
  }

  /* An object */
  other= ask(ctx, "dateTime", value);
  if (JS_IsException(other))
    return -1;
  if (JS_IsNumber(other))
  {
    double ms;
    long long seconds;
    unsigned long micro;
    MYSQL_PSM_CONTEXT context= js_current(ctx);
    JS_ToFloat64(ctx, &ms, other);
    if (!isfinite(ms))
    {
      JS_ThrowRangeError(ctx, "an invalid Date can not be bound");
      return -1;
    }
    seconds= (long long) floor(ms / 1000);
    micro= (unsigned long) ((ms - (double) seconds * 1000) * 1000);
    if (context->cb->seconds_to_time(context, seconds, micro,
                                     &bound->value.time))
    {
      JS_ThrowRangeError(ctx, "the Date is not a time SQL can hold");
      return -1;
    }
    bind->buffer_type= MYSQL_TYPE_DATETIME;
    bind->buffer= &bound->value.time;
    return 0;
  }
  other= ask(ctx, "bytes", value);
  if (JS_IsException(other))
    return -1;
  if (!JS_IsUndefined(other))
  {
    size_t size;
    uint8_t *data= JS_GetArrayBuffer(ctx, &size, other);
    if (!data && size)
    {
      JS_FreeValue(ctx, other);
      return -1;
    }
    bound->keep= other;
    bind->buffer_type= MYSQL_TYPE_BLOB;
    bind->buffer= data;
    bind->buffer_length= (unsigned long) size;
    return 0;
  }
  other= ask(ctx, "setText", value);
  if (JS_IsException(other))
    return -1;
  if (JS_IsUndefined(other) && JS_IsException(other= ask(ctx, "jsonText", value)))
    return -1;
  {
    int failed= bind_text(ctx, other, cs, bind, bound);
    JS_FreeValue(ctx, other);
    return failed;
  }
}


/*
  The rows of the result set of a statement, copied as text: each row one
  block of the lengths, then the values
*/
/*
  Integers and floating point numbers of a prepared statement's row are
  kept as the binary protocol sends them, 8 bytes of a long long or a
  double, so they never go through text: JS_BINARY_INTEGER or
  JS_BINARY_DOUBLE, else 0 for a column kept as its text
*/
#define JS_BINARY_INTEGER 1
#define JS_BINARY_DOUBLE 2

static int binary_kind(int field_type)
{
  switch (field_type) {
  case MYSQL_TYPE_TINY: case MYSQL_TYPE_SHORT: case MYSQL_TYPE_INT24:
  case MYSQL_TYPE_LONG: case MYSQL_TYPE_LONGLONG: case MYSQL_TYPE_YEAR:
    return JS_BINARY_INTEGER;
  case MYSQL_TYPE_FLOAT: case MYSQL_TYPE_DOUBLE:
    return JS_BINARY_DOUBLE;
  default:
    return 0;
  }
}


static int copy_rows(JSContext *ctx, MYSQL_STMT *stmt, struct js_set *set,
                     MYSQL_RES *meta)
{
  unsigned int i, count= mysql_num_fields(meta);
  MYSQL_FIELD *fields= mysql_fetch_fields(meta);
  MYSQL_BIND *bind= NULL;
  unsigned long *lengths= NULL;
  my_bool *nulls= NULL;
  char **buffers= NULL;
  int status, failed= -1;

  if (mysql_stmt_store_result(stmt))
  {
    throw_stmt(ctx, stmt);
    return -1;
  }
  set->row_count= mysql_stmt_num_rows(stmt);
  if (!(bind= (MYSQL_BIND *) calloc(count + 1, sizeof(*bind))) ||
      !(lengths= (unsigned long *) calloc(count + 1, sizeof(*lengths))) ||
      !(nulls= (my_bool *) calloc(count + 1, sizeof(*nulls))) ||
      !(buffers= (char **) calloc(count + 1, sizeof(*buffers))) ||
      !(set->rows= (char **) calloc((size_t) set->row_count + 1,
                                    sizeof(char *))))
    goto memory;
  for (i= 0; i < count; i++)
  {
    unsigned long size= fields[i].max_length > 64 ? fields[i].max_length : 64;
    if (!(buffers[i]= (char *) malloc(size + 1)))
      goto memory;
    switch (binary_kind(fields[i].type)) {
    case JS_BINARY_INTEGER:
      bind[i].buffer_type= MYSQL_TYPE_LONGLONG;
      bind[i].is_unsigned= (fields[i].flags & UNSIGNED_FLAG) != 0;
      break;
    case JS_BINARY_DOUBLE:
      bind[i].buffer_type= MYSQL_TYPE_DOUBLE;
      break;
    default:
      bind[i].buffer_type= MYSQL_TYPE_STRING;
    }
    bind[i].buffer= buffers[i];
    bind[i].buffer_length= size + 1;
    bind[i].length= &lengths[i];
    bind[i].is_null= &nulls[i];
  }
  if (mysql_stmt_bind_result(stmt, bind))
  {
    throw_stmt(ctx, stmt);
    goto end;
  }
  set->row_count= 0;
  while (!(status= mysql_stmt_fetch(stmt)) || status == MYSQL_DATA_TRUNCATED)
  {
    size_t size= count * sizeof(unsigned long);
    unsigned long *block_lengths;
    char *block, *to;
    for (i= 0; i < count; i++)
    {
      if (bind[i].buffer_type != MYSQL_TYPE_STRING)
        lengths[i]= 8;
      else if (!nulls[i] && lengths[i] >= bind[i].buffer_length)
      {
        /* Longer than the buffer: read again with one big enough */
        char *bigger= (char *) realloc(buffers[i], lengths[i] + 1);
        if (!bigger)
          goto memory;
        buffers[i]= bigger;
        bind[i].buffer= bigger;
        bind[i].buffer_length= lengths[i] + 1;
        if (mysql_stmt_fetch_column(stmt, &bind[i], i, 0))
        {
          throw_stmt(ctx, stmt);
          goto end;
        }
      }
      if (!nulls[i])
        size+= lengths[i];
    }
    if (!(block= (char *) malloc(size + 1)))
      goto memory;
    block_lengths= (unsigned long *) block;
    to= block + count * sizeof(unsigned long);
    for (i= 0; i < count; i++)
    {
      block_lengths[i]= nulls[i] ? (unsigned long) -1 : lengths[i];
      if (!nulls[i])
      {
        memcpy(to, buffers[i], lengths[i]);
        to+= lengths[i];
      }
    }
    set->rows[set->row_count++]= block;
  }
  if (status != MYSQL_NO_DATA)
  {
    throw_stmt(ctx, stmt);
    goto end;
  }
  failed= 0;
  goto end;

memory:
  JS_ThrowOutOfMemory(ctx);
end:
  mysql_stmt_free_result(stmt);
  for (i= 0; buffers && i < count; i++)
    free(buffers[i]);
  free(buffers);
  free(nulls);
  free(lengths);
  free(bind);
  return failed;
}


/* execute(s, [values], charsetName) → NativeResult */
static JSValue native_execute(JSContext *ctx,
                              JSValueConst this_val __attribute__((unused)),
                              int argc, JSValueConst *argv)
{
  struct js_stmt *stmt= argc >= 3 ? stmt_of(ctx, argv[0]) : NULL;
  js_charset *cs;
  struct js_result *result= NULL;
  struct js_bound *bound= NULL;
  MYSQL_BIND *bind= NULL;
  struct timespec start;
  MYSQL *mysql;
  unsigned long i, count;
  int status;

  if (!stmt)
    return JS_EXCEPTION;
  mysql= stmt->stmt->mysql;
  count= stmt->param_count;
  if (begin_charset(ctx, mysql, argv[2], &cs))
    return JS_EXCEPTION;
  if (!(bind= (MYSQL_BIND *) calloc(count + 1, sizeof(*bind))) ||
      !(bound= (struct js_bound *) calloc(count + 1, sizeof(*bound))) ||
      !(result= (struct js_result *) calloc(1, sizeof(*result))))
  {
    JS_ThrowOutOfMemory(ctx);
    goto err;
  }
  for (i= 0; i < count; i++)
    bound[i].keep= JS_UNDEFINED;
  for (i= 0; i < count; i++)
  {
    JSValue value= JS_GetPropertyUint32(ctx, argv[1], (uint32_t) i);
    int failed= JS_IsException(value) ||
                bind_value(ctx, value, cs, &bind[i], &bound[i]);
    JS_FreeValue(ctx, value);
    if (failed)
      goto err;
  }
  if (count && mysql_stmt_bind_param(stmt->stmt, bind))
  {
    throw_stmt(ctx, stmt->stmt);
    goto err;
  }
  clock_gettime(CLOCK_MONOTONIC, &start);
  if (mysql_stmt_execute(stmt->stmt))
  {
    throw_stmt(ctx, stmt->stmt);
    goto err;
  }
  for (;;)
  {
    struct js_set set;
    memset(&set, 0, sizeof(set));
    if (mysql_stmt_field_count(stmt->stmt))
    {
      MYSQL_RES *meta= mysql_stmt_result_metadata(stmt->stmt);
      int failed;
      if (!meta)
      {
        throw_stmt(ctx, stmt->stmt);
        goto err;
      }
      if ((failed= copy_fields(&set, meta)))
        JS_ThrowOutOfMemory(ctx);
      else
        failed= copy_rows(ctx, stmt->stmt, &set, meta);
      mysql_free_result(meta);
      if (failed)
      {
        free_set(&set);
        goto err;
      }
    }
    else
      set.affected= mysql_stmt_affected_rows(stmt->stmt);
    set.insert_id= mysql_stmt_insert_id(stmt->stmt);
    if (add_set(result, &set))
    {
      JS_ThrowOutOfMemory(ctx);
      goto err;
    }
    if ((status= mysql_stmt_next_result(stmt->stmt)) > 0)
    {
      throw_stmt(ctx, stmt->stmt);
      goto err;
    }
    if (status < 0)
      break;
  }
  free_bound(ctx, bound, count);
  free(bind);
  {
    JSValue object= finish(ctx, mysql, result, &start);
    end_charset(mysql, cs);
    return object;
  }

err:
  if (bound)
    free_bound(ctx, bound, count);
  free(bind);
  free_result(result);
  mysql_stmt_free_result(stmt->stmt);
  end_charset(mysql, cs);
  return JS_EXCEPTION;
}


/* close(s): the statement is closed now, not when it is collected */
static JSValue native_close(JSContext *ctx,
                            JSValueConst this_val __attribute__((unused)),
                            int argc, JSValueConst *argv)
{
  struct js_stmt *stmt= argc ? (struct js_stmt *)
    JS_GetOpaque2(ctx, argv[0], stmt_class) : NULL;
  if (!stmt)
    return JS_EXCEPTION;
  JS_SetOpaque(argv[0], NULL);
  free_stmt(stmt);
  return JS_UNDEFINED;
}


static int set_str(JSContext *ctx, JSValue object, const char *name,
                   const char *str)
{
  return JS_SetPropertyStr(ctx, object, name,
                           js_new_string(ctx, str, strlen(str), NULL)) < 0;
}


/* fields(r) → [{name, orgName, ...}] of the result set */
static JSValue native_fields(JSContext *ctx,
                             JSValueConst this_val __attribute__((unused)),
                             int argc, JSValueConst *argv)
{
  struct js_result *result= argc ? result_of(ctx, argv[0]) : NULL;
  struct js_set *set;
  unsigned int i;
  JSValue array;

  if (!result)
    return JS_EXCEPTION;
  array= JS_NewArray(ctx);
  if (JS_IsException(array) || result->current >= result->count ||
      !(set= &result->sets[result->current])->fields)
    return array;
  for (i= 0; i < set->field_count; i++)
  {
    struct js_field *f= &set->fields[i];
    JSValue field= JS_NewObject(ctx);
    if (JS_IsException(field))
      goto err;
    if (JS_SetPropertyUint32(ctx, array, i, field) < 0)
      goto err;
    if (set_str(ctx, field, "name", f->name) ||
        set_str(ctx, field, "orgName", f->org_name) ||
        set_str(ctx, field, "table", f->table) ||
        set_str(ctx, field, "orgTable", f->org_table) ||
        set_str(ctx, field, "schema", f->db) ||
        set_str(ctx, field, "typeName", f->type_name) ||
        set_str(ctx, field, "format", f->format) ||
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
static unsigned int field_flags(const struct js_field *field)
{
  unsigned int flags= 0;
  if (field->flags & UNSIGNED_FLAG)
    flags|= JS_TYPE_UNSIGNED;
  if (field->flags & SET_FLAG)
    flags|= JS_TYPE_SET;
  if (!strcmp(field->format, "json"))
    flags|= JS_TYPE_JSON;
  return flags;
}


/* The character set of a column: results are in utf8mb4, or bytes */
static const struct charset_info_st *field_charset(MYSQL_PSM_CONTEXT context,
                                                   const struct js_field *field)
{
  return field->charsetnr == BINARY_CHARSET ? context->binary
                                            : context->utf8mb4;
}


/*
  The next row of the set: the values and their lengths, -1 for NULL, in
  arrays of count. 0 after the last.
*/
static int next_row(struct js_set *set, unsigned int count,
                    const char **values, unsigned long *lengths)
{
  unsigned int i;
  if (set->rows)
  {
    const char *block, *pos;
    if (set->next_row >= set->row_count)
      return 0;
    block= set->rows[set->next_row++];
    memcpy(lengths, block, count * sizeof(unsigned long));
    pos= block + count * sizeof(unsigned long);
    for (i= 0; i < count; i++)
    {
      values[i]= pos;
      if (lengths[i] != (unsigned long) -1)
        pos+= lengths[i];
    }
    return 1;
  }
  else
  {
    MYSQL_ROW row= mysql_fetch_row(set->res);
    unsigned long *row_lengths;
    if (!row)
      return 0;
    row_lengths= mysql_fetch_lengths(set->res);
    for (i= 0; i < count; i++)
    {
      values[i]= row[i];
      lengths[i]= row[i] ? row_lengths[i] : (unsigned long) -1;
    }
    return 1;
  }
}


/* fetch(r, integerType, decimalType) → [values] of the next row, or null */
static JSValue native_fetch(JSContext *ctx,
                            JSValueConst this_val __attribute__((unused)),
                            int argc, JSValueConst *argv)
{
  struct js_result *result= argc >= 3 ? result_of(ctx, argv[0]) : NULL;
  MYSQL_PSM_CONTEXT context= js_current(ctx);
  struct js_options options;
  struct js_set *set;
  struct js_field *fields;
  const char **values;
  unsigned long *lengths;
  unsigned int i, count;
  JSValue array= JS_NULL;

  if (!result || JS_ToInt32(ctx, &options.integer_type, argv[1]) ||
      JS_ToInt32(ctx, &options.decimal_type, argv[2]))
    return JS_EXCEPTION;
  if (!context)
    return JS_ThrowTypeError(ctx, "rows can be read only while a routine runs");
  if (result->current >= result->count ||
      !(set= &result->sets[result->current])->fields)
    return JS_NULL;
  fields= set->fields;
  count= set->field_count;
  values= (const char **) calloc(count + 1, sizeof(*values));
  lengths= (unsigned long *) calloc(count + 1, sizeof(*lengths));
  if (!values || !lengths)
  {
    array= JS_ThrowOutOfMemory(ctx);
    goto end;
  }
  if (!next_row(set, count, values, lengths))
    goto end;
  array= JS_NewArray(ctx);
  if (JS_IsException(array))
    goto end;
  for (i= 0; i < count; i++)
  {
    JSValue value;
    int kind= set->rows ? binary_kind(fields[i].type) : 0;
    if (lengths[i] == (unsigned long) -1)
      value= JS_NULL;
    else if (kind == JS_BINARY_INTEGER)
    {
      long long nr;
      memcpy(&nr, values[i], sizeof(nr));
      /* YEAR is a Number, as from its text */
      value= fields[i].type == MYSQL_TYPE_YEAR ? JS_NewInt32(ctx, (int) nr) :
             js_from_integer(ctx, nr, (fields[i].flags & UNSIGNED_FLAG) != 0,
                             &options);
    }
    else if (kind == JS_BINARY_DOUBLE)
    {
      double nr;
      memcpy(&nr, values[i], sizeof(nr));
      value= JS_NewFloat64(ctx, nr);
    }
    else
      value= js_from_sql(ctx, fields[i].type, field_flags(&fields[i]),
                         values[i], lengths[i],
                         field_charset(context, &fields[i]), &options);
    if (JS_IsException(value) || JS_SetPropertyUint32(ctx, array, i, value) < 0)
    {
      JS_FreeValue(ctx, array);
      array= JS_EXCEPTION;
      goto end;
    }
  }
end:
  free(values);
  free(lengths);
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


/*
  sendResult(r): each result set with rows from the current one on, to the
  caller, as the result sets of the procedure
*/
static JSValue native_send(JSContext *ctx,
                           JSValueConst this_val __attribute__((unused)),
                           int argc, JSValueConst *argv)
{
  struct js_result *result= argc ? result_of(ctx, argv[0]) : NULL;
  MYSQL_PSM_CONTEXT context= js_current(ctx);
  const char **values= NULL;
  unsigned long *lengths= NULL;

  if (!result)
    return JS_EXCEPTION;
  if (!context)
    return JS_ThrowTypeError(ctx, "a result can be sent only while a "
                             "routine runs");
  for (; result->current < result->count;
       result->current= with_rows(result, result->current + 1))
  {
    struct js_set *set= &result->sets[result->current];
    struct js_field *fields= set->fields;
    unsigned int i, count= set->field_count;
    if (!fields)
      continue;
    free(values);
    free(lengths);
    values= (const char **) calloc(count + 1, sizeof(*values));
    lengths= (unsigned long *) calloc(count + 1, sizeof(*lengths));
    if (!values || !lengths)
      goto memory;
    for (i= 0; i < count; i++)
    {
      int type= fields[i].type;
      unsigned int size= (unsigned int) fields[i].length;
      int is_blob= type == MYSQL_TYPE_TINY_BLOB || type == MYSQL_TYPE_BLOB ||
                   type == MYSQL_TYPE_MEDIUM_BLOB ||
                   type == MYSQL_TYPE_LONG_BLOB;
      if (fields[i].flags & UNSIGNED_FLAG)
        type|= MYSQL_PSM_UNSIGNED;
      /*
        The client has a TEXT or a JSON column as a BLOB of a character set,
        which row_field() would take as bytes: a text of no size is one of
        any length
      */
      if (field_flags(&fields[i]) & JS_TYPE_JSON)
        type= MYSQL_TYPE_LONG_BLOB | MYSQL_PSM_JSON;
      else if (is_blob && fields[i].charsetnr != BINARY_CHARSET)
      {
        type= MYSQL_TYPE_STRING;
        size= 0;
      }
      if (context->cb->row_field(context, fields[i].name, type, size,
                                 fields[i].decimals))
        goto server;
    }
    while (next_row(set, count, values, lengths))
    {
      if (context->cb->row_prepare(context))
        goto server;
      for (i= 0; i < count; i++)
      {
        int kind= set->rows ? binary_kind(fields[i].type) : 0, failed;
        long long nr;
        double real;
        if (lengths[i] == (unsigned long) -1)
          failed= context->cb->store_null(context, -1);
        else if (kind == JS_BINARY_INTEGER)
        {
          memcpy(&nr, values[i], sizeof(nr));
          failed= context->cb->store_integer(context, -1, nr,
                                             (fields[i].flags &
                                              UNSIGNED_FLAG) != 0);
        }
        else if (kind == JS_BINARY_DOUBLE)
        {
          memcpy(&real, values[i], sizeof(real));
          failed= context->cb->store_double(context, -1, real, -1);
        }
        else
          failed= context->cb->store_string(context, -1, values[i],
                                            lengths[i],
                                            field_charset(context,
                                                          &fields[i]));
        if (failed)
          goto server;
      }
      if (context->cb->row_send(context))
        goto server;
    }
    if (context->cb->row_send_eof(context))
      goto server;
  }
  free(values);
  free(lengths);
  return JS_UNDEFINED;

memory:
  free(values);
  free(lengths);
  return JS_ThrowOutOfMemory(ctx);
server:
  free(values);
  free(lengths);
  return throw_server_error(ctx);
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
    if (!result->sets[i].fields &&
        result->sets[i].affected != (unsigned long long) -1)
      affected+= result->sets[i].affected;
  info= JS_NewObject(ctx);
  if (JS_IsException(info) ||
      JS_SetPropertyStr(ctx, info, "hasData",
                        JS_NewBool(ctx, set && set->fields)) < 0 ||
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
        set_str(ctx, warning, "level", w->level) ||
        JS_SetPropertyStr(ctx, warning, "code", JS_NewUint32(ctx, w->code)) < 0 ||
        set_str(ctx, warning, "message", w->message))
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


/* call() → the number of the running call, for options of one call */
static JSValue native_call(JSContext *ctx,
                           JSValueConst this_val __attribute__((unused)),
                           int argc __attribute__((unused)),
                           JSValueConst *argv __attribute__((unused)))
{
  return JS_NewInt64(ctx, (int64_t) session_of(ctx)->calls);
}


static const JSCFunctionListEntry sql_natives[]=
{
  JS_CFUNC_DEF("query", 2, native_query),
  JS_CFUNC_DEF("prepare", 2, native_prepare),
  JS_CFUNC_DEF("paramCount", 1, native_param_count),
  JS_CFUNC_DEF("execute", 3, native_execute),
  JS_CFUNC_DEF("close", 1, native_close),
  JS_CFUNC_DEF("fields", 1, native_fields),
  JS_CFUNC_DEF("fetch", 3, native_fetch),
  JS_CFUNC_DEF("next", 1, native_next),
  JS_CFUNC_DEF("sendResult", 1, native_send),
  JS_CFUNC_DEF("info", 1, native_info),
  JS_CFUNC_DEF("warnings", 1, native_warnings),
  JS_CFUNC_DEF("free", 1, native_free),
  JS_CFUNC_DEF("call", 0, native_call)
};


void js_sql_natives(JSContext *ctx, JSValue native)
{
  JS_SetPropertyFunctionList(ctx, native, sql_natives,
                             (int) (sizeof(sql_natives) /
                                    sizeof(sql_natives[0])));
}
