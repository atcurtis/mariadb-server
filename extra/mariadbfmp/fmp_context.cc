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
  A call in mariadbfmp: the context which the plugin's execute() gets.

  The arguments came with EXECUTE, so val_xxx() answer from them. What the
  routine does that needs no answer, stores, rows, errors, is kept in order
  as operations: they go with the reply, and before that in OPS messages
  when they are many, or before a request which needs an answer, so the
  server does everything in the order the routine did it. SQL and the time
  conversions are requests to the server, answered while the call waits.
*/

#include "fmp.h"
#include <m_ctype.h>
#include <mysql_com.h>
#include <mysqld_error.h>
#include <stdlib.h>
#include <deque>

/* OPS are sent when the operations kept are this many bytes */
static const size_t ops_batch= 65536;

struct Fmp_arg
{
  int type;                     /* param_type() */
  Psm_fence_value value;        /* string or NULL */
  uint8 numbers;                /* Psm_fence_numbers: which are below */
  Psm_fence_value integer, real;
};

class Fmp_context : public st_mysql_psmcontext
{
public:
  Fmp_session *session;
  uint64 call_id;
  std::vector<Fmp_arg> args;
  Fmp_ops *ops;
  bool in_command;
  /* The SQL connections the call opened, which the server closes after it */
  std::vector<uint64> opened;
  /*
    The bodies and versions psm_library() gave, which last as long as the
    call: a deque, as a vector which grows would move them
  */
  std::deque<std::string> libraries;
};

thread_local Fmp_context *fmp_call;

uint64 fmp_call_id(Fmp_context *call) { return call->call_id; }
Fmp_session *fmp_call_session(Fmp_context *call) { return call->session; }
bool fmp_in_command(Fmp_context *call) { return call->in_command; }
void fmp_set_in_command(Fmp_context *call, bool in_command)
{
  call->in_command= in_command;
}

static Fmp_context *ctx(MYSQL_PSM_CONTEXT context)
{
  return static_cast<Fmp_context *>(context);
}

bool fmp_flush(Fmp_context *call)
{
  if (!call->ops->count())
    return false;
  Psm_fence_writer w;
  call->ops->write(&w);
  call->ops->clear();
  return fmp_send(PSM_FENCE_OPS, call->call_id, w);
}

static int kept(Fmp_context *call)
{
  if (call->ops->size() >= ops_batch && fmp_flush(call))
    return -1;
  return 0;
}

static void null_value(Psm_fence_value *v)
{
  memset((void *) v, 0, sizeof(*v));
  v->kind= PSM_FENCE_VALUE_NULL;
  v->is_null= true;
}


/* Results */

static int store(MYSQL_PSM_CONTEXT context, int idx, const Psm_fence_value &v,
                 int precision)
{
  Fmp_context *call= ctx(context);
  Psm_fence_writer &w= call->ops->add(PSM_FENCE_OP_STORE);
  w.u32((uint32) idx);
  w.value(v);
  w.u32((uint32) precision);
  return kept(call);
}

static int fmp_store_null(MYSQL_PSM_CONTEXT context, int idx)
{
  Psm_fence_value v;
  null_value(&v);
  return store(context, idx, v, 0);
}

static int fmp_store_string(MYSQL_PSM_CONTEXT context, int idx,
                            const char *str, size_t length,
                            const struct charset_info_st *cs)
{
  Psm_fence_value v;
  null_value(&v);
  v.kind= PSM_FENCE_VALUE_STRING;
  v.is_null= false;
  v.str= str;
  v.length= length;
  v.charset_number= cs ? cs->number : 0;        /* 0: the server's default */
  return store(context, idx, v, 0);
}

static int fmp_store_double(MYSQL_PSM_CONTEXT context, int idx, double nr,
                            int precision)
{
  Psm_fence_value v;
  null_value(&v);
  v.kind= PSM_FENCE_VALUE_REAL;
  v.is_null= false;
  v.real= nr;
  return store(context, idx, v, precision);
}

static int fmp_store_integer(MYSQL_PSM_CONTEXT context, int idx, long long nr,
                             char unsigned_val)
{
  Psm_fence_value v;
  null_value(&v);
  v.kind= PSM_FENCE_VALUE_INTEGER;
  v.is_null= false;
  v.integer= nr;
  v.is_unsigned= unsigned_val != 0;
  return store(context, idx, v, 0);
}

static int fmp_store_time(MYSQL_PSM_CONTEXT context, int idx,
                          const struct st_mysql_time *ltime)
{
  Psm_fence_value v;
  null_value(&v);
  v.kind= PSM_FENCE_VALUE_TIME;
  v.is_null= false;
  v.time= *ltime;
  return store(context, idx, v, 0);
}


/* Arguments */

static int ask(Fmp_context *call, Psm_fence_msg type,
               const Psm_fence_writer &w, std::string *body,
               Psm_fence_reader **reader);

/*
  The server reads the argument (VAL), as the call didn't send that: its
  conversions warn, and an index it hasn't is its error, as not fenced
*/
static int server_val(MYSQL_PSM_CONTEXT context, int idx, Psm_fence_val what,
                      Psm_fence_value *v)
{
  Psm_fence_writer w;
  std::string body;
  Psm_fence_reader *r= NULL;
  w.u8(what);
  w.u32((uint32) (int32) idx);
  int rc= ask(ctx(context), PSM_FENCE_VAL, w, &body, &r);
  if (rc == 0 && what != PSM_FENCE_VAL_NULL && r->value(v))
    rc= -1;
  delete r;
  return rc;
}

/* The argument, or NULL when there is none: then the server says so */
static const Fmp_arg *arg(MYSQL_PSM_CONTEXT context, int idx)
{
  Fmp_context *call= ctx(context);
  if (idx < 0 || (size_t) idx >= call->args.size())
  {
    Psm_fence_value v;
    server_val(context, idx, PSM_FENCE_VAL_NULL, &v);
    return NULL;
  }
  return &call->args[idx];
}

static int fmp_val_null(MYSQL_PSM_CONTEXT context, int idx)
{
  const Fmp_arg *a= arg(context, idx);
  return a ? a->value.is_null : -1;
}

static const char *fmp_val_string(MYSQL_PSM_CONTEXT context, int idx,
                                  size_t *length,
                                  const struct charset_info_st **cs)
{
  const Fmp_arg *a= arg(context, idx);
  if (!a || a->value.is_null)
    return NULL;
  *length= a->value.length;
  *cs= get_charset(a->value.charset_number, MYF(0));
  if (!*cs)
    *cs= &my_charset_bin;
  return a->value.str;
}

static long long fmp_val_integer(MYSQL_PSM_CONTEXT context, int idx)
{
  const Fmp_arg *a= arg(context, idx);
  if (!a || a->value.is_null)
    return 0;
  if (a->numbers == PSM_FENCE_NUMBERS_BOTH)
    return a->integer.integer;
  Psm_fence_value v;
  if (server_val(context, idx, PSM_FENCE_VAL_INTEGER, &v) ||
      v.kind != PSM_FENCE_VALUE_INTEGER)
    return 0;
  return v.integer;
}

static double fmp_val_double(MYSQL_PSM_CONTEXT context, int idx)
{
  const Fmp_arg *a= arg(context, idx);
  if (!a || a->value.is_null)
    return 0.0;
  if (a->numbers != PSM_FENCE_NUMBERS_NONE)
    return a->real.real;
  Psm_fence_value v;
  if (server_val(context, idx, PSM_FENCE_VAL_REAL, &v) ||
      v.kind != PSM_FENCE_VALUE_REAL)
    return 0.0;
  return v.real;
}

static int fmp_param_type(MYSQL_PSM_CONTEXT context, int idx)
{
  const Fmp_arg *a= arg(context, idx);
  return a ? a->type : -1;
}


/* Result sets */

/*
  Sends the operations kept, and waits for the server to say whether the
  last one failed (OPS_WAIT)
*/
static int done_now(Fmp_context *call)
{
  Psm_fence_writer w;
  std::string body;
  uint32 failed;
  call->ops->write(&w);
  call->ops->clear();
  if (fmp_send(PSM_FENCE_OPS_WAIT, call->call_id, w) ||
      fmp_wait_reply(&body))
    return -1;
  Psm_fence_reader r(body);
  if (r.u32(&failed))
    return -1;
  return failed ? -1 : 0;
}

/*
  The server's check of a column can't be done here, and a routine stops
  when it fails: so the routine waits for it, once a column
*/
static int fmp_row_field(MYSQL_PSM_CONTEXT context, const char *title,
                         int field_type, unsigned int size,
                         unsigned int precision)
{
  Fmp_context *call= ctx(context);
  Psm_fence_writer &w= call->ops->add(PSM_FENCE_OP_ROW_FIELD);
  w.bytes(title ? title : "", title ? strlen(title) : 0);
  w.u32((uint32) field_type);
  w.u32(size);
  w.u32(precision);
  return done_now(call);
}

static int op(MYSQL_PSM_CONTEXT context, Psm_fence_op what)
{
  Fmp_context *call= ctx(context);
  call->ops->add(what);
  return kept(call);
}

/* As in the server, a killed statement gets no more rows */
static int fmp_row_prepare(MYSQL_PSM_CONTEXT context)
{
  if (ctx(context)->session->killed.load() != THD_IS_NOT_KILLED)
    return -1;
  return op(context, PSM_FENCE_OP_ROW_PREPARE);
}

static int fmp_row_send(MYSQL_PSM_CONTEXT context)
{
  return op(context, PSM_FENCE_OP_ROW_SEND);
}

static int fmp_row_send_eof(MYSQL_PSM_CONTEXT context)
{
  return op(context, PSM_FENCE_OP_ROW_EOF);
}

/* Requests to the server, which wait for the answer */

/*
  Sends what the call has kept, then the request, and waits for the reply.
  The reply's result is returned, and the rest of it in *reader; -1 if the
  channel failed.
*/
static int ask(Fmp_context *call, Psm_fence_msg type,
               const Psm_fence_writer &w, std::string *body,
               Psm_fence_reader **reader)
{
  uint32 rc;
  if (fmp_flush(call) || fmp_send(type, call->call_id, w) ||
      fmp_wait_reply(body))
    return -1;
  *reader= new Psm_fence_reader(*body);
  if ((*reader)->u32(&rc))
    return -1;
  return (int) rc;
}

int fmp_sql_open(Fmp_context *call, bool client, unsigned long long flags,
                 unsigned int collation, uint64 *sql)
{
  Psm_fence_writer w;
  std::string body;
  Psm_fence_reader *r= NULL;
  w.u8(client ? 1 : 0);
  w.u64(flags);
  w.u32(collation);
  int rc= ask(call, PSM_FENCE_SQL_OPEN, w, &body, &r);
  if (rc == 0 && r->u64(sql))
    rc= -1;
  if (rc == 0)
    call->opened.push_back(*sql);
  if (rc == 0 && client)
  {
    const char *s;
    size_t length;
    uint8 no_db;
    uint64 thread_id;
    uint32 status;
    Fmp_session *session= call->session;
    if (r->bytes(&s, &length))
      rc= -1;
    else
      session->server_version.assign(s, length);
    if (rc || r->u8(&no_db) || r->bytes(&s, &length))
      rc= -1;
    else
      session->db.assign(s, length);
    if (rc || r->u64(&thread_id) || r->u32(&status))
      rc= -1;
    else
    {
      session->no_db= no_db != 0;
      session->thread_id= thread_id;
      session->server_status= status;
    }
  }
  delete r;
  return rc;
}

static int fmp_sql_open_cb(MYSQL_PSM_CONTEXT context,
                           unsigned long long client_flags,
                           unsigned int collation, MYSQL_PSM_SQL *sql)
{
  uint64 id;
  int rc= fmp_sql_open(ctx(context), false, client_flags, collation, &id);
  if (!rc)
    *sql= (MYSQL_PSM_SQL) id;
  return rc;
}

int fmp_sql_command(Fmp_context *call, uint64 sql,
                    const unsigned char *packet, size_t length,
                    const unsigned char **reply, size_t *reply_length)
{
  Psm_fence_writer w;
  std::string body;
  Psm_fence_reader *r= NULL;
  w.u64(sql);
  w.bytes(packet, length);
  fmp_sql_hook(call->session, MYSQL_PSM_SQL_BEFORE);
  bool was_in_command= call->in_command;
  call->in_command= true;
  int rc= ask(call, PSM_FENCE_SQL_COMMAND, w, &body, &r);
  call->in_command= was_in_command;
  fmp_sql_hook(call->session, MYSQL_PSM_SQL_AFTER);
  if (rc == 0)
  {
    const char *s;
    size_t s_length;
    if (r->bytes(&s, &s_length))
      rc= -1;
    else
    {
      /* Valid until the next command on this connection */
      std::string &kept_reply= call->session->replies[sql];
      kept_reply.assign(s, s_length);
      *reply= (const unsigned char *) kept_reply.data();
      *reply_length= kept_reply.size();
    }
  }
  if (rc >= 0 && r && r->u32(&call->session->server_status))
    rc= -1;
  delete r;
  return rc;
}

static int fmp_sql_command_cb(MYSQL_PSM_CONTEXT context, MYSQL_PSM_SQL sql,
                              const unsigned char *packet, size_t length,
                              const unsigned char **reply,
                              size_t *reply_length)
{
  return fmp_sql_command(ctx(context), (uint64) sql, packet, length, reply,
                         reply_length);
}

void fmp_sql_close(Fmp_context *call, uint64 sql)
{
  Psm_fence_writer w;
  w.u64(sql);
  if (!fmp_flush(call))
    fmp_send(PSM_FENCE_SQL_CLOSE, call->call_id, w);
  call->session->replies.erase(sql);
}

static void fmp_sql_close_cb(MYSQL_PSM_CONTEXT context, MYSQL_PSM_SQL sql)
{
  fmp_sql_close(ctx(context), (uint64) sql);
}

static int fmp_set_error(MYSQL_PSM_CONTEXT context, unsigned int errnum,
                         const char *sqlstate, const char *message)
{
  Fmp_context *call= ctx(context);
  Psm_fence_writer &w= call->ops->add(PSM_FENCE_OP_SET_ERROR);
  w.u32(errnum);
  w.bytes(sqlstate ? sqlstate : "", sqlstate ? strlen(sqlstate) : 0);
  w.bytes(message ? message : "", message ? strlen(message) : 0);
  return kept(call);
}

static int fmp_time_to_seconds(MYSQL_PSM_CONTEXT context,
                               const struct st_mysql_time *ltime,
                               long long *seconds,
                               unsigned long *microseconds)
{
  Psm_fence_writer w;
  Psm_fence_value v;
  std::string body;
  Psm_fence_reader *r= NULL;
  null_value(&v);
  v.kind= PSM_FENCE_VALUE_TIME;
  v.is_null= false;
  v.time= *ltime;
  w.value(v);
  int rc= ask(ctx(context), PSM_FENCE_TIME_TO_SECONDS, w, &body, &r);
  if (rc == 0)
  {
    int64 s;
    uint64 us;
    if (r->i64(&s) || r->u64(&us))
      rc= -1;
    else
    {
      *seconds= s;
      *microseconds= (unsigned long) us;
    }
  }
  delete r;
  return rc;
}

static int fmp_seconds_to_time(MYSQL_PSM_CONTEXT context, long long seconds,
                               unsigned long microseconds,
                               struct st_mysql_time *ltime)
{
  Psm_fence_writer w;
  std::string body;
  Psm_fence_reader *r= NULL;
  w.i64(seconds);
  w.u64(microseconds);
  int rc= ask(ctx(context), PSM_FENCE_SECONDS_TO_TIME, w, &body, &r);
  if (rc == 0)
  {
    Psm_fence_value v;
    if (r->value(&v) || v.kind != PSM_FENCE_VALUE_TIME)
      rc= -1;
    else
      *ltime= v.time;
  }
  delete r;
  return rc;
}

/* As the server last said, see Fmp_session::server_status */
static unsigned int fmp_session_status(MYSQL_PSM_CONTEXT context)
{
  return ctx(context)->session->server_status;
}

static const st_mysql_psmcallbacks callbacks=
{
  fmp_store_null,
  fmp_store_string,
  fmp_store_double,
  fmp_store_integer,
  fmp_store_time,
  fmp_val_null,
  fmp_val_string,
  fmp_val_integer,
  fmp_val_double,
  fmp_param_type,
  fmp_row_field,
  fmp_row_prepare,
  fmp_row_send,
  fmp_row_send_eof,
  fmp_sql_open_cb,
  fmp_sql_command_cb,
  fmp_sql_close_cb,
  fmp_set_error,
  fmp_time_to_seconds,
  fmp_seconds_to_time,
  fmp_session_status
};


/*
  EXECUTE, after the session and the handle: the call's flags, its name and
  connection id, and its arguments. The strings point into body, which lasts
  as long as the call.
*/
int fmp_execute(Fmp_session *session, MYSQL_PSM_ROUTINE handle, uint64 call_id,
                Psm_fence_reader *r, Fmp_ops *ops)
{
  Fmp_context call;
  uint8 is_function, no_sql;
  const char *name;
  size_t name_length;
  uint32 count;

  call.cb= &callbacks;
  call.thd= (MYSQL_THD) session;
  call.latin1= &my_charset_latin1;
  call.utf8mb4= &my_charset_utf8mb4_general_ci;
  call.binary= &my_charset_bin;
  call.session= session;
  call.call_id= call_id;
  call.ops= ops;
  call.in_command= false;
  if (r->u8(&is_function) || r->u8(&no_sql) || r->bytes(&name, &name_length) ||
      r->u64(&call.connection_id) || r->u32(&session->server_status) ||
      r->u32(&count))
    return -1;
  std::string routine_name(name, name_length);
  call.routine_name= routine_name.c_str();
  call.is_function= (char) is_function;
  call.no_sql= (char) no_sql;
  call.args.resize(count);
  for (Fmp_arg &a : call.args)
  {
    uint32 type;
    if (r->u32(&type) || r->value(&a.value) || r->u8(&a.numbers) ||
        a.numbers > PSM_FENCE_NUMBERS_REAL)
      return -1;
    a.type= (int) type;
    if (a.numbers == PSM_FENCE_NUMBERS_BOTH && r->value(&a.integer))
      return -1;
    if (a.numbers != PSM_FENCE_NUMBERS_NONE && r->value(&a.real))
      return -1;
  }
  call.arg_count= count;

  Fmp_context *outer= fmp_call;
  fmp_call= &call;
  int rc= fmp_language->execute(handle, &call);
  fmp_call= outer;
  /* The server closes what the routine left open, without a word to us */
  for (uint64 sql : call.opened)
    session->replies.erase(sql);
  return rc;
}


/* A call with no arguments and no result, which the plugin doesn't see */
static void request_call(Fmp_context *call, Fmp_session *session,
                         uint64 call_id, Fmp_ops *ops)
{
  call->cb= &callbacks;
  call->thd= (MYSQL_THD) session;
  call->latin1= &my_charset_latin1;
  call->utf8mb4= &my_charset_utf8mb4_general_ci;
  call->binary= &my_charset_bin;
  call->session= session;
  call->call_id= call_id;
  call->ops= ops;
  call->in_command= false;
  call->arg_count= 0;
  call->is_function= 0;
  call->no_sql= 0;
  call->routine_name= "";
  call->connection_id= session->thread_id;
}


int fmp_find(Fmp_session *session, uint64 call_id, Fmp_ops *ops,
             bool compile, MYSQL_PSM_ROUTINE *handle, const char *text,
             size_t length, const st_mysql_psm_param *params, int count,
             const st_mysql_psm_using *libs, int lib_count)
{
  Fmp_context call;
  request_call(&call, session, call_id, ops);

  Fmp_context *outer= fmp_call;
  fmp_call= &call;
  int rc= compile ? fmp_language->compile((MYSQL_THD) session, handle, text,
                                          length, params, count, libs,
                                          lib_count)
                  : fmp_language->find((MYSQL_THD) session, handle, text,
                                       length, params, count, libs,
                                       lib_count);
  fmp_call= outer;
  return rc;
}


int fmp_load_library(Fmp_session *session, uint64 call_id, Fmp_ops *ops,
                     enum_psm_library_op op,
                     const st_mysql_psm_library *library)
{
  Fmp_context call;
  request_call(&call, session, call_id, ops);

  Fmp_context *outer= fmp_call;
  fmp_call= &call;
  int rc= fmp_language->load_library((MYSQL_THD) session, op, library);
  fmp_call= outer;
  return rc;
}


/*
  psm_library() of the plugin: the server answers, for the request which
  waits. What it gives lasts until find(), compile() or load_library()
  returns.
*/
int fmp_ask_library(const char *db, size_t db_length, const char *name,
                    size_t name_length, st_mysql_psm_library *library)
{
  Fmp_context *call= fmp_call;
  Psm_fence_writer w;
  std::string body;
  Psm_fence_reader *r= NULL;
  if (!call)
  {
    fmp_message(ER_UNKNOWN_ERROR, 0,
                "psm_library() outside find(), compile() and load_library()");
    return -1;
  }
  w.bytes(db, db_length);
  w.bytes(name, name_length);
  int rc= ask(call, PSM_FENCE_LIBRARY, w, &body, &r);
  if (rc == 0)
  {
    uint8 external;
    const char *text, *version;
    size_t length, version_length;
    if (r->u8(&external) || r->bytes(&text, &length) ||
        r->bytes(&version, &version_length))
      rc= -1;
    else
    {
      call->libraries.emplace_back(text, length);
      library->db= db;
      library->db_length= db_length;
      library->name= name;
      library->name_length= name_length;
      library->external= (char) external;
      library->body= call->libraries.back().data();
      library->body_length= length;
      call->libraries.emplace_back(version, version_length);
      library->version= call->libraries.back().data();
      library->version_length= version_length;
    }
  }
  delete r;
  return rc;
}
