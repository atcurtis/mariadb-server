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

#include "mariadb.h"
#include "sql_priv.h"
#include "sql_class.h"
#include "sql_acl.h"
#include "sql_plugin.h"
#include "sql_select.h"
#include "sp_head.h"
#include "sp_rcontext.h"
#include "sp_external.h"


PSI_statement_info sp_instr_external::psi_info=
{ 0, "external", 0};


/*
  The code of an external routine runs inside the server, with everything
  the server can do. Deciding what to run needs SUPER, calling it does not.
*/

bool check_external_routine_access(THD *thd, const st_sp_chistics &chistics)
{
  return chistics.is_external() && check_global_access(thd, SUPER_ACL);
}


/*
  A language which was uninstalled can still be loaded, because a session uses
  it. It gets no new calls.
*/

static plugin_ref lock_language(THD *thd, const LEX_CSTRING *name)
{
  plugin_ref plugin= my_plugin_lock_by_name(thd, name, MariaDB_PSM_PLUGIN);
  if (plugin && plugin_state(plugin) != PLUGIN_IS_READY)
  {
    plugin_unlock(thd, plugin);
    plugin= NULL;
  }
  if (!plugin)
    my_error(ER_PLUGIN_IS_NOT_LOADED, MYF(0), name->str);
  return plugin;
}


bool check_external_routine_create(THD *thd, const st_sp_chistics &chistics)
{
  if (!chistics.is_external())
    return false;
  if (check_external_routine_access(thd, chistics))
    return true;
  return !lock_language(thd, &chistics.language);
}


/*
  A running routine, as its language plugin sees it.

  The result sets go to a select_result. Rows are built in a virtual table,
  whose fields convert the values to the types of the columns.
*/

class Psm_context: public st_mysql_psmcontext
{
  /* The order of the calls for one result set */
  enum enum_state
  {
    NO_RESULT_SET,              // nothing, or the last one has ended
    COLUMNS,                    // row_field() was called
    ROWS,                       // the columns were sent
    IN_ROW                      // between row_prepare() and row_send()
  };

  const sp_instr_external *m_instr;
  sp_rcontext *m_spcont;
  select_result *m_result;
  uint m_result_sets;           // which can still be sent
  enum_state m_state;
  List<Spvar_definition> m_columns;
  Virtual_tmp_table *m_row;
  List<Item> m_row_items;
  uint m_next_column;
  String *m_strings;            // for val_string()

  static const st_mysql_psmcallbacks callbacks;

  static Psm_context *get(MYSQL_PSM_CONTEXT context)
  { return static_cast<Psm_context*>(context); }

public:
  Psm_context(THD *thd_arg, const sp_instr_external *instr,
              select_result *result)
   :m_instr(instr), m_spcont(thd_arg->spcont), m_result(result),
    m_result_sets(instr->m_result_sets), m_state(NO_RESULT_SET),
    m_row(NULL), m_next_column(0), m_strings(NULL)
  {
    cb= &callbacks;
    thd= thd_arg;
    arg_count= m_spcont->argument_count();
    is_function= m_spcont->m_sp->m_handler->type() == SP_TYPE_FUNCTION;
    no_sql= m_spcont->m_sp->daccess() == SP_NO_SQL;
    latin1= &my_charset_latin1;
  }
  ~Psm_context()
  {
    for (uint i= 0; m_strings && i < arg_count; i++)
      m_strings[i].~String();
    delete m_row;
  }

  bool init()
  {
    if (arg_count)
    {
      if (!(m_strings= thd->alloc<String>(arg_count)))
        return true;
      for (uint i= 0; i < arg_count; i++)
        ::new (&m_strings[i]) String();
    }
    return false;
  }

  bool finish(bool error);

private:
  /* The plugin broke the rules of the API */
  bool misuse(const char *what)
  {
    if (!thd->is_error())
      my_error(ER_ERROR_WHEN_EXECUTING_COMMAND, MYF(0),
               m_instr->m_language.str, what);
    return true;
  }

  Field *parameter(int idx);
  Field *field_to_store(int idx);
  bool add_column(const char *title, int field_type, uint size,
                  uint precision);
  bool send_columns();
  bool prepare_row();
  bool send_row();
  bool send_eof();

  /*
    Store a value with the same checks and conversions as SET.
    The function returns an error only if the conversion raised one: what is
    just a warning does not stop the routine.
  */
  template <typename Store> int store(int idx, Store store_func)
  {
    Field *field= field_to_store(idx);
    if (!field)
      return 1;
    Sp_eval_expr_state state(thd);
    field->set_notnull();
    store_func(field);
    return thd->is_error();
  }

  static int store_null(MYSQL_PSM_CONTEXT context, int idx)
  {
    return get(context)->store(idx, [](Field *field) { field->set_null(); });
  }
  static int store_string(MYSQL_PSM_CONTEXT context, int idx,
                          const char *str, size_t length,
                          const struct charset_info_st *cs)
  {
    if (!cs)
      cs= &my_charset_utf8mb4_general_ci;
    return get(context)->store(idx, [=](Field *field)
                               { field->store(str, length, cs); });
  }
  static int store_double(MYSQL_PSM_CONTEXT context, int idx, double nr,
                          int precision)
  {
    if (precision >= 0 && precision < FLOATING_POINT_DECIMALS)
      nr= my_double_round(nr, precision, false, false);
    return get(context)->store(idx, [=](Field *field) { field->store(nr); });
  }
  static int store_integer(MYSQL_PSM_CONTEXT context, int idx, long long nr,
                           char unsigned_val)
  {
    return get(context)->store(idx, [=](Field *field)
                               { field->store(nr, unsigned_val != 0); });
  }
  static int store_time(MYSQL_PSM_CONTEXT context, int idx,
                        const struct st_mysql_time *ltime);

  static int val_null(MYSQL_PSM_CONTEXT context, int idx)
  {
    Field *field= get(context)->parameter(idx);
    return field ? field->is_null() : -1;
  }
  static const char *val_string(MYSQL_PSM_CONTEXT context, int idx,
                                size_t *length,
                                const struct charset_info_st **cs);
  static long long val_integer(MYSQL_PSM_CONTEXT context, int idx)
  {
    Field *field= get(context)->parameter(idx);
    return field && !field->is_null() ? field->val_int() : 0;
  }
  static double val_double(MYSQL_PSM_CONTEXT context, int idx)
  {
    Field *field= get(context)->parameter(idx);
    return field && !field->is_null() ? field->val_real() : 0;
  }
  static int param_type(MYSQL_PSM_CONTEXT context, int idx)
  {
    Field *field= get(context)->parameter(idx);
    return field ? field->type() : -1;
  }

  static int row_field(MYSQL_PSM_CONTEXT context, const char *title,
                       int field_type, unsigned int size,
                       unsigned int precision)
  { return get(context)->add_column(title, field_type, size, precision); }
  static int row_prepare(MYSQL_PSM_CONTEXT context)
  { return get(context)->prepare_row(); }
  static int row_send(MYSQL_PSM_CONTEXT context)
  { return get(context)->send_row(); }
  static int row_send_eof(MYSQL_PSM_CONTEXT context)
  { return get(context)->send_eof(); }
};


const st_mysql_psmcallbacks Psm_context::callbacks=
{
  Psm_context::store_null,
  Psm_context::store_string,
  Psm_context::store_double,
  Psm_context::store_integer,
  Psm_context::store_time,
  Psm_context::val_null,
  Psm_context::val_string,
  Psm_context::val_integer,
  Psm_context::val_double,
  Psm_context::param_type,
  Psm_context::row_field,
  Psm_context::row_prepare,
  Psm_context::row_send,
  Psm_context::row_send_eof
};


Field *Psm_context::parameter(int idx)
{
  if (idx < 0 || (uint) idx >= arg_count)
  {
    misuse("no such parameter");
    return NULL;
  }
  const Item_field *item= m_spcont->get_parameter(idx);
  if (item->cmp_type() == ROW_RESULT)
  {
    misuse("unsupported type of parameter");
    return NULL;
  }
  return item->field;
}


Field *Psm_context::field_to_store(int idx)
{
  if (m_state == IN_ROW)
  {
    if (m_next_column < m_row->s->fields)
      return m_row->field[m_next_column++];
    misuse("too many values in a row");
    return NULL;
  }
  if (idx == -1)
  {
    Field *field= m_spcont->return_value_field_for_store();
    if (field && field->cmp_type() != ROW_RESULT)
      return field;
    misuse(field ? "unsupported type of result" : "there is no result");
    return NULL;
  }
  return parameter(idx);
}


int Psm_context::store_time(MYSQL_PSM_CONTEXT context, int idx,
                            const struct st_mysql_time *ltime)
{
  if (ltime->time_type < MYSQL_TIMESTAMP_DATE ||
      ltime->time_type > MYSQL_TIMESTAMP_TIME ||
      ltime->year > 9999 || ltime->month > 12 || ltime->day > 31 ||
      ltime->hour > TIME_MAX_HOUR || ltime->minute > 59 ||
      ltime->second > 59 || ltime->second_part > TIME_MAX_SECOND_PART ||
      (ltime->time_type == MYSQL_TIMESTAMP_DATETIME && ltime->hour > 23))
    return get(context)->misuse("bad time value");
  return get(context)->store(idx, [=](Field *field)
         {
           field->store_time_dec(ltime, ltime->second_part ?
                                        TIME_SECOND_PART_DIGITS : 0);
         });
}


const char *Psm_context::val_string(MYSQL_PSM_CONTEXT context, int idx,
                                    size_t *length,
                                    const struct charset_info_st **cs)
{
  Psm_context *ctx= get(context);
  Field *field= ctx->parameter(idx);
  if (!field || field->is_null())
    return NULL;

  /* The value can point into the field, which may be changed later */
  StringBuffer<MAX_FIELD_WIDTH> buffer;
  String *res= field->val_str(&buffer);
  String *copy= &ctx->m_strings[idx];
  if (copy->copy(*res))
    return NULL;
  *length= copy->length();
  *cs= copy->charset();
  return copy->c_ptr_safe();
}


bool Psm_context::add_column(const char *title, int field_type, uint size,
                             uint precision)
{
  if (m_state != NO_RESULT_SET && m_state != COLUMNS)
    return misuse("row_field() after the first row");
  if (m_state == NO_RESULT_SET)
  {
    if (thd->in_sub_stmt & (SUB_STMT_FUNCTION | SUB_STMT_TRIGGER))
    {
      my_error(ER_SP_NO_RETSET, MYF(0),
               thd->in_sub_stmt & SUB_STMT_FUNCTION ? "function" : "trigger");
      return true;
    }
    if (!m_result_sets)
    {
      my_error(ER_SP_BADSELECT, MYF(0), ErrConvDQName(m_spcont->m_sp).ptr());
      return true;
    }
  }

  Spvar_definition *def= new (thd->mem_root) Spvar_definition();
  LEX_CSTRING name= { title, strlen(title) };
  if (!def || !(name.str= thd->strmake(name.str, name.length)))
    return true;
  def->field_name= Lex_ident_column(name);
  def->charset= &my_charset_bin;

  switch (field_type) {
  case MYSQL_TYPE_STRING:
  case MYSQL_TYPE_VAR_STRING:
  case MYSQL_TYPE_VARCHAR:
    def->charset= &my_charset_utf8mb4_general_ci;
    if (size && size <= MAX_FIELD_VARCHARLENGTH / def->charset->mbmaxlen)
    {
      def->set_handler(&type_handler_varchar);
      def->length= size;
    }
    else
      def->set_handler(&type_handler_long_blob);
    break;
  case MYSQL_TYPE_TINY:
  case MYSQL_TYPE_SHORT:
  case MYSQL_TYPE_INT24:
  case MYSQL_TYPE_LONG:
  case MYSQL_TYPE_LONGLONG:
  case MYSQL_TYPE_TINY_BLOB:
  case MYSQL_TYPE_BLOB:
  case MYSQL_TYPE_MEDIUM_BLOB:
  case MYSQL_TYPE_LONG_BLOB:
  case MYSQL_TYPE_FLOAT:
  case MYSQL_TYPE_DOUBLE:
  case MYSQL_TYPE_DATE:
    def->set_handler(Type_handler::get_handler_by_field_type(
                                     (enum_field_types) field_type));
    if (field_type == MYSQL_TYPE_FLOAT || field_type == MYSQL_TYPE_DOUBLE)
      def->decimals= NOT_FIXED_DEC;
    break;
  case MYSQL_TYPE_TIME:
  case MYSQL_TYPE_DATETIME:
  case MYSQL_TYPE_TIMESTAMP:
    def->set_handler(Type_handler::get_handler_by_field_type(
                                     (enum_field_types) field_type));
    def->length= precision;
    break;
  case MYSQL_TYPE_DECIMAL:
  case MYSQL_TYPE_NEWDECIMAL:
    def->set_handler(&type_handler_newdecimal);
    def->length= size;
    def->decimals= MY_MIN(precision, NOT_FIXED_DEC);
    break;
  default:
    return misuse("unsupported type of column");
  }

  if (def->check(thd) || def->sp_prepare_create_field(thd, thd->mem_root) ||
      m_columns.push_back(def, thd->mem_root))
    return true;
  m_state= COLUMNS;
  return false;
}


bool Psm_context::send_columns()
{
  DBUG_ASSERT(m_state == COLUMNS);
  if (!(m_row= create_virtual_tmp_table(thd, m_columns)))
    return true;
  for (Field **field= m_row->field; *field; field++)
  {
    Item *item= new (thd->mem_root) Item_field(thd, *field);
    if (!item || m_row_items.push_back(item, thd->mem_root))
      return true;
  }
  if (m_result->send_result_set_metadata(m_row_items,
                                         Protocol::SEND_NUM_ROWS |
                                         Protocol::SEND_EOF))
    return true;
  m_result_sets--;
  m_state= ROWS;
  return false;
}


bool Psm_context::prepare_row()
{
  if (thd->check_killed())
    return true;
  if (m_state != COLUMNS && m_state != ROWS)
    return misuse("row_prepare() without columns or in a row");
  if (m_state == COLUMNS && send_columns())
    return true;
  m_next_column= 0;
  m_state= IN_ROW;
  return false;
}


bool Psm_context::send_row()
{
  if (m_state != IN_ROW)
    return misuse("row_send() without row_prepare()");
  if (m_next_column != m_row->s->fields)
    return misuse("not enough values in a row");
  if (m_result->send_data(m_row_items) > 0 || thd->is_error())
    return true;
  m_state= ROWS;
  return false;
}


bool Psm_context::send_eof()
{
  if (m_state != COLUMNS && m_state != ROWS)
    return misuse("row_send_eof() without columns or in a row");
  if (m_state == COLUMNS && send_columns())
    return true;
  if (m_result->send_eof())
    return true;

  /* As after a statement of an SQL routine */
  thd->update_server_status();
  thd->protocol->end_statement();
  thd->get_stmt_da()->reset_diagnostics_area();

  m_row_items.empty();
  m_columns.empty();
  delete m_row;
  m_row= NULL;
  m_state= NO_RESULT_SET;
  return false;
}


/* After the plugin has returned. Make sure that an error is set if needed */

bool Psm_context::finish(bool error)
{
  if (!error && !thd->is_error() && m_state != NO_RESULT_SET)
    misuse("the result set has no end");

  if (m_state == ROWS || m_state == IN_ROW)
  {
    /*
      A handler in a calling routine can catch the error and continue. The
      client must not take what comes next for a row.
    */
    thd->protocol->end_partial_result_set(thd);
  }

  if (error && !thd->is_error() && !thd->check_killed())
    misuse(m_instr->m_name.str);
  return thd->is_error() || thd->killed;
}


/*
  A language plugin which has to know when the session ends. Its lock keeps
  the plugin loaded until then.
*/

struct Psm_session
{
  Psm_session *next;
  plugin_ref plugin;
};


static bool psm_open_session(THD *thd, plugin_ref plugin)
{
  Psm_session *session;
  DBUG_ENTER("psm_open_session");

  for (session= thd->psm_sessions; session; session= session->next)
  {
    if (plugin_decl(session->plugin) == plugin_decl(plugin))
      DBUG_RETURN(false);
  }

  if (!(session= (Psm_session *) my_malloc(PSI_INSTRUMENT_ME, sizeof(*session),
                                           MYF(MY_WME | MY_THREAD_SPECIFIC))))
    DBUG_RETURN(true);
  if (!(session->plugin= plugin_lock(NULL, plugin)))
  {
    my_free(session);
    DBUG_RETURN(true);
  }
  session->next= thd->psm_sessions;
  thd->psm_sessions= session;
  DBUG_RETURN(false);
}


/*
  A routine which the statement has called. It is looked up at the first call
  and released at the end of the statement, so UNINSTALL PLUGIN works as soon
  as no statement uses the language. This is not a part of the instruction,
  because a sp_head can be freed before the statement ends.
*/

struct Psm_routine
{
  Psm_routine *next;
  plugin_ref plugin;
  MYSQL_PSM_ROUTINE handle;
  LEX_CSTRING language, name;

  const st_mysql_psmlanguage *descriptor() const
  { return (const st_mysql_psmlanguage *) plugin_decl(plugin)->info; }
};


static bool same_text(const LEX_CSTRING &a, const LEX_CSTRING &b)
{
  return a.length == b.length && !memcmp(a.str, b.str, a.length);
}


/* Returns NULL after an error, which is not always set */

static Psm_routine *psm_find_routine(THD *thd, const LEX_CSTRING &language,
                                     const LEX_CSTRING &name)
{
  Psm_routine *routine;
  char *language_copy, *name_copy;
  DBUG_ENTER("psm_find_routine");

  for (routine= thd->psm_routines; routine; routine= routine->next)
  {
    if (same_text(routine->name, name) &&
        same_text(routine->language, language))
      DBUG_RETURN(routine);
  }

  if (!my_multi_malloc(PSI_INSTRUMENT_ME, MYF(MY_WME | MY_THREAD_SPECIFIC),
                       &routine, sizeof(*routine),
                       &language_copy, language.length + 1,
                       &name_copy, name.length + 1, NullS))
    DBUG_RETURN(NULL);
  memcpy(language_copy, language.str, language.length);
  language_copy[language.length]= 0;
  memcpy(name_copy, name.str, name.length);
  name_copy[name.length]= 0;
  routine->language= { language_copy, language.length };
  routine->name= { name_copy, name.length };
  routine->handle= NULL;

  if (!(routine->plugin= lock_language(NULL, &language)))
    goto err;
  if (routine->descriptor()->close_session &&
      psm_open_session(thd, routine->plugin))
  {
    my_error(ER_PLUGIN_IS_NOT_LOADED, MYF(0), language.str);
    goto err_unlock;
  }
  if (routine->descriptor()->find(thd, &routine->handle, name.str,
                                  name.length))
    goto err_unlock;

  routine->next= thd->psm_routines;
  thd->psm_routines= routine;
  DBUG_RETURN(routine);

err_unlock:
  plugin_unlock(NULL, routine->plugin);
err:
  my_free(routine);
  DBUG_RETURN(NULL);
}


/* Called at the end of a statement of the client */

void psm_release_routines(THD *thd)
{
  DBUG_ENTER("psm_release_routines");
  while (Psm_routine *routine= thd->psm_routines)
  {
    thd->psm_routines= routine->next;
    routine->descriptor()->release(thd, routine->handle);
    plugin_unlock(NULL, routine->plugin);
    my_free(routine);
  }
  DBUG_VOID_RETURN;
}


/* Called when the session ends, or is reset for another user */

void psm_close_sessions(THD *thd)
{
  DBUG_ENTER("psm_close_sessions");
  psm_release_routines(thd);
  while (Psm_session *session= thd->psm_sessions)
  {
    thd->psm_sessions= session->next;
    ((const st_mysql_psmlanguage *)
     plugin_decl(session->plugin)->info)->close_session(thd);
    plugin_unlock(NULL, session->plugin);
    my_free(session);
  }
  DBUG_VOID_RETURN;
}


int sp_instr_external::execute(THD *thd, uint *nextp)
{
  bool res= true;
  DBUG_ENTER("sp_instr_external::execute");

  *nextp= m_ip+1;

  /*
    As for an SQL instruction. Without it sp_head::execute() does not see that
    there are new warnings if the caller's statement has the same id.
  */
  thd->set_query_id(next_query_id());

  select_send result(thd);
  Psm_context context(thd, this, &result);

  if (!context.init())
  {
    Psm_routine *routine= psm_find_routine(thd, m_language, m_name);
    res= context.finish(!routine ||
                        routine->descriptor()->execute(routine->handle,
                                                       &context));
  }

  DBUG_RETURN(res ? -1 : 0);
}


void sp_instr_external::print(String *str)
{
  str->append(STRING_WITH_LEN("external "));
  str->append(&m_language);
  str->append(' ');
  str->append(&m_name);
}


/* Below is the 5.5 code which has not been ported yet */
#ifdef PSM_INLINE_SQL

#include "sql_priv.h"
#include "sql_audit.h"
#include "sql_base.h"         // close_thread_tables et al
#include "sql_connect.h"
#include "sql_db.h"           // mysql_change_db
#include "sql_parse.h"        // alloc_query
#include "sql_prepare.h"      // mysqld_stmt_execute et al
#include "sql_reload.h"       // reload_acl_and_cache et al
#include "sql_show.h"         // find_schema_table et al
#include "log_slow.h"
#include "transaction.h"
#include "sp_head.h"
#include "sp.h"
#include "sp_pcontext.h"
#include "sp_rcontext.h"
#include "sp_external.h"

#include <mysql.h>
#include <sql_common.h>
#include <errmsg.h>

#ifdef USE_PRAGMA_IMPLEMENTATION
#pragma implementation
#endif


/* This one is used by embedded library to gather returning data */
typedef struct embedded_query_result
{
  MYSQL_ROWS **prev_ptr;
  unsigned int warning_count, server_status;
  struct st_mysql_data *next;
  my_ulonglong affected_rows, insert_id;
  char info[MYSQL_ERRMSG_SIZE];
  MYSQL_FIELD *fields_list;
  unsigned int last_errno;
  char sqlstate[SQLSTATE_LENGTH+1];
} EQR;


class Transport_sp_external :public Transport
{
protected:
  char **next_field;
  MYSQL_FIELD *next_mysql_field;
  MEM_ROOT *alloc;
  friend class Protocol_ext_text;
public:
  Transport_sp_external(Protocol *proto) :Transport(proto) {}
  virtual bool send_error_packet(THD *thd, uint sql_errno, const char *err,
                           const char* sqlstate);
  virtual bool write_eof_packet(THD *thd, uint server_status, uint statement_warn_count);
  virtual bool store_data(THD *thd, const uchar *from, size_t length);
  virtual bool store_data(THD *thd, const uchar *from, size_t length,
                          CHARSET_INFO *fromcs, CHARSET_INFO *tocs);
  virtual bool write(THD *thd);
  virtual bool send_result_set_metadata(THD *thd, List<Item> *list, uint flags);
  virtual bool send_ok(THD *thd, uint server_status, uint statement_warn_count,
                       ha_rows affected_rows, ulonglong id, const char *message);
  virtual bool send_eof(THD *thd, uint server_status, uint total_warn_count);
  virtual int begin_dataset(THD *thd);
  virtual bool flush(THD *thd) { return 0; }
};


class Protocol_ext_text :public Protocol_text
{
protected:
  Transport_sp_external trans;
public:
  Protocol_ext_text() : Protocol_text(&trans), trans(this) {}
  Protocol_ext_text(THD *thd_arg) : Protocol_text(&trans), trans(this)
  { init(thd_arg); }
  virtual void remove_last_row();
  virtual void prepare_for_resend();
  virtual bool store_null();
};


class Transport_spext_binary :public Transport_sp_external
{
public:
  Transport_spext_binary(Protocol *proto) :Transport_sp_external(proto) {}
  virtual bool write(THD *thd);
};


class Protocol_ext_binary :public Protocol_binary
{
protected:
  Transport_spext_binary trans;
public:
  Protocol_ext_binary() : Protocol_binary(&trans), trans(this) {}
  Protocol_ext_binary(THD *thd_arg) : Protocol_binary(&trans), trans(this)
  { init(thd_arg); }
};


class sp_external_data : public st_mysql_psmcontext
{
public:
  sp_instr_external * const i;
  select_result * const result;
  uint result_sets;
  enum_sp_data_access data_access;
  my_bool is_readonly;
  bool sent_eof;
  bool cur_db_changed;
  sp_rcontext *const spcont;
  List<Item> field_list;
  int column_id, column_max;

  LEX_STRING saved_db_name;
  char saved_db_name_buf[NAME_LEN+1];
  sp_external_data * const saved_context;
  Protocol * const saved_protocol;
  Protocol_text * const saved_protocol_text;
  Protocol_binary * const saved_protocol_binary;
  const char * const save_proc_info;
  my_bool * const save_readonly;
  ulong save_client_capabilities;
  NET save_net;
  String save_packet;
  
  struct st_mysql  *mysql;
  unsigned long  client_stmt_id;
  unsigned long  client_param_count;
  struct st_mysql_bind *client_params;
  char *extra_data;
  ulong extra_length;
  struct st_mysql_data *cur_data;
  struct st_mysql_data *first_data;
  struct st_mysql_data **data_tail;
  void clear_error();
  void clear_data_list();
  struct st_mysql_data *alloc_new_dataset();
  /*
    In embedded server it points to the statement that is processed
    in the current query. We store some results directly in statement
    fields then.
  */
  struct st_mysql_stmt *current_stmt;

  Protocol_ext_text   protocol_text;    // Normal protocol
  Protocol_ext_binary protocol_binary;  // Binary protocol
  
  List<Item> rs_items;
  MEM_ROOT rs_mem_root;
  
  sp_external_data(THD *thd_arg, select_result *result_arg, sp_instr_external *i_arg);
  ~sp_external_data();

  bool send_fields();
  bool rssend_fields();
};


class RestoreProtocol
{
private:
  sp_external_data * const context;
  sp_external_data * const saved_context;
  Protocol * const saved_protocol;
  Protocol_text * const saved_protocol_text;
  Protocol_binary * const saved_protocol_binary;
  ulong saved_client_capabilities;
  NET net;
  
public:
  RestoreProtocol(sp_external_data *context);
  ~RestoreProtocol();
};

class sp_Item_time: public Item_func_now_local
{
public:
  sp_Item_time(const MYSQL_TIME &initial)
    : Item_func_now_local(0), stored_time(initial)
  { }
  void store_now_in_TIME(MYSQL_TIME *now_time)
  { *now_time= stored_time; }
  const char *func_name() const { return ""; }
private:
  MYSQL_TIME stored_time;
};


static const struct st_mysql_psmcallbacks psm_callbacks=
{
  sp_instr_external::psm_store_null,
  sp_instr_external::psm_store_string,
  sp_instr_external::psm_store_double,
  sp_instr_external::psm_store_integer,
  sp_instr_external::psm_store_time,
  sp_instr_external::psm_val_null,
  sp_instr_external::psm_val_string,
  sp_instr_external::psm_val_integer,
  sp_instr_external::psm_val_double,
  sp_instr_external::psm_field_ptr,
  sp_instr_external::psm_row_field,
  sp_instr_external::psm_row_prepare,
  sp_instr_external::psm_row_send,
  sp_instr_external::psm_row_send_eof,
  sp_instr_external::psm_field_metadata
};



static const struct st_mysql_psmcallbacks psm_rs_callbacks=
{
  sp_instr_external::psm_rsstore_null,
  sp_instr_external::psm_rsstore_string,
  sp_instr_external::psm_rsstore_double,
  sp_instr_external::psm_rsstore_integer,
  sp_instr_external::psm_rsstore_time,
  sp_instr_external::psm_val_null,
  sp_instr_external::psm_val_string,
  sp_instr_external::psm_val_integer,
  sp_instr_external::psm_val_double,
  sp_instr_external::psm_field_ptr,
  sp_instr_external::psm_row_field,
  sp_instr_external::psm_rsrow_prepare,
  sp_instr_external::psm_rsrow_send,
  sp_instr_external::psm_rsrow_send_eof,
  sp_instr_external::psm_field_metadata
};


#if defined(HAVE_CC_WEAK_ATTRIBUTE)
extern "C" const char *client_errors[]
        __attribute__ ((weak));
#elif defined(HAVE_CC_WEAK_PRAGMA)
extern "C" const char *client_errors[]
#pragma weak client_errors
#endif

extern "C" MYSQL * STDCALL 
ext_mysql_real_connect(MYSQL *mysql,const char *host, const char *user,
                       const char *passwd, const char *db,
                       uint port, const char *unix_socket,ulong client_flag);

static my_bool ext_read_query_result(MYSQL *mysql);


int sp_initialize_language(st_plugin_int *plugin)
{
  DBUG_ENTER("sp_initialize_language");
  
  if (plugin->plugin->init)
  {
    if (plugin->plugin->init(NULL))
    {
      sql_print_error("Plugin '%s' init funtion returned error.",
                      plugin->name.str);
      goto err;
    }
  }
  
  plugin->data= plugin->plugin->info;

  DBUG_RETURN(0);

err:
  DBUG_RETURN(1);
}


int sp_finalize_language(st_plugin_int *plugin)
{
  DBUG_ENTER("sp_finalize_language");

  if (plugin->plugin->deinit)
  {
    if (plugin->plugin->deinit(NULL))
    {
      DBUG_PRINT("warning", ("Plugin '%s' deinit function returned error.",
                             plugin->name.str));
    }
  }

  DBUG_RETURN(0);
}


/*
  sp_instr_external class functions
*/


sp_instr_external::sp_instr_external(uint ip, sp_pcontext *ctx, 
                                     LEX_STRING &name, LEX_STRING &language,
                                     uint result_sets,
                                     enum enum_sp_data_access daccess,
                                     LEX *lex)
  : sp_instr(ip, ctx),
    m_name(name), m_language(language), m_result_sets(result_sets),
    m_daccess(daccess), m_routine(0), m_lex_keeper(lex, TRUE)
{
}


int sp_instr_external::fixup_external()
{
  struct st_mysql_psmlanguage *language;
  int res= -1;
  DBUG_ENTER("sp_instr_external::fixup_external");

  if (!(m_plugin= my_plugin_lock_by_name(NULL, &m_language,
                                         MYSQL_PSMLANGUAGE_PLUGIN)))
  {
    my_error(ER_SP_DOES_NOT_EXIST, MYF(0), "PSM LANGUAGE", m_language.str);
    goto end;
  }

  language= plugin_data(m_plugin, struct st_mysql_psmlanguage *);

  if ((res= language->find(current_thd, &m_routine, m_name.str, m_name.length)))
  {
    plugin_unlock(NULL, m_plugin);
    my_error(ER_SP_DOES_NOT_EXIST, MYF(0), "EXTERNAL", m_name.str);
    m_routine= 0;
    goto end;
  }

end:
  DBUG_RETURN(res);
}


sp_instr_external::~sp_instr_external()
{
  if (m_routine)
  {
    struct st_mysql_psmlanguage *language;
    language= plugin_data(m_plugin, struct st_mysql_psmlanguage *);
    language->release(current_thd, m_routine);
    plugin_unlock(NULL, m_plugin);
    m_routine= NULL;
  }
}


int sp_instr_external::execute(THD *thd, select_result *result, uint *nextp)
{
  int res= -1;
  const CSET_STRING query_backup= thd->query_string;
  DBUG_ENTER("sp_instr_external::execute");

  if (thd->is_readonly() && (m_daccess == SP_MODIFIES_SQL_DATA))
  {
    my_error(ER_OPTION_PREVENTS_STATEMENT, MYF(0), "--read-only");
    goto end;
  }

  DBUG_ASSERT(m_routine);

  if (!(res= alloc_query(thd, "", 1)))
  {
    res= exec_external(thd, result, nextp) || thd->is_error();

    if (thd->stmt_da->is_eof())
    {
      thd->protocol->end_statement();
    }

    thd->set_query(query_backup);
    thd->query_name_consts= 0;
    
    if (!thd->is_error())
      thd->stmt_da->reset_diagnostics_area();
  }

end:
  SELECT_LEX *sl= thd->lex->all_selects_list;
  for (; sl; sl= sl->next_select_in_list())
  {
    sl->first_execution= TRUE;
  }

  DBUG_RETURN(res);
}


int sp_instr_external::dispatch_command(enum enum_server_command command,
                                        THD *thd, select_result *result,
                                        char* packet, uint packet_length)
{
  uint dummy;
  DBUG_ENTER("sp_instr_external::dispatch_command");
  m_command= command;
  m_packet= packet;
  m_packet_length= packet_length;

  /* We need to reset statement table list to be PS/SP friendly. */
  m_lex_keeper.reset_statement_table_list();
  
  const CSET_STRING query_backup= thd->query_string;
  int res= m_lex_keeper.reset_lex_and_exec_core(thd, &dummy, FALSE, result, this);
  thd->set_query(query_backup);
  thd->query_name_consts= 0;
  DBUG_RETURN(res);
}
  

int sp_instr_external::exec_core(THD *thd, select_result *result, uint *nextp)
{
  enum enum_server_command command= m_command;
  char* packet= m_packet;
  uint packet_length= m_packet_length;
  bool error= 0;
  DBUG_ENTER("sp_instr_external::exec_core");

  thd->command=command;
  thd->lex->sql_command= SQLCOM_END; /* to avoid confusing VIEW detectors */
  thd->set_time();

  thd->server_status&=
           ~(SERVER_QUERY_NO_INDEX_USED | SERVER_QUERY_NO_GOOD_INDEX_USED);
  thd->stmt_da->reset_diagnostics_area();

  switch (command) {
  case COM_INIT_DB:
  {
    LEX_STRING tmp;
    status_var_increment(thd->status_var.com_stat[SQLCOM_CHANGE_DB]);
    thd->convert_string(&tmp, system_charset_info,
                        packet, packet_length, thd->charset());
    if (!mysql_change_db(thd, &tmp, FALSE))
    {
      general_log_write(thd, command, thd->db, thd->db_length);
      my_ok(thd);
    }
    break;
  }
  case COM_STMT_EXECUTE:
  {
    mysqld_stmt_execute(thd, packet, packet_length);
    break;
  }
  case COM_STMT_FETCH:
  {
    mysqld_stmt_fetch(thd, packet, packet_length);
    break;
  }
  case COM_STMT_SEND_LONG_DATA:
  {
    mysql_stmt_get_longdata(thd, packet, packet_length);
    break;
  }
  case COM_STMT_PREPARE:
  {
    mysqld_stmt_prepare(thd, packet, packet_length);
    break;
  }
  case COM_STMT_CLOSE:
  {
    mysqld_stmt_close(thd, packet);
    break;
  }
  case COM_STMT_RESET:
  {
    mysqld_stmt_reset(thd, packet);
    break;
  }
  case COM_QUERY:
  {
    if (alloc_query(thd, packet, packet_length))
      break;                    // fatal error is set
    MYSQL_QUERY_START(thd->query(), thd->thread_id,
                      (char *) (thd->db ? thd->db : ""),
                      &thd->security_ctx->priv_user[0],
                      (char *) thd->security_ctx->host_or_ip);
    char *packet_end= thd->query() + thd->query_length();
    general_log_write(thd, command, thd->query(), thd->query_length());
    DBUG_PRINT("query",("%-.4096s",thd->query()));
    Parser_state parser_state;
    if (parser_state.init(thd, thd->query(), thd->query_length()))
      break;

    stmt_parse(thd, thd->query(), thd->query_length(), &parser_state);

    while (!thd->killed && (parser_state.m_lip.found_semicolon != NULL) &&
           ! thd->is_error())
    {
      /*
        Multiple queries exist, execute them individually
      */
      char *beginning_of_next_stmt= (char*) parser_state.m_lip.found_semicolon;

      /* Finalize server status flags after executing a statement. */
      thd->update_server_status();
      thd->protocol->end_statement();
      query_cache_end_of_result(thd);
      ulong length= (ulong)(packet_end - beginning_of_next_stmt);

      log_slow_statement(thd);

      /* Remove garbage at start of query */
      while (length > 0 && my_isspace(thd->charset(), *beginning_of_next_stmt))
      {
        beginning_of_next_stmt++;
        length--;
      }

      if (MYSQL_QUERY_DONE_ENABLED())
      {
        MYSQL_QUERY_DONE(thd->is_error());
      }
      MYSQL_QUERY_START(beginning_of_next_stmt, thd->thread_id,
                        (char *) (thd->db ? thd->db : ""),
                        &thd->security_ctx->priv_user[0],
                        (char *) thd->security_ctx->host_or_ip);

      thd->set_query_and_id(beginning_of_next_stmt, length,
                            thd->charset(), next_query_id());
      /*
        Count each statement from the client.
      */
      statistic_increment(thd->status_var.questions, &LOCK_status);
      thd->set_time(); /* Reset the query start time. */
      parser_state.reset(beginning_of_next_stmt, length);
      /* TODO: set thd->lex->sql_command to SQLCOM_END here */
      stmt_parse(thd, beginning_of_next_stmt, length, &parser_state);
    }

    DBUG_PRINT("info",("query ready"));
    break;
  }
  case COM_FIELD_LIST:                // This isn't actually needed
#ifdef DONT_ALLOW_SHOW_COMMANDS
    my_message(ER_NOT_ALLOWED_COMMAND, ER(ER_NOT_ALLOWED_COMMAND),
               MYF(0));	/* purecov: inspected */
    break;
#else
  {
    char *fields, *packet_end= packet + packet_length, *arg_end;
    /* Locked closure of all tables */
    TABLE_LIST table_list;
    LEX_STRING table_name;
    LEX_STRING db;
    /*
      SHOW statements should not add the used tables to the list of tables
      used in a transaction.
    */
    MDL_savepoint mdl_savepoint= thd->mdl_context.mdl_savepoint();

    status_var_increment(thd->status_var.com_stat[SQLCOM_SHOW_FIELDS]);
    if (thd->copy_db_to(&db.str, &db.length))
      break;
    /*
      We have name + wildcard in packet, separated by endzero
      (The packet is guaranteed to end with an end zero)
    */
    arg_end= strend(packet);
    uint arg_length= arg_end - packet;

    /* Check given table name length. */
    if (packet_length - arg_length > NAME_LEN + 1 || arg_length > SAFE_NAME_LEN)
    {
      my_message(ER_UNKNOWN_COM_ERROR, ER(ER_UNKNOWN_COM_ERROR), MYF(0));
      break;
    }
    thd->convert_string(&table_name, system_charset_info,
			packet, arg_length, thd->charset());
    if (check_table_name(table_name.str, table_name.length, FALSE))
    {
      /* this is OK due to convert_string() null-terminating the string */
      my_error(ER_WRONG_TABLE_NAME, MYF(0), table_name.str);
      break;
    }
    packet= arg_end + 1;
    mysql_reset_thd_for_next_command(thd, opt_userstat_running);
    lex_start(thd);
    /* Must be before we init the table list. */
    if (lower_case_table_names)
      table_name.length= my_casedn_str(files_charset_info, table_name.str);
    table_list.init_one_table(db.str, db.length, table_name.str,
                              table_name.length, table_name.str, TL_READ);
    /*
      Init TABLE_LIST members necessary when the undelrying
      table is view.
    */
    table_list.select_lex= &(thd->lex->select_lex);
    thd->lex->
      select_lex.table_list.link_in_list(&table_list,
                                         &table_list.next_local);
    thd->lex->add_to_query_tables(&table_list);

    if (is_infoschema_db(table_list.db, table_list.db_length))
    {
      ST_SCHEMA_TABLE *schema_table= find_schema_table(thd, table_list.alias);
      if (schema_table)
        table_list.schema_table= schema_table;
    }

    uint query_length= (uint) (packet_end - packet); // Don't count end \0
    if (!(fields= (char *) thd->memdup(packet, query_length + 1)))
      break;
    thd->set_query(fields, query_length);
    general_log_print(thd, command, "%s %s", table_list.table_name, fields);

    if (check_table_access(thd, SELECT_ACL, &table_list,
                           TRUE, UINT_MAX, FALSE))
      break;
    /*
      Turn on an optimization relevant if the underlying table
      is a view: do not fill derived tables.
    */
    thd->lex->sql_command= SQLCOM_SHOW_FIELDS;

    mysqld_list_fields(thd,&table_list,fields);
    thd->lex->unit.cleanup();
    /* No need to rollback statement transaction, it's not started. */
    DBUG_ASSERT(thd->transaction.stmt.is_empty());
    close_thread_tables(thd);
    thd->mdl_context.rollback_to_savepoint(mdl_savepoint);

    thd->cleanup_after_query();
    break;
  }
#endif
  case COM_REFRESH:
  {
    int not_used;

    /*
      Initialize thd->lex since it's used in many base functions, such as
      open_tables(). Otherwise, it remains unitialized and may cause crash
      during execution of COM_REFRESH.
    */
    lex_start(thd);
    
    status_var_increment(thd->status_var.com_stat[SQLCOM_FLUSH]);
    ulong options= (ulong) (uchar) packet[0];
    if (trans_commit_implicit(thd))
      break;
    thd->mdl_context.release_transactional_locks();
    if (check_global_access(thd,RELOAD_ACL))
      break;
    general_log_print(thd, command, NullS);
    if (reload_acl_and_cache(thd, options, (TABLE_LIST*) 0, &not_used))
      break;
    if (trans_commit_implicit(thd))
      break;
    close_thread_tables(thd);
    thd->mdl_context.release_transactional_locks();
    my_ok(thd);
    break;
  }
  case COM_STATISTICS:
  {
    STATUS_VAR *current_global_status_var;      // Big; Don't allocate on stack
    ulong uptime;
    uint length;
    ulonglong queries_per_second1000;
    char buff[250];
    uint buff_len= sizeof(buff);

    if (!(current_global_status_var= (STATUS_VAR*)
          thd->alloc(sizeof(STATUS_VAR))))
      break;
    general_log_print(thd, command, NullS);
    status_var_increment(thd->status_var.com_stat[SQLCOM_SHOW_STATUS]);
    calc_sum_of_all_status(current_global_status_var);
    if (!(uptime= (ulong) (thd->start_time - server_start_time)))
      queries_per_second1000= 0;
    else
      queries_per_second1000= thd->query_id * LL(1000) / uptime;

    length= my_snprintf(buff, buff_len - 1,
                        "Uptime: %lu  Threads: %d  Questions: %lu  "
                        "Slow queries: %lu  Opens: %lu  Flush tables: %lu  "
                        "Open tables: %u  Queries per second avg: %u.%03u",
                        uptime,
                        (int) thread_count, (ulong) thd->query_id,
                        current_global_status_var->long_query_count,
                        current_global_status_var->opened_tables,
                        refresh_version,
                        cached_open_tables(),
                        (uint) (queries_per_second1000 / 1000),
                        (uint) (queries_per_second1000 % 1000));
    /* Store the buffer in permanent memory */
    my_ok(thd, 0, 0, buff);
    break;
  }
  case COM_PING:
    status_var_increment(thd->status_var.com_other);
    my_ok(thd);                // Tell client we are alive
    break;
  case COM_PROCESS_INFO:
    status_var_increment(thd->status_var.com_stat[SQLCOM_SHOW_PROCESSLIST]);
    if (!thd->security_ctx->priv_user[0] &&
        check_global_access(thd, PROCESS_ACL))
      break;
    general_log_print(thd, command, NullS);
    mysqld_list_processes(thd,
			  thd->security_ctx->master_access & PROCESS_ACL ? 
			  NullS : thd->security_ctx->priv_user, 0);
    break;
  case COM_PROCESS_KILL:
  {
    status_var_increment(thd->status_var.com_stat[SQLCOM_KILL]);
    ulong id=(ulong) uint4korr(packet);
    sql_kill(thd,id, KILL_CONNECTION_HARD);
    break;
  }
  case COM_SET_OPTION:
  {
    status_var_increment(thd->status_var.com_stat[SQLCOM_SET_OPTION]);
    uint opt_command= uint2korr(packet);

    switch (opt_command) {
    case (int) MYSQL_OPTION_MULTI_STATEMENTS_ON:
      thd->client_capabilities|= CLIENT_MULTI_STATEMENTS;
      my_eof(thd);
      break;
    case (int) MYSQL_OPTION_MULTI_STATEMENTS_OFF:
      thd->client_capabilities&= ~CLIENT_MULTI_STATEMENTS;
      my_eof(thd);
      break;
    default:
      my_message(ER_UNKNOWN_COM_ERROR, ER(ER_UNKNOWN_COM_ERROR), MYF(0));
      break;
    }
    break;
  }
  default:
    my_message(ER_UNKNOWN_COM_ERROR, ER(ER_UNKNOWN_COM_ERROR), MYF(0));
    break;
  }

  /* Finalize server status flags after executing a command. */
  thd->update_server_status();
  thd->protocol->end_statement();
  query_cache_end_of_result(thd);

  if (!thd->is_error() && !thd->killed_errno())
    mysql_audit_general(thd, MYSQL_AUDIT_GENERAL_RESULT, 0, 0);

  mysql_audit_general(thd, MYSQL_AUDIT_GENERAL_STATUS,
                      thd->stmt_da->is_error() ? thd->stmt_da->sql_errno() : 0,
                      command_name[command].str);

  thd->update_all_stats();

  log_slow_statement(thd);

  if (MYSQL_QUERY_DONE_ENABLED() || MYSQL_COMMAND_DONE_ENABLED())
  {
    int res __attribute__((unused));
    res= (int) thd->is_error();
    if (command == COM_QUERY)
    {
      MYSQL_QUERY_DONE(res);
    }
    MYSQL_COMMAND_DONE(res);
  }

  /* report error issued during command execution */
  if (thd->killed_errno() && !thd->stmt_da->is_set())
    thd->send_kill_message();
  if (thd->killed == KILL_BAD_DATA)
  {
    thd->killed= NOT_KILLED;
    thd->mysys_var->abort= 0;
  }

  DBUG_RETURN(error);
}

void sp_instr_external::stmt_parse(THD *thd, char *rawbuf, uint length,
                                   Parser_state *parser_state)
{
  int error __attribute__((unused));
  DBUG_ENTER("sp_instr_external::stmt_parse");
  
  lex_start(thd);
  
  /*mysql_reset_thd_for_next_command(thd);*/
  thd->free_list= 0;
  thd->select_number= 1;
  thd->query_start_used= 0;
  thd->query_start_sec_part_used= 0;
  thd->is_fatal_error= thd->time_zone_used= 0;
  /*
    Clear the status flag that are expected to be cleared at the
    beginning of each SQL statement.
  */
  thd->server_status&= ~SERVER_STATUS_CLEAR_SET;
  /*
    If in autocommit mode and not in a transaction, reset
    OPTION_STATUS_NO_TRANS_UPDATE | OPTION_KEEP_LOG to not get warnings
    in ha_rollback_trans() about some tables couldn't be rolled back.
  */
  if (!thd->in_multi_stmt_transaction_mode())
  {
    thd->variables.option_bits&= ~OPTION_KEEP_LOG;
    thd->transaction.all.modified_non_trans_table= FALSE;
  }
  thd->thread_specific_used= FALSE;
  if (opt_bin_log)
  {
    reset_dynamic(&thd->user_var_events);
    thd->user_var_events_alloc= thd->mem_root;
  }
  thd->clear_error();
  thd->stmt_da->reset_diagnostics_area();
  thd->warning_info->reset_for_next_command();
  thd->rand_used= 0;
  thd->sent_row_count= thd->examined_row_count= 0;
  thd->accessed_rows_and_keys= 0;
  thd->query_plan_flags= QPLAN_INIT;
  thd->query_plan_fsort_passes= 0;
  thd->set_current_stmt_binlog_format_row();

  if (query_cache_send_result_to_client(thd, rawbuf, length) <= 0)
  {
    LEX *lex= thd->lex;

    bool err= parse_sql(thd, parser_state, NULL);

    if (!err)
    {
#ifndef NO_EMBEDDED_ACCESS_CHECKS
      if (mqh_used && thd->user_connect &&
          check_mqh(thd, lex->sql_command))
      {
        thd->net.error = 0;
      }
      else
#endif
      {
        if (! thd->is_error())
        {
          const char *found_semicolon= parser_state->m_lip.found_semicolon;
          /*
            Binlog logs a string starting from thd->query and having length
            thd->query_length; so we set thd->query_length correctly (to not
            log several statements in one event, when we executed only first).
            We set it to not see the ';' (otherwise it would get into binlog
            and Query_log_event::print() would give ';;' output).
            This also helps display only the current query in SHOW
            PROCESSLIST.
            Note that we don't need LOCK_thread_count to modify query_length.
          */
          if (found_semicolon && (ulong) (found_semicolon - thd->query()))
            thd->set_query_inner(thd->query(),
                                 (uint32) (found_semicolon -
                                           thd->query() - 1),
                                 thd->charset());
          /* Actually execute the query */
          if (found_semicolon)
          {
            lex->safe_to_cache_query= 0;
            thd->server_status|= SERVER_MORE_RESULTS_EXISTS;
          }
          lex->set_trg_event_type_for_tables();
          MYSQL_QUERY_EXEC_START(thd->query(),
                                 thd->thread_id,
                                 (char *) (thd->db ? thd->db : ""),
                                 &thd->security_ctx->priv_user[0],
                                 (char *) thd->security_ctx->host_or_ip,
                                 0);

          error= mysql_execute_command(thd);
          MYSQL_QUERY_EXEC_DONE(error);
        }
      }
    }
    else
    {
      DBUG_ASSERT(thd->is_error());
      DBUG_PRINT("info",("Command aborted. Fatal_error: %d",
                         thd->is_fatal_error));

      query_cache_abort(&thd->query_cache_tls);
    }
    if (thd->lex->sphead)
    {
      delete thd->lex->sphead;
      thd->lex->sphead= 0;
    }
    lex->unit.cleanup();
    thd_proc_info(thd, "freeing items");
    thd->end_statement();
    thd->cleanup_after_query();
    thd->change_list.empty();
  }
  else
  {
    /* Update statistics for getting the query from the cache */
    thd->lex->sql_command= SQLCOM_SELECT;
  }

  DBUG_VOID_RETURN;
}


int sp_instr_external::exec_external(THD *thd, select_result *result, uint *nextp)
{
  struct st_mysql_psmlanguage *language;
  int res= -1;
  DBUG_ENTER("sp_instr_external::exec_external");
  
  if ((language= plugin_data(m_plugin, struct st_mysql_psmlanguage *)))
  {
    sp_external_data context(thd, result, this);

    switch (m_daccess) {
    case SP_NO_SQL:
    case SP_READS_SQL_DATA:
      context.is_readonly= TRUE;
      break;
    case SP_MODIFIES_SQL_DATA:
      context.is_readonly= FALSE;
      break;
    default:
      break;
    }

    thd->proc_info= "external routine";

    res= language->execute(m_routine, &context);

    if (context.cur_db_changed && !thd->killed)
      res|= mysql_change_db(thd, &context.saved_db_name, TRUE);
  }
  
  if (res && !(thd->is_error() || thd->killed))
  {
    if (thd->net.last_error[0])
      my_error(ER_UNKNOWN_ERROR, MYF(0), thd->net.last_error);
    else
      my_error(ER_UNKNOWN_ERROR, MYF(0), "Something went wrong");
  }

  *nextp= m_ip+1;
  DBUG_RETURN(res || thd->is_error());
}


void sp_instr_external::print(String *str)
{
}


int 
sp_instr_external::psm_field_ptr(MYSQL_PSM_CONTEXT context, int idx,
                                 int *field_type, void **ptr, int *length)
{
  sp_external_data *ctx = (sp_external_data *) context;
  Field *field;
  DBUG_ENTER("sp_instr_external::psm_field_ptr");
    
  if (idx >= 0 && (uint) idx < ctx->i->m_ctx->max_var_index())
    field= ctx->spcont->m_var_table->field[idx];
  else
  if (idx == -1 && ctx->spcont->m_return_value_fld)
  {
    ctx->spcont->m_return_value_set= TRUE;
    field= ctx->spcont->m_return_value_fld;
  }
  else
    goto err;
  
  *field_type= field->type();
  *ptr= field->ptr;
  *length= field->field_length;
  DBUG_RETURN(0);

err:
  DBUG_RETURN(-1);
}


int 
sp_instr_external::psm_field_metadata(MYSQL_PSM_CONTEXT context, int idx,
                                      int *max_length, char *maybe_null,
                                      char *const_item, char *arg_type,
                                      const char **attributes,
                                      int *attribute_length)
{
  sp_external_data *ctx = (sp_external_data *) context;
  Field *field;
  DBUG_ENTER("sp_instr_external::psm_field_metadata");
    
  if (idx >= 0 && (uint) idx < ctx->i->m_ctx->max_var_index())
    field= ctx->spcont->m_var_table->field[idx];
  else
  if (idx == -1 && ctx->spcont->m_return_value_fld)
  {
    ctx->spcont->m_return_value_set= TRUE;
    field= ctx->spcont->m_return_value_fld;
  }
  else
    goto err;
  
  *max_length= field->max_display_length();
  *maybe_null= (my_bool) (field->null_ptr != 0);
  *const_item= (my_bool) 0;
  *arg_type= (char) field->result_type();
  *attributes= field->field_name;
  *attribute_length= strlen(field->field_name);

  DBUG_RETURN(0);

err:
  DBUG_RETURN(-1);
}


int 
sp_instr_external::psm_store_null(MYSQL_PSM_CONTEXT context, int idx)
{
  sp_external_data *ctx = (sp_external_data *) context;
  Field *field;
  DBUG_ENTER("sp_instr_external::psm_store_null");
    
  if (idx >= 0 && (uint) idx < ctx->i->m_ctx->max_var_index())
    field= ctx->spcont->m_var_table->field[idx];
  else
  if (idx == -1 && ctx->spcont->m_return_value_fld)
  {
    ctx->spcont->m_return_value_set= TRUE;
    field= ctx->spcont->m_return_value_fld;
  }
  else
  {
    int rc= -1;
    if (idx == -1 && ctx->result_sets &&
        ctx->column_id >= 0 && ctx->column_id < ctx->column_max)
    {
      RestoreProtocol restore(ctx);
      rc= ctx->thd->protocol->store_null() ? -1 : 0;
      ctx->column_id++;
    }
    DBUG_RETURN(rc);
  }
  
  field->set_null();
  
  DBUG_RETURN(0);
}

int 
sp_instr_external::psm_rsstore_null(MYSQL_PSM_CONTEXT context, int idx)
{
  sp_external_data *ctx = (sp_external_data *) context;
  DBUG_ENTER("sp_instr_external::psm_rsstore_null");
  if (idx != -1 || ctx->spcont->m_return_value_fld)
    DBUG_RETURN(psm_store_null(context, idx));

  int rc= -1;
  if (idx == -1 && ctx->result_sets &&
      ctx->column_id >= 0 && ctx->column_id < ctx->column_max)
  {
    Item *save_free_list= ctx->thd->free_list;
    rc= ctx->rs_items.push_back(new (&ctx->rs_mem_root) Item_null, 
                                &ctx->rs_mem_root) ? -1 : 0;
    ctx->thd->free_list= save_free_list;
    ctx->column_id++;
  }
  DBUG_RETURN(rc);
}

int 
sp_instr_external::psm_store_string(MYSQL_PSM_CONTEXT context, int idx,
                                    const char *str, int length,
                                    const struct charset_info_st *cs)
{
  sp_external_data *ctx = (sp_external_data *) context;
  Field *field;
  DBUG_ENTER("sp_instr_external::psm_store_string");
  
  if (cs == NULL)
    cs= system_charset_info;
    
  if (idx >= 0 && (uint) idx < ctx->i->m_ctx->max_var_index())
    field= ctx->spcont->m_var_table->field[idx];
  else
  if (idx == -1 && ctx->spcont->m_return_value_fld)
  {
    ctx->spcont->m_return_value_set= TRUE;
    field= ctx->spcont->m_return_value_fld;
  }
  else
  {
    int rc= -1;
    if (idx == -1 && ctx->result_sets &&
        ctx->column_id >= 0 && ctx->column_id < ctx->column_max)
    {
      RestoreProtocol restore(ctx);
      rc= ctx->thd->protocol->store(str, length, cs) ? -1 : 0;
      ctx->column_id++;
    }
    DBUG_RETURN(rc);
  }
  
  field->set_notnull();
  field->store(str, length, cs);

  DBUG_RETURN(0);
}

int 
sp_instr_external::psm_rsstore_string(MYSQL_PSM_CONTEXT context, int idx,
                                    const char *str, int length,
                                    const struct charset_info_st *cs)
{
  sp_external_data *ctx = (sp_external_data *) context;
  DBUG_ENTER("sp_instr_external::psm_rsstore_string");

  if (idx != -1 || ctx->spcont->m_return_value_fld)
    DBUG_RETURN(psm_store_string(context, idx, str, length, cs));

  if (cs == NULL)
    cs= system_charset_info;
    
  int rc= -1;
  if (idx == -1 && ctx->result_sets &&
      ctx->column_id >= 0 && ctx->column_id < ctx->column_max)
  {
    Item *save_free_list= ctx->thd->free_list;
    const char *s= (char*) memdup_root(&ctx->rs_mem_root, str, length);
    rc= ctx->rs_items.push_back(new (&ctx->rs_mem_root) Item_string(s, length, cs),
                                &ctx->rs_mem_root) ? -1 : 0;
    ctx->thd->free_list= save_free_list;
    ctx->column_id++;
  }
  DBUG_RETURN(rc);
}

int 
sp_instr_external::psm_store_double(MYSQL_PSM_CONTEXT context, int idx,
                                    double value, int precision)
{
  sp_external_data *ctx = (sp_external_data *) context;
  Field *field;
  DBUG_ENTER("sp_instr_external::psm_store_double");
    
  if (idx >= 0 && (uint) idx < ctx->i->m_ctx->max_var_index())
    field= ctx->spcont->m_var_table->field[idx];
  else
  if (idx == -1 && ctx->spcont->m_return_value_fld)
  {
    ctx->spcont->m_return_value_set= TRUE;
    field= ctx->spcont->m_return_value_fld;
  }
  else
  {
    int rc= -1;
    if (idx == -1 && ctx->result_sets &&
        ctx->column_id >= 0 && ctx->column_id < ctx->column_max)
    {
      RestoreProtocol restore(ctx);
      rc= ctx->thd->protocol->store(value, precision,
                                    &ctx->i->m_str_value) ? -1 : 0;
      ctx->column_id++;
    }
    DBUG_RETURN(rc);
  }
  
  field->set_notnull();
  field->store(value);

  DBUG_RETURN(0);
}

int 
sp_instr_external::psm_rsstore_double(MYSQL_PSM_CONTEXT context, int idx,
                                    double value, int precision)
{
  sp_external_data *ctx = (sp_external_data *) context;
  DBUG_ENTER("sp_instr_external::psm_rsstore_double");
    
  if (idx != -1 || ctx->spcont->m_return_value_fld)
    DBUG_RETURN(psm_store_double(context, idx, value, precision));
    
  int rc= -1;
  if (idx == -1 && ctx->result_sets &&
      ctx->column_id >= 0 && ctx->column_id < ctx->column_max)
  {
    char buff[128];
    String tmp(buff, sizeof(buff), &my_charset_bin);
    tmp.set_real(value, precision, &my_charset_bin);
    Item *save_free_list= ctx->thd->free_list;
    const char *s= (char*) strmake_root(&ctx->rs_mem_root, tmp.ptr(), tmp.length());
    rc= ctx->rs_items.push_back(new (&ctx->rs_mem_root) Item_float(s, value, precision, 
                                                                   tmp.length()),
                                &ctx->rs_mem_root) ? -1 : 0;
    ctx->thd->free_list= save_free_list;
    ctx->column_id++;
  }
  DBUG_RETURN(rc);
}


int 
sp_instr_external::psm_store_integer(MYSQL_PSM_CONTEXT context, int idx,
                                    long long value, char unsigned_flag)
{
  sp_external_data *ctx = (sp_external_data *) context;
  Field *field;
  DBUG_ENTER("sp_instr_external::psm_store_integer");
    
  if (idx >= 0 && (uint) idx < ctx->i->m_ctx->max_var_index())
    field= ctx->spcont->m_var_table->field[idx];
  else
  if (idx == -1 && ctx->spcont->m_return_value_fld)
  {
    ctx->spcont->m_return_value_set= TRUE;
    field= ctx->spcont->m_return_value_fld;
  }
  else
  {
    int rc= -1;
    if (idx == -1 && ctx->result_sets &&
        ctx->column_id >= 0 && ctx->column_id < ctx->column_max)
    {
      RestoreProtocol restore(ctx);
      rc= ctx->thd->protocol->store_longlong(value, unsigned_flag) ? -1 : 0;
      ctx->column_id++;
    }
    DBUG_RETURN(rc);
  }
  
  field->set_notnull();
  field->store((longlong) value, unsigned_flag);

  DBUG_RETURN(0);
}


int 
sp_instr_external::psm_rsstore_integer(MYSQL_PSM_CONTEXT context, int idx,
                                    long long value, char unsigned_flag)
{
  sp_external_data *ctx = (sp_external_data *) context;
  DBUG_ENTER("sp_instr_external::psm_rsstore_integer");
  
  if (idx != -1 || ctx->spcont->m_return_value_fld)
    DBUG_RETURN(psm_store_integer(context, idx, value, unsigned_flag));

  int rc= -1;
  if (idx == -1 && ctx->result_sets &&
      ctx->column_id >= 0 && ctx->column_id < ctx->column_max)
  {
    Item *save_free_list= ctx->thd->free_list;
    rc= ctx->rs_items.push_back(unsigned_flag ?
                                new (&ctx->rs_mem_root) Item_uint((ulonglong) value) :
                                new (&ctx->rs_mem_root) Item_int(value),
                                &ctx->rs_mem_root) ? -1 : 0;
    ctx->thd->free_list= save_free_list;
    ctx->column_id++;
  }
  DBUG_RETURN(rc);
}

int 
sp_instr_external::psm_store_time(MYSQL_PSM_CONTEXT context, int idx,
                                  struct st_mysql_time *ltime)
{
  sp_external_data *ctx = (sp_external_data *) context;
  Field *field;
  DBUG_ENTER("sp_instr_external::psm_store_time");
    
  if (idx >= 0 && (uint) idx < ctx->i->m_ctx->max_var_index())
    field= ctx->spcont->m_var_table->field[idx];
  else
  if (idx == -1 && ctx->spcont->m_return_value_fld)
  {
    ctx->spcont->m_return_value_set= TRUE;
    field= ctx->spcont->m_return_value_fld;
  }
  else
  {
    int rc= -1;
    if (idx == -1 && ctx->result_sets && 
        ctx->column_id >= 0 && ctx->column_id < ctx->column_max)
    {
      RestoreProtocol restore(ctx);
      rc= ctx->thd->protocol->store(ltime,0) ? -1 : 0;
      ctx->column_id++;
    }
    DBUG_RETURN(-1);
  }
  
  field->set_notnull();
  field->store_time(ltime);

  DBUG_RETURN(0);
}

int 
sp_instr_external::psm_rsstore_time(MYSQL_PSM_CONTEXT context, int idx,
                                  struct st_mysql_time *ltime)
{
  sp_external_data *ctx = (sp_external_data *) context;
  DBUG_ENTER("sp_instr_external::psm_rsstore_time");
    
  if (idx != -1 || ctx->spcont->m_return_value_fld)
    DBUG_RETURN(psm_store_time(context, idx, ltime));

  int rc= -1;
  if (idx == -1 && ctx->result_sets && 
    ctx->column_id >= 0 && ctx->column_id < ctx->column_max)
  {
    Item *save_free_list= ctx->thd->free_list;
    rc= ctx->rs_items.push_back(new (&ctx->rs_mem_root) sp_Item_time(*ltime),
                                &ctx->rs_mem_root) ? -1 : 0;
    ctx->thd->free_list= save_free_list;
    ctx->column_id++;
  }
  DBUG_RETURN(-1);
}
    
int 
sp_instr_external::psm_val_null(MYSQL_PSM_CONTEXT context, int idx)
{
  sp_external_data *ctx = (sp_external_data *) context;
  Field *field;
  DBUG_ENTER("sp_instr_external::psm_val_null");
    
  if (idx >= 0 && (uint) idx < ctx->i->m_ctx->max_var_index())
    field= ctx->spcont->m_var_table->field[idx];
  else
  if (idx == -1 && ctx->spcont->m_return_value_fld)
    field= ctx->spcont->m_return_value_fld;
  else
    goto err;
  
  DBUG_RETURN(field->is_null() ? 1 : 0);

err:
  DBUG_RETURN(-1);
}

long long 
sp_instr_external::psm_val_integer(MYSQL_PSM_CONTEXT context, int idx)
{
  sp_external_data *ctx = (sp_external_data *) context;
  Field *field;
  DBUG_ENTER("sp_instr_external::psm_val_integer");
    
  if (idx >= 0 && (uint) idx < ctx->i->m_ctx->max_var_index())
    field= ctx->spcont->m_var_table->field[idx];
  else
  if (idx == -1 && ctx->spcont->m_return_value_fld)
    field= ctx->spcont->m_return_value_fld;
  else
    goto err;
  
  DBUG_RETURN((long long) field->val_int());

err:
  DBUG_RETURN(-1);
}

double
sp_instr_external::psm_val_double(MYSQL_PSM_CONTEXT context, int idx)
{
  sp_external_data *ctx = (sp_external_data *) context;
  Field *field;
  DBUG_ENTER("sp_instr_external::psm_val_double");
    
  if (idx >= 0 && (uint) idx < ctx->i->m_ctx->max_var_index())
    field= ctx->spcont->m_var_table->field[idx];
  else
  if (idx == -1 && ctx->spcont->m_return_value_fld)
    field= ctx->spcont->m_return_value_fld;
  else
    goto err;
  
  DBUG_RETURN(field->val_real());

err:
  DBUG_RETURN(-1);
}

const char* 
sp_instr_external::psm_val_string(MYSQL_PSM_CONTEXT context, int idx,
                                  char *buf, int *length,
                                  const struct charset_info_st **cs)
{
  sp_external_data *ctx = (sp_external_data *) context;
  String *str, buffer(buf, *length, &my_charset_bin);
  Field *field;
  DBUG_ENTER("sp_instr_external::psm_val_string");
    
  if (idx >= 0 && (uint) idx < ctx->i->m_ctx->max_var_index())
    field= ctx->spcont->m_var_table->field[idx];
  else
  if (idx == -1 && ctx->spcont->m_return_value_fld)
    field= ctx->spcont->m_return_value_fld;
  else
    goto err;
  
  str= field->val_str(&buffer, &ctx->i->m_str_value);
  *length= str->length();
  *cs= str->charset();
  
  DBUG_RETURN(str->ptr());

err:
  DBUG_RETURN(NULL);
}

bool sp_external_data::send_fields()
{
  DBUG_ASSERT(field_list.elements);

  if (sent_eof || column_max != -1 ||
      thd->protocol->send_result_set_metadata(&field_list,
                                 Protocol::SEND_NUM_ROWS | 
                                 Protocol::SEND_EOF))
    return TRUE;

  column_max= field_list.elements;
  column_id= -1;
  field_list.empty();
  return FALSE;
}


bool sp_external_data::rssend_fields()
{
  DBUG_ASSERT(field_list.elements);

  if (sent_eof || column_max != -1 ||
      result->send_result_set_metadata(field_list,
                          Protocol::SEND_NUM_ROWS | 
                          Protocol::SEND_EOF))
    return TRUE;

  column_max= field_list.elements;
  column_id= -1;
  field_list.empty();
  return FALSE;
}


int
sp_instr_external::psm_row_prepare(MYSQL_PSM_CONTEXT context)
{
  int result= -1;
  sp_external_data *ctx = (sp_external_data *) context;
  DBUG_ENTER("sp_instr_external::psm_row_prepare");

  if (ctx->spcont->m_return_value_fld || !ctx->result_sets)
    goto err;
  else
  {
    RestoreProtocol restore(ctx);
    Protocol *protocol= ctx->thd->protocol;
    
    if (!ctx->field_list.elements || !ctx->send_fields())
    {
      protocol->prepare_for_resend();
      result= 0;
      ctx->column_id= 0;
    }
  }
  DBUG_RETURN(0);
err:
  DBUG_RETURN(result);
}

int
sp_instr_external::psm_row_send(MYSQL_PSM_CONTEXT context)
{
  int result= -1;
  sp_external_data *ctx = (sp_external_data *) context;
  DBUG_ENTER("sp_instr_external::psm_row_send");
  
  if (ctx->spcont->m_return_value_fld || !ctx->result_sets ||
      ctx->column_max < 1 || ctx->column_id != ctx->column_max)
    goto err;
  else
  {
    RestoreProtocol restore(ctx);
    if (!ctx->field_list.elements &&
        !ctx->thd->protocol->write())
    {
      result= 0;
      ctx->column_id= -1;
    }
  }
  
err:
  DBUG_RETURN(result);
}

int
sp_instr_external::psm_row_send_eof(MYSQL_PSM_CONTEXT context)
{
  int result= -1;
  sp_external_data *ctx = (sp_external_data *) context;
  DBUG_ENTER("sp_instr_external::psm_row_send_eof");

  if (ctx->spcont->m_return_value_fld || !ctx->result_sets)
    goto err;
  else
  {
    RestoreProtocol restore(ctx);

    if (!ctx->field_list.elements || !ctx->send_fields())
    {
      result= 0;

      if (--(ctx->result_sets))
        ctx->thd->server_status|= SERVER_MORE_RESULTS_EXISTS;

      my_eof(ctx->thd);
      ctx->sent_eof= TRUE;
      ctx->column_max= -1;
    }
  }
  
err:
  DBUG_RETURN(result);
}

int
sp_instr_external::psm_rsrow_prepare(MYSQL_PSM_CONTEXT context)
{
  int result= -1;
  sp_external_data *ctx = (sp_external_data *) context;
  DBUG_ENTER("sp_instr_external::psm_rsrow_prepare");

  if (ctx->spcont->m_return_value_fld || !ctx->result_sets)
    goto err;
  else
  {
    if (!ctx->field_list.elements || !ctx->rssend_fields())
    {
      if (!alloc_root_inited(&ctx->rs_mem_root))
        init_alloc_root(&ctx->rs_mem_root, 4096, 4096);
      ctx->rs_items.empty();
      free_root(&ctx->rs_mem_root, MYF(MY_MARK_BLOCKS_FREE));
      result= 0;
      ctx->column_id= 0;
    }
  }
  DBUG_RETURN(0);
err:
  DBUG_RETURN(result);
}

int
sp_instr_external::psm_rsrow_send(MYSQL_PSM_CONTEXT context)
{
  int result= -1;
  sp_external_data *ctx = (sp_external_data *) context;
  DBUG_ENTER("sp_instr_external::psm_rsrow_send");
  
  if (ctx->spcont->m_return_value_fld || !ctx->result_sets ||
      ctx->column_max < 1 || ctx->column_id != ctx->column_max)
    goto err;
  else
  {
    if (!ctx->result->send_data(ctx->rs_items))
    {
      result= 0;
      ctx->column_id= -1;
      ctx->rs_items.empty();
      free_root(&ctx->rs_mem_root, MYF(MY_MARK_BLOCKS_FREE));      
    }
  }
  
err:
  DBUG_RETURN(result);
}

int
sp_instr_external::psm_rsrow_send_eof(MYSQL_PSM_CONTEXT context)
{
  int result= -1;
  sp_external_data *ctx = (sp_external_data *) context;
  DBUG_ENTER("sp_instr_external::psm_rsrow_send_eof");

  if (ctx->spcont->m_return_value_fld || !ctx->result_sets)
    goto err;
  else
  {
    if (!ctx->field_list.elements || !ctx->rssend_fields())
    {
      result= 0;
      --(ctx->result_sets);
      ctx->result->send_eof();
      ctx->sent_eof= TRUE;
      ctx->column_max= -1;
    }
  }
  
err:
  DBUG_RETURN(result);
}

int
sp_instr_external::psm_row_field(MYSQL_PSM_CONTEXT context, const char *title,
                                 int field_type, int size, int precision)
{
  sp_external_data *ctx = (sp_external_data *) context;
  Item *item;
  DBUG_ENTER("sp_instr_external::psm_row_field");

  if (ctx->spcont->m_return_value_fld || !ctx->result_sets ||
      ctx->column_max != -1)
    goto err;

  if (ctx->sent_eof)
  {
    THD *thd= ctx->thd;
    longlong row_count= thd->get_row_count_func();
    my_ok(thd, (ulong) (row_count < 0 ? 0 : row_count));
    ctx->sent_eof= FALSE;
  }
  
  title= ctx->thd->strdup(title);

  switch (field_type) {
  case MYSQL_TYPE_STRING:
    if (!(item= new Item_empty_string(title, size)))
      goto err;
    break;
  case MYSQL_TYPE_TINY:
  case MYSQL_TYPE_SHORT:
  case MYSQL_TYPE_LONG:
  case MYSQL_TYPE_LONGLONG:
  case MYSQL_TYPE_INT24:
    if (!(item= new Item_return_int(title, size, (enum_field_types)field_type)))
      goto err;
    break;
  case MYSQL_TYPE_DATE:
    if (!(item= new Item_return_date_time(title, MAX_DATE_WIDTH, (enum_field_types)field_type)))
      goto err;
    break;
  case MYSQL_TYPE_TIME:
    if (!(item= new Item_return_date_time(title, MAX_TIME_FULL_WIDTH, (enum_field_types)field_type)))
      goto err;
    break;
  case MYSQL_TYPE_TIMESTAMP:
  case MYSQL_TYPE_DATETIME:
    if (!(item= new Item_return_date_time(title, MAX_DATETIME_WIDTH, (enum_field_types)field_type)))
      goto err;
    break;
  case MYSQL_TYPE_FLOAT:
  case MYSQL_TYPE_DOUBLE:
    if (!(item= new Item_float(title, 0.0, NOT_FIXED_DEC, size)))
      goto err;
    break;
  case MYSQL_TYPE_DECIMAL:
    if (!(item= new Item_decimal((longlong)0, false)))
      goto err;
    item->decimals= precision;
    item->max_length= size;
    if (item->unsigned_flag == 0)
      item->max_length+= 1;
    if (item->decimals)
      item->max_length+= 1;
    item->set_name(title, strlen(title), system_charset_info);
    break;
  case MYSQL_TYPE_TINY_BLOB:
  case MYSQL_TYPE_MEDIUM_BLOB:
  case MYSQL_TYPE_LONG_BLOB:
  case MYSQL_TYPE_BLOB:
    if (!(item= new Item_blob(title, size)))
      goto err;
    break;
  default:
    goto err;
  }

  ctx->field_list.push_back(item);

  DBUG_RETURN(0);

err:
  DBUG_RETURN(-1);
}    


sp_external_data::sp_external_data(THD *thd_arg, select_result *result_arg,
                                   sp_instr_external *i_arg)
  : i(i_arg), result(result_arg),
    result_sets(i->m_result_sets), data_access(i->m_daccess),
    is_readonly(thd_arg->is_readonly()), sent_eof(FALSE),
    cur_db_changed(FALSE), spcont(thd_arg->spcont),
    column_id(-1), column_max(-1),

    saved_context(thd_arg->external_data),
    saved_protocol(thd_arg->protocol), 
    saved_protocol_text(thd_arg->protocol_text),
    saved_protocol_binary(thd_arg->protocol_binary),
    save_proc_info(thd_arg->proc_info),
    save_readonly(thd_arg->opt_readonly_ptr),
    save_client_capabilities(thd_arg->client_capabilities),
    save_net(thd_arg->net),

    mysql(0), client_stmt_id(0), client_param_count(0),
    client_params(0), extra_data(0), extra_length(0),
    cur_data(0), first_data(0), data_tail(&first_data),
    current_stmt(0),

    protocol_text(thd_arg),
    protocol_binary(thd_arg)
{
  cb= result ? &psm_rs_callbacks : &psm_callbacks;
  thd= thd_arg;
  psm_phase= 0;
  arg_count= i->m_ctx->max_var_index();
  
  save_packet.swap(thd->packet);
  my_net_init(&thd->net, 0);
  
  thd->external_data= this;
  thd->opt_readonly_ptr= &is_readonly;

  thd->protocol_binary= &protocol_binary;
  thd->protocol= thd->protocol_text= &protocol_text;
  thd->client_capabilities= 0;
  clear_alloc_root(&rs_mem_root);
}


sp_external_data::~sp_external_data()
{
  thd->external_data= saved_context;
  thd->protocol= saved_protocol;
  thd->protocol_text= saved_protocol_text;
  thd->protocol_binary= saved_protocol_binary;
  thd->proc_info= save_proc_info;
  thd->opt_readonly_ptr= save_readonly;
  thd->client_capabilities= save_client_capabilities;

  net_end(&thd->net);
  if (thd->net.last_error[0])
  {
    memcpy(save_net.last_error, thd->net.last_error, 
           sizeof(save_net.last_error));
  }           
  thd->net= save_net;
  save_packet.swap(thd->packet);
  if (alloc_root_inited(&rs_mem_root))
    free_root(&rs_mem_root, MYF(0));
}


static const char *get_client_error(unsigned int err)
{
#if defined(HAVE_CC_WEAK_ATTRIBUTE) || defined(HAVE_CC_WEAK_PRAGMA)
  const char **error_messages= client_errors;
#else
  const char **error_messages= NULL;
#endif
  if (error_messages)
    return error_messages[err - CR_MIN_ERROR];
  return "unspecified error";
}


/*
  Set statement error code, sqlstate, and error message.
*/

static void ext_stmt_errmsg(MYSQL_STMT * stmt, NET *net)
{
  DBUG_ENTER("ext_stmt_errmsg");
  DBUG_PRINT("enter", ("error: %d/%s '%s'",
                       net->last_errno,
                       net->sqlstate,
                       net->last_error));
  DBUG_ASSERT(stmt != 0);

  stmt->last_errno= net->last_errno;
  if (net->last_error && net->last_error[0])
    strmov(stmt->last_error, net->last_error);
  strmov(stmt->sqlstate, net->sqlstate);

  DBUG_VOID_RETURN;
}


/*
  Reads error information from the MYSQL_DATA and puts
  it into proper MYSQL members

  SYNOPSIS
    embedded_get_error()
    mysql        connection handler
    data         query result

  NOTES
    after that function error information will be accessible
       with usual functions like mysql_error()
    data is my_free-d in this function
    most of the data is stored in data->embedded_info structure
*/

static void embedded_get_error(MYSQL *mysql, MYSQL_DATA *data)
{
  NET *net= &mysql->net;
  struct embedded_query_result *ei= data->embedded_info;
  net->last_errno= ei->last_errno;
  strmake(net->last_error, ei->info, sizeof(net->last_error));
  memcpy(net->sqlstate, ei->sqlstate, sizeof(net->sqlstate));
  mysql->server_status= ei->server_status;
  my_free(data);
}


static my_bool
ext_advanced_command(MYSQL *mysql, enum enum_server_command command,
             const uchar *header, ulong header_length,
             const uchar *arg, ulong arg_length, my_bool skip_check,
                     MYSQL_STMT *stmt)
{
  my_bool result= 1;
  THD *thd=(THD *) mysql->thd;
  sp_external_data *emb= thd->external_data;
  NET *net= &mysql->net;

  emb->clear_data_list();
  /* Check that we are calling the client functions in right order */
  if (mysql->status != MYSQL_STATUS_READY)
  {
    set_mysql_error(mysql, CR_COMMANDS_OUT_OF_SYNC, unknown_sqlstate);
    goto end;
  }

  /* Clear result variables */
  emb->clear_error();
  thd->stmt_da->reset_diagnostics_area();
  mysql->affected_rows= ~(my_ulonglong) 0;
  mysql->field_count= 0;
  net_clear_error(net);
  emb->current_stmt= stmt;

  //thd->store_globals();                // Fix if more than one connect

  /* 
     We have to call free_old_query before we start to fill mysql->fields 
     for new query. In the case of embedded server we collect field data
     during query execution (not during data retrieval as it is in remote
     client). So we have to call free_old_query here
  */
  free_old_query(mysql);

  emb->extra_length= arg_length;
  emb->extra_data= (char *)arg;
  if (header)
  {
    arg= header;
    arg_length= header_length;
  }

  result= emb->i->dispatch_command(command, thd, NULL, (char *) arg, arg_length + 1);
  emb->cur_data= 0;
  thd->mysys_var= NULL;

  if (!skip_check)
    result= thd->is_error() ? -1 : 0;

end:
  thd->mysys_var= NULL;
  return result;
}


static void ext_flush_use_result(MYSQL *mysql)
{
  THD *thd= (THD*) mysql->thd;
  sp_external_data *emb= thd->external_data;
  DBUG_ASSERT(emb->mysql == mysql);
  if (emb->cur_data)
  {
    free_rows(emb->cur_data);
    emb->cur_data= 0;
  }
  else if (emb->first_data)
  {
    MYSQL_DATA *data= emb->first_data;
    emb->first_data= data->embedded_info->next;
    free_rows(data);
  }
}


/*
  reads dataset from the next query result

  SYNOPSIS
  emb_read_rows()
  mysql        connection handle
  other parameters are not used

  NOTES
    It just gets next MYSQL_DATA from the result's queue

  RETURN
    pointer to MYSQL_DATA with the coming recordset
*/

static MYSQL_DATA *
ext_read_rows(MYSQL *mysql, MYSQL_FIELD *mysql_fields __attribute__((unused)),
          unsigned int fields __attribute__((unused)))
{
  THD *thd= (THD*) mysql->thd;
  sp_external_data *emb= thd->external_data;
  MYSQL_DATA *result= emb->cur_data;
  DBUG_ASSERT(emb->mysql == mysql);
  emb->cur_data= 0;
  if (result->embedded_info->last_errno)
  {
    embedded_get_error(mysql, result);
    return NULL;
  }
  *result->embedded_info->prev_ptr= NULL;
  return result;
}


static MYSQL_FIELD *ext_list_fields(MYSQL *mysql)
{
  MYSQL_DATA *res;
  if (ext_read_query_result(mysql))
    return 0;
  THD *thd= (THD*) mysql->thd;
  sp_external_data *emb= thd->external_data;
  res= emb->cur_data;
  emb->cur_data= 0;
  mysql->field_alloc= res->alloc;
  my_free(res);
  mysql->status= MYSQL_STATUS_READY;
  return mysql->fields;
}


static my_bool ext_read_prepare_result(MYSQL *mysql, MYSQL_STMT *stmt)
{
  THD *thd= (THD*) mysql->thd;
  sp_external_data *emb= thd->external_data;
  MYSQL_DATA *res;

  DBUG_ASSERT(emb->mysql == mysql);
  stmt->stmt_id= emb->client_stmt_id;
  stmt->param_count= emb->client_param_count;
  stmt->field_count= 0;
  mysql->warning_count= thd->warning_info->statement_warn_count();

  if (emb->first_data)
  {
    if (ext_read_query_result(mysql))
      return 1;
    stmt->field_count= mysql->field_count;
    mysql->status= MYSQL_STATUS_READY;
    res= emb->cur_data;
    emb->cur_data= NULL;
    if (!(mysql->server_status & SERVER_STATUS_AUTOCOMMIT))
      mysql->server_status|= SERVER_STATUS_IN_TRANS;

    stmt->fields= mysql->fields;
    stmt->mem_root= res->alloc;
    mysql->fields= NULL;
    my_free(res);
  }

  return 0;
}


/**
 *   Set an error message on the client.
 *
 *     @param mysql     connection handle
 *       @param errcode   CR_* errcode, for client errors
 *         @param sqlstate  SQL standard sql state, unknown_sqlstate for the
 *                            majority of client errors.
 *                              @param format    error message template, in sprintf format
 *                                @param ...       variable number of arguments
 *                                */

inline void set_mysql_extended_error(MYSQL *mysql, int errcode,
                                     const char *sqlstate,
                                     const char *format, ...)
{
  NET *net;
  va_list args;
  DBUG_ENTER("set_mysql_extended_error");
  DBUG_PRINT("enter", ("error :%d '%s'", errcode, format));
  DBUG_ASSERT(mysql != 0);

  net= &mysql->net;
  net->last_errno= errcode;
  va_start(args, format);
  my_vsnprintf(net->last_error, sizeof(net->last_error)-1,
               format, args);
  va_end(args);
  strmov(net->sqlstate, sqlstate);

  DBUG_VOID_RETURN;
}


/**************************************************************************
  Get column lengths of the current row
  If one uses mysql_use_result, res->lengths contains the length information,
  else the lengths are calculated from the offset between pointers.
**************************************************************************/

static void ext_fetch_lengths(ulong *to, MYSQL_ROW column,
                  unsigned int field_count)
{ 
  MYSQL_ROW end;
  DBUG_ENTER("ext_fetch_lengths");
  
  DBUG_PRINT("info",("to= %p, column= %p, field_count= %u",
                       to, column, field_count));

  for (end=column + field_count; column != end ; column++,to++)
    *to= *column ? *(uint *)((*column) - sizeof(uint)) : 0;

  DBUG_VOID_RETURN;
}


static my_bool ext_read_query_result(MYSQL *mysql)
{
  THD *thd= (THD*) mysql->thd;
  sp_external_data *emb= thd->external_data;
  MYSQL_DATA *res= emb->first_data;

  DBUG_ASSERT(emb->mysql == mysql);
  DBUG_ASSERT(res && !emb->cur_data);
  if (res)
  {
    emb->first_data= res->embedded_info->next;
    if (res->embedded_info->last_errno &&
	!res->embedded_info->fields_list)
    {
      embedded_get_error(mysql, res);
      return 1;
    }

    mysql->warning_count= res->embedded_info->warning_count;
    mysql->server_status= res->embedded_info->server_status;
    mysql->field_count= res->fields;
    if (!(mysql->fields= res->embedded_info->fields_list))
    {
      mysql->affected_rows= res->embedded_info->affected_rows;
      mysql->insert_id= res->embedded_info->insert_id;
    }
  } else {
    set_mysql_extended_error(mysql, ER_UNKNOWN_COM_ERROR, "08S02",
    			     "unknown communication error: missing results");
    return 1;
  }
  net_clear_error(&mysql->net);
  mysql->info= 0;

  if (res && res->embedded_info->info[0])
  {
    strmake(mysql->info_buffer, res->embedded_info->info, MYSQL_ERRMSG_SIZE-1);
    mysql->info= mysql->info_buffer;
  }

  if (res && res->embedded_info->fields_list)
  {
    mysql->status=MYSQL_STATUS_GET_RESULT;
    emb->cur_data= res;
  }
  else
    my_free(res);

  return 0;
}


static int ext_stmt_execute(MYSQL_STMT *stmt)
{
  DBUG_ENTER("ext_stmt_execute");
  uchar header[5];
  THD *thd= (THD*)stmt->mysql->thd;
  sp_external_data *emb= thd->external_data;
  my_bool res;

  DBUG_ASSERT(emb->mysql == stmt->mysql);
  int4store(header, stmt->stmt_id);
  header[4]= stmt->flags;
  emb->client_param_count= stmt->param_count;
  emb->client_params= stmt->params;

  res= test(ext_advanced_command(stmt->mysql, COM_STMT_EXECUTE, 0, 0,
                                 header, sizeof(header), 1, stmt) ||
            ext_read_query_result(stmt->mysql));
  stmt->affected_rows= stmt->mysql->affected_rows;
  stmt->insert_id= stmt->mysql->insert_id;
  stmt->server_status= stmt->mysql->server_status;
  if (res)
  {
    NET *net= &stmt->mysql->net;
    ext_stmt_errmsg(stmt, net);
    DBUG_RETURN(1);
  }
  DBUG_RETURN(0);
}


int ext_read_binary_rows(MYSQL_STMT *stmt)
{
  MYSQL_DATA *data;
  if (!(data= ext_read_rows(stmt->mysql, 0, 0)))
  {
    ext_stmt_errmsg(stmt, &stmt->mysql->net);
    return 1;
  }
  stmt->result= *data;
  my_free((char *) data);
  ext_stmt_errmsg(stmt, &stmt->mysql->net);
  return 0;
}


int ext_read_rows_from_cursor(MYSQL_STMT *stmt)
{
  MYSQL *mysql= stmt->mysql;
  THD *thd= (THD*) mysql->thd;
  sp_external_data *emb= thd->external_data;
  MYSQL_DATA *res= emb->first_data;

  DBUG_ASSERT(emb->mysql == mysql);
  DBUG_ASSERT(!emb->first_data->embedded_info->next);
  emb->first_data= 0;
  if (res->embedded_info->last_errno)
  {
    embedded_get_error(mysql, res);
    ext_stmt_errmsg(stmt, &mysql->net);
    return 1;
  }

  emb->cur_data= res;
  mysql->warning_count= res->embedded_info->warning_count;
  mysql->server_status= res->embedded_info->server_status;
  net_clear_error(&mysql->net);

  return ext_read_binary_rows(stmt);
}


int ext_unbuffered_fetch(MYSQL *mysql, char **row)
{
  THD *thd= (THD*) mysql->thd;
  sp_external_data *emb= thd->external_data;
  MYSQL_DATA *data= emb->cur_data;

  DBUG_ASSERT(emb->mysql == mysql);
  if (data && data->embedded_info->last_errno)
  {
    embedded_get_error(mysql, data);
    emb->cur_data= 0;
    return 1;
  }
  if (!data || !data->data)
  {
    *row= NULL;
    if (data)
    {
      emb->cur_data= emb->first_data;
      emb->first_data= data->embedded_info->next;
      free_rows(data);
    }
  }
  else
  {
    *row= (char *)data->data->data;
    data->data= data->data->next;
  }
  return 0;
}


static const char * ext_read_statistics(MYSQL *mysql)
{
  THD *thd= (THD*)mysql->thd;
  DBUG_ASSERT(thd->external_data->mysql == mysql);
  return thd->is_error() ? thd->stmt_da->message() : "";
}


static MYSQL_RES * ext_store_result(MYSQL *mysql)
{
  THD * __attribute__((unused)) thd= (THD*)mysql->thd;
  DBUG_ASSERT(thd->external_data->mysql == mysql);
  return mysql_store_result(mysql);
}


int ext_read_change_user_result(MYSQL *mysql, 
                char *buff __attribute__((unused)),
                const char *passwd __attribute__((unused)))
{
  THD * __attribute__((unused)) thd= (THD*)mysql->thd;
  DBUG_ASSERT(thd->external_data->mysql == mysql);
  return mysql_errno(mysql);
}


void ext_release_connection(MYSQL *mysql)
{
  THD *thd= (THD*)mysql->thd;
  sp_external_data *emb= thd->external_data;
  DBUG_ASSERT(!emb || emb->mysql == mysql);
  if (emb && emb->mysql == mysql)
    emb->mysql= NULL;
}


static void *inline_methods[]=
{
  (void*) ext_read_query_result,
  (void*) ext_advanced_command,
  (void*) ext_read_rows,
  (void*) ext_store_result,
  (void*) ext_fetch_lengths, 
  (void*) ext_flush_use_result,
  (void*) ext_list_fields,
  (void*) ext_read_prepare_result,
  (void*) ext_stmt_execute,
  (void*) ext_read_binary_rows,
  (void*) ext_unbuffered_fetch,
  (void*) ext_release_connection,
  (void*) ext_read_statistics,
  (void*) ext_read_query_result,
  (void*) ext_read_change_user_result,
  (void*) ext_read_rows_from_cursor
};


static int check_spext_connection(MYSQL *mysql, const char *db)
{
  THD *thd= (THD*)mysql->thd;
  sp_external_data *emb= thd->external_data;

  if (db && db[0])
  {
    char saved_cur_db_name_buf[NAME_LEN+1];
    LEX_STRING saved_db_name= { saved_cur_db_name_buf, NAME_LEN };
    LEX_STRING db_str= { (char*) db, db ? strlen(db) : 0 };
    bool cur_db_changed;
    
    if (mysql_opt_change_db(thd, &db_str, &saved_db_name,
                            FALSE, &cur_db_changed))
    {
      sp_rcontext *const spcont= thd->spcont;
      thd->spcont= 0;
      thd->spcont= spcont;
      return -1;
    }

    if (cur_db_changed && !emb->cur_db_changed)
    {
      emb->cur_db_changed= TRUE;
      emb->saved_db_name.str= emb->saved_db_name_buf;
      emb->saved_db_name.length= saved_db_name.length;
      memcpy(emb->saved_db_name_buf, saved_db_name.str, saved_db_name.length+1);
    }
  }
  my_ok(thd);
  thd->protocol->end_statement();
  return ext_read_query_result(mysql);
}


static void init_spext_mysql(MYSQL *mysql, int client_flag)
{
  THD *thd = (THD *)mysql->thd;
  DBUG_ASSERT(!thd->external_data->mysql);
  thd->external_data->mysql= mysql;
  mysql->server_version= server_version;
  init_alloc_root(&mysql->field_alloc, 8192, 0);
  thd->client_capabilities= client_flag;
}


static int init_character_set(MYSQL *mysql)
{
  const char *default_collation_name;
  
  /* Set character set */
  if (!mysql->options.charset_name)
  {
    default_collation_name= MYSQL_DEFAULT_COLLATION_NAME;
    if (!(mysql->options.charset_name= 
       my_strdup(MYSQL_DEFAULT_CHARSET_NAME,MYF(MY_WME))))
    return 1;
  }
  else
    default_collation_name= NULL;
  
  {
    mysql->charset=get_charset_by_csname(mysql->options.charset_name,
                                         MY_CS_PRIMARY, MYF(MY_WME));
    if (mysql->charset && default_collation_name)
    {
      CHARSET_INFO *collation;
      if ((collation= 
           get_charset_by_name(default_collation_name, MYF(MY_WME))))
      {
        if (!my_charset_same(mysql->charset, collation))
        {
          my_printf_error(ER_UNKNOWN_ERROR, 
                         "COLLATION %s is not valid for CHARACTER SET %s",
                         MYF(0),
                         default_collation_name, mysql->options.charset_name);
          mysql->charset= NULL;
        }
        else
        {
          mysql->charset= collation;
        }
      }
      else
        mysql->charset= NULL;
    }
  }
  
  if (!mysql->charset)
  {
    char cs_dir_name[FN_REFLEN];
    get_charsets_dir(cs_dir_name);
    set_mysql_extended_error(mysql, CR_CANT_READ_CHARSET, unknown_sqlstate,
                             get_client_error(CR_CANT_READ_CHARSET),
                             mysql->options.charset_name,
                             cs_dir_name);
    return 1;
  }
  return 0;
}


MYSQL * STDCALL 
ext_mysql_real_connect(MYSQL *mysql,const char *host, const char *user,
                       const char *passwd, const char *db,
                       uint port, const char *unix_socket,ulong client_flag)
{
  THD *thd= current_thd;
  DBUG_ENTER("ext_mysql_real_connect");

  if (!thd || !thd->external_data ||
      thd->external_data->data_access == SP_NO_SQL ||
      thd->external_data->mysql)
  {
    set_mysql_error(mysql, CR_CONNECTION_ERROR, unknown_sqlstate);
    goto error;
  }

  mysql->thd= thd;
  mysql->methods= (MYSQL_METHODS*) inline_methods;
  mysql->user= my_strdup(thd->security_ctx->priv_user, MYF(0));

  port=0;
  unix_socket=0;

  /* Send client information for access check */
  client_flag|= CLIENT_LONG_FLAG | CLIENT_TRANSACTIONS |
                CLIENT_PROTOCOL_41 | CLIENT_SECURE_CONNECTION;
  if (client_flag & CLIENT_MULTI_STATEMENTS)
    client_flag|= CLIENT_MULTI_RESULTS;
  client_flag&= ~CLIENT_COMPRESS;
  if (db)
    client_flag|=CLIENT_CONNECT_WITH_DB;

  mysql->info_buffer= (char*) my_malloc(MYSQL_ERRMSG_SIZE, MYF(0));

  init_spext_mysql(mysql, client_flag);

  if (init_character_set(mysql))
    goto error;

  if (check_spext_connection(mysql, db))
    goto error;

  mysql->server_status= (thd->variables.option_bits & OPTION_NOT_AUTOCOMMIT ) ?
                        0 : SERVER_STATUS_AUTOCOMMIT;

#if 0
  if (mysql->options.init_commands)
  {
    DYNAMIC_ARRAY *init_commands= mysql->options.init_commands;
    char **ptr= (char**)init_commands->buffer;
    char **end= ptr + init_commands->elements;

    for (; ptr<end; ptr++)
    {
      MYSQL_RES *res;
      if (mysql_query(mysql,*ptr))
    goto error;
      if (mysql->fields)
      {
    if (!(res= (*mysql->methods->use_result)(mysql)))
      goto error;
    mysql_free_result(res);
      }
    }
  }
#endif

  DBUG_PRINT("exit",("Mysql handler: 0x%lx", (long) mysql));
  DBUG_RETURN(mysql);

error:
  DBUG_PRINT("error",("message: %u (%s)", mysql->net.last_errno,
              mysql->net.last_error));
  {
    /* Free alloced memory */
    my_bool free_me=mysql->free_me;
    free_old_query(mysql);
    mysql->free_me=0;
    mysql_close(mysql);
    mysql->free_me=free_me;
  }
  DBUG_RETURN(0);
}


void sp_external_data::clear_data_list()
{
  while (first_data)
  {
    MYSQL_DATA *data= first_data;
    first_data= data->embedded_info->next;
    free_rows(data);
  }
  data_tail= &first_data;
  free_rows(cur_data);
  cur_data= 0;
}

void sp_external_data::clear_error()
{
  net_clear_error(&thd->net);
}


static char *dup_str_aux(MEM_ROOT *root, const char *from, uint length,
             CHARSET_INFO *fromcs, CHARSET_INFO *tocs)
{
  uint32 dummy32;
  uint dummy_err;
  char *result;

  /* 'tocs' is set 0 when client issues SET character_set_results=NULL */
  if (tocs && String::needs_conversion(0, fromcs, tocs, &dummy32))
  {
    uint new_len= (tocs->mbmaxlen * length) / fromcs->mbminlen + 1;
    result= (char *)alloc_root(root, new_len);
    length= copy_and_convert(result, new_len,
                             tocs, from, length, fromcs, &dummy_err);
  }
  else
  {
    result= (char *)alloc_root(root, length + 1);
    memcpy(result, from, length);
  }

  result[length]= 0;
  return result;
}


/*
  creates new result and hooks it to the list

  SYNOPSIS
  alloc_new_dataset()

  NOTES
    allocs the MYSQL_DATA + embedded_query_result couple
    to store the next query result,
    links these two and attach it to the THD::data_tail

  RETURN
    pointer to the newly created query result
*/

MYSQL_DATA *sp_external_data::alloc_new_dataset()
{
  MYSQL_DATA *data;
  struct embedded_query_result *emb_data;
  if (!my_multi_malloc(MYF(MY_WME | MY_ZEROFILL),
                       &data, sizeof(*data),
                       &emb_data, sizeof(*emb_data),
                       NULL))
    return NULL;

  emb_data->prev_ptr= &data->data;
  cur_data= data;
  *data_tail= data;
  data_tail= &emb_data->next;
  data->embedded_info= emb_data;
  return data;
}


/*
  stores server_status and warning_count in the current
  query result structures

  SYNOPSIS
  write_eof_packet()
  thd        current thread

  NOTES
    should be called to after we get the recordset-result

*/

bool Transport_sp_external::write_eof_packet(THD *thd, uint server_status, uint total_warn_count)
{
  sp_external_data *emb= thd->external_data;
  if (!emb->mysql)            // bootstrap file handling
    return 0;
  /*
    The following test should never be true, but it's better to do it
    because if 'is_fatal_error' is set the server is not going to execute
    other queries (see the if test in dispatch_command / COM_QUERY)
  */
  if (thd->is_fatal_error)
    thd->server_status&= ~SERVER_MORE_RESULTS_EXISTS;
  emb->cur_data->embedded_info->server_status= server_status;
  /*
    Don't send warn count during SP execution, as the warn_list
    is cleared between substatements, and mysqltest gets confused
  */
  emb->cur_data->embedded_info->warning_count= 
    (emb->spcont ? 0 : min(total_warn_count, 65535));
  return 0;
}


/*
  allocs new query result and initialises Protocol::alloc

  SYNOPSIS
  Protocol_embedded::begin_dataset()

  RETURN
    0 if success
    1 if memory allocation failed
*/

int Transport_sp_external::begin_dataset(THD *thd)
{
  sp_external_data *emb= thd->external_data;
  MYSQL_DATA *data= emb->alloc_new_dataset();
  if (!data)
    return 1;
  alloc= &data->alloc;
  init_alloc_root(alloc,8192,0);    /* Assume rowlength < 8192 */
  alloc->min_malloc=sizeof(MYSQL_ROWS);
  return 0;
}


/*
  remove last row of current recordset

  SYNOPSIS
  Protocol_emb_text::remove_last_row()

  NOTES
    does the loop from the beginning of the current recordset to
    the last record and cuts it off.
    Not supposed to be frequently called.
*/

void Protocol_ext_text::remove_last_row()
{
  sp_external_data *emb= thd->external_data;
  MYSQL_DATA *data= emb->cur_data;
  MYSQL_ROWS **last_row_hook= &data->data;
  uint count= data->rows;
  DBUG_ENTER("Protocol_ext_text::remove_last_row");
  while (--count)
    last_row_hook= &(*last_row_hook)->next;

  *last_row_hook= 0;
  data->embedded_info->prev_ptr= last_row_hook;
  data->rows--;

  DBUG_VOID_RETURN;
}


bool Transport_sp_external::send_result_set_metadata(THD *thd, List<Item> *list, uint flags)
{
  List_iterator_fast<Item> it(*list);
  Item                     *item;
  MYSQL_FIELD              *client_field;
  MEM_ROOT                 *field_alloc;
  CHARSET_INFO             *thd_cs= thd->variables.character_set_results;
  CHARSET_INFO             *cs= system_charset_info;
  MYSQL_DATA               *data;
  sp_external_data         *emb= thd->external_data;
  DBUG_ENTER("Transport_sp_external::send_result_set_metadata");

  if (!emb->mysql)            // bootstrap file handling
    DBUG_RETURN(0);

  if (begin_dataset(thd))
    goto err;

  data= emb->cur_data;
  data->fields= protocol->field_count= list->elements;
  field_alloc= &data->alloc;

  if (!(client_field= data->embedded_info->fields_list= 
    (MYSQL_FIELD*)alloc_root(field_alloc, 
                             sizeof(MYSQL_FIELD)*protocol->field_count)))
    goto err;

  while ((item= it++))
  {
    Send_field server_field;
    item->make_field(&server_field);

    /* Keep things compatible for old clients */
    if (server_field.type == MYSQL_TYPE_VARCHAR)
      server_field.type= MYSQL_TYPE_VAR_STRING;

    client_field->db= dup_str_aux(field_alloc, server_field.db_name,
                                  strlen(server_field.db_name), cs, thd_cs);
    client_field->table= dup_str_aux(field_alloc, server_field.table_name,
                                     strlen(server_field.table_name), cs, thd_cs);
    client_field->name= dup_str_aux(field_alloc, server_field.col_name,
                                    strlen(server_field.col_name), cs, thd_cs);
    client_field->org_table= dup_str_aux(field_alloc, server_field.org_table_name,
                                         strlen(server_field.org_table_name), cs, thd_cs);
    client_field->org_name= dup_str_aux(field_alloc, server_field.org_col_name,
                                        strlen(server_field.org_col_name), cs, thd_cs);
    if (item->collation.collation == &my_charset_bin || thd_cs == NULL)
    {
      /* No conversion */
      client_field->charsetnr= server_field.charsetnr;
      client_field->length= server_field.length;
    }
    else
    {
      uint max_char_len;
      /* With conversion */
      client_field->charsetnr= thd_cs->number;
      max_char_len= (server_field.type >= (int) MYSQL_TYPE_TINY_BLOB &&
                     server_field.type <= (int) MYSQL_TYPE_BLOB) ?
                     server_field.length / item->collation.collation->mbminlen :
                     server_field.length / item->collation.collation->mbmaxlen;
      client_field->length= max_char_len * thd_cs->mbmaxlen;
    }
    client_field->type=   server_field.type;
    client_field->flags= server_field.flags;
    client_field->decimals= server_field.decimals;
    client_field->db_length=        strlen(client_field->db);
    client_field->table_length=        strlen(client_field->table);
    client_field->name_length=        strlen(client_field->name);
    client_field->org_name_length=    strlen(client_field->org_name);
    client_field->org_table_length=    strlen(client_field->org_table);

    client_field->catalog= dup_str_aux(field_alloc, "def", 3, cs, thd_cs);
    client_field->catalog_length= 3;

    if (IS_NUM(client_field->type))
      client_field->flags|= NUM_FLAG;

    if (flags & (int) Protocol::SEND_DEFAULTS)
    {
      char buff[80];
      String tmp(buff, sizeof(buff), default_charset_info), *res;

      if (!(res=item->val_str(&tmp)))
      {
    client_field->def_length= 0;
    client_field->def= strmake_root(field_alloc, "",0);
      }
      else
      {
    client_field->def_length= res->length();
    client_field->def= strmake_root(field_alloc, res->ptr(),
                    client_field->def_length);
      }
    }
    else
      client_field->def=0;
    client_field->max_length= 0;
    ++client_field;
  }

  if (flags & Protocol::SEND_EOF)
    write_eof_packet(thd, thd->server_status, thd->stmt_da->statement_warn_count());

  DBUG_RETURN(protocol->prepare_for_send(list));
 err:
  my_error(ER_OUT_OF_RESOURCES, MYF(0));
  DBUG_RETURN(1);
}


bool Transport_sp_external::write(THD *thd)
{
  sp_external_data *emb= thd->external_data;
  if (!emb->mysql)            // bootstrap file handling
    return false;

  *next_field= 0;
  return false;
}


bool Transport_spext_binary::write(THD *thd)
{
  String *const packet= protocol->packet;
  MYSQL_ROWS *cur;
  sp_external_data *emb= thd->external_data;
  MYSQL_DATA *data= emb->cur_data;

  data->rows++;
  if (!(cur= (MYSQL_ROWS *)alloc_root(alloc,
                                      sizeof(MYSQL_ROWS)+packet->length())))
  {
    my_error(ER_OUT_OF_RESOURCES,MYF(0));
    return true;
  }
  cur->data= (MYSQL_ROW)(((char *)cur) + sizeof(MYSQL_ROWS));
  memcpy(cur->data, packet->ptr()+1, packet->length()-1);
  cur->length= packet->length();       /* To allow us to do sanity checks */

  *data->embedded_info->prev_ptr= cur;
  data->embedded_info->prev_ptr= &cur->next;
  cur->next= 0;
  
  return false;
}


bool
Transport_sp_external::send_ok(THD *thd,
                               uint server_status, uint total_warn_count,
                               ha_rows affected_rows,ulonglong id,
                               const char *message)
{
  MYSQL_DATA *data;
  bool error= FALSE;
  sp_external_data *emb= thd->external_data;
  MYSQL *mysql= emb->mysql;
  DBUG_ENTER("Transport_sp_external::send_ok");
  
  if (!mysql)            // bootstrap file handling
    DBUG_RETURN(FALSE);
  if (!(data= emb->alloc_new_dataset()))
    DBUG_RETURN(TRUE);
  data->embedded_info->affected_rows= affected_rows;
  data->embedded_info->insert_id= id;
  if (message)
    strmake(data->embedded_info->info, message,
            sizeof(data->embedded_info->info)-1);

  error= write_eof_packet(thd, server_status, total_warn_count);
  emb->cur_data= 0;
  DBUG_RETURN(error);
}


bool
Transport_sp_external::send_eof(THD *thd, uint server_status, uint total_warn_count)
{
  sp_external_data *emb= thd->external_data;
  bool error = write_eof_packet(thd, server_status, total_warn_count);
  emb->cur_data= 0;
  return error;
}


bool Transport_sp_external::send_error_packet(THD *thd, uint sql_errno, const char *err, const char* sqlstate)
{
  sp_external_data *emb= thd->external_data;
  MYSQL_DATA *data= emb->cur_data ? emb->cur_data : emb->alloc_new_dataset();
  struct embedded_query_result *ei= data->embedded_info;

  ei->last_errno= sql_errno;
  strmake(ei->info, err, sizeof(ei->info)-1);
  if (sqlstate)
    strmov(ei->sqlstate, sqlstate);
  if (!sql_errno)
    strmov(ei->sqlstate, not_error_sqlstate);
  else
    strmov(ei->sqlstate, unknown_sqlstate);
  emb->cur_data= 0;
  return false;
}


void Protocol_ext_text::prepare_for_resend()
{
  MYSQL_ROWS *cur;
  sp_external_data *emb= thd->external_data;
  MYSQL_DATA *data= emb->cur_data;
  Transport_sp_external *const trans= (Transport_sp_external *) transport;
  DBUG_ENTER("Protocol_emb_text::send_data");

  if (!emb->mysql)            // bootstrap file handling
    DBUG_VOID_RETURN;

  packet->length(0);
#ifndef DBUG_OFF
  field_pos= 0;
#endif

  data->rows++;
  if (!(cur= (MYSQL_ROWS *)alloc_root(trans->alloc, 
             sizeof(MYSQL_ROWS)+(field_count + 1) * sizeof(char *))))
  {
    my_error(ER_OUT_OF_RESOURCES,MYF(0));
    DBUG_VOID_RETURN;
  }
  cur->data= (MYSQL_ROW)(((char *)cur) + sizeof(MYSQL_ROWS));

  *data->embedded_info->prev_ptr= cur;
  data->embedded_info->prev_ptr= &cur->next;
  trans->next_field=cur->data;
  trans->next_mysql_field= data->embedded_info->fields_list;

  DBUG_VOID_RETURN;
}


bool Protocol_ext_text::store_null()
{
  Transport_sp_external *trans= (Transport_sp_external *) transport;
  *(trans->next_field++)= NULL;
  ++trans->next_mysql_field;
#ifndef DBUG_OFF
  field_pos++;
#endif
  return false;
}

bool Transport_sp_external::store_data(THD *thd, const uchar *from, size_t length)
{
  char *field_buf;
  sp_external_data *emb= thd->external_data;
  if (!emb->mysql)            // bootstrap file handling
    return FALSE;

  if (!(field_buf= (char*) alloc_root(alloc, length + sizeof(uint) + 1)))
    return TRUE;
  *(uint *)field_buf= length;
  *next_field= field_buf + sizeof(uint);
  memcpy((uchar*) *next_field, from, length);
  (*next_field)[length]= 0;
  if (next_mysql_field->max_length < length)
    next_mysql_field->max_length=length;
  ++next_field;
  ++next_mysql_field;
  return FALSE;
}


bool Transport_sp_external::store_data(THD *thd, const uchar *from, size_t length,
                                    CHARSET_INFO *from_cs, CHARSET_INFO *to_cs)
{
  uint conv_length= to_cs->mbmaxlen * length / from_cs->mbminlen;
  uint dummy_error;
  char *field_buf;
  sp_external_data *emb= thd->external_data;
  if (!emb->mysql)            // bootstrap file handling
    return false;

  if (!(field_buf= (char*) alloc_root(alloc, conv_length + sizeof(uint) + 1)))
    return true;
  *next_field= field_buf + sizeof(uint);
  length= copy_and_convert(*next_field, conv_length, to_cs,
                           (const char*) from, length, from_cs, &dummy_error);
  *(uint *) field_buf= length;
  (*next_field)[length]= 0;
  if (next_mysql_field->max_length < length)
    next_mysql_field->max_length= length;
  ++next_field;
  ++next_mysql_field;
  return false;
}


RestoreProtocol::RestoreProtocol(sp_external_data *context_arg)
  : context(context_arg), saved_context(context_arg->thd->external_data),
    saved_protocol(context_arg->thd->protocol),
    saved_protocol_text(context_arg->thd->protocol_text),
    saved_protocol_binary(context_arg->thd->protocol_binary),
    saved_client_capabilities(context_arg->thd->client_capabilities),
    net(context_arg->thd->net)
{
  context->thd->external_data= context->saved_context;
  context->thd->protocol= context->saved_protocol;
  context->thd->protocol_text= context->saved_protocol_text;
  context->thd->protocol_binary= context->saved_protocol_binary;
  context->thd->client_capabilities= context->save_client_capabilities;

  context->thd->net= context->save_net;
  context->save_packet.swap(context->thd->packet);
}


RestoreProtocol::~RestoreProtocol()
{
  context->thd->protocol= saved_protocol;
  context->thd->external_data= saved_context;
  context->thd->protocol_text= saved_protocol_text;
  context->thd->protocol_binary= saved_protocol_binary;
  context->thd->client_capabilities= saved_client_capabilities;
  
  context->save_net= context->thd->net;
  context->thd->net= net;
  context->save_packet.swap(context->thd->packet);
}

#endif /* PSM_INLINE_SQL */
