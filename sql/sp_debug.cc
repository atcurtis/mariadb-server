/* Copyright (c) 2026 Antony T Curtis

   This program is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation; version 2 of the License.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with this program; if not, write to the Free Software
   Foundation, Inc., 31 Milk Street, # 960789, Boston, MA 02196 USA */

#include "sql_plugin.h"                         // SHOW_SYS
#include "sql_priv.h"
#include "sql_class.h"
#include "sql_audit.h"
#include "sql_parse.h"
#include "sql_acl.h"
#include "sql_show.h"
#include "sql_select.h"
#include "sp_head.h"
#include "sp_instr.h"
#include "sp_rcontext.h"
#include "sp_pcontext.h"
#include "sql_type_composite.h"
#include "field_composite.h"
#include "sys_vars_shared.h"
#include "sp_debug.h"

/*
  All the sessions which wait share one condition: they are few, and one which
  is woken for nothing looks at its plugin's state again.
*/
static mysql_mutex_t LOCK_audit_debug;
static mysql_cond_t COND_audit_debug;

#ifdef HAVE_PSI_INTERFACE
static PSI_mutex_key key_LOCK_audit_debug;
static PSI_cond_key key_COND_audit_debug;

static PSI_mutex_info debug_mutexes[]=
{
  { &key_LOCK_audit_debug, "LOCK_audit_debug", PSI_FLAG_GLOBAL}
};

static PSI_cond_info debug_conds[]=
{
  { &key_COND_audit_debug, "COND_audit_debug", PSI_FLAG_GLOBAL}
};
#endif


void sp_debug_initialize()
{
#ifdef HAVE_PSI_INTERFACE
  if (PSI_server)
  {
    mysql_mutex_register("sql", debug_mutexes, array_elements(debug_mutexes));
    mysql_cond_register("sql", debug_conds, array_elements(debug_conds));
  }
#endif
  mysql_mutex_init(key_LOCK_audit_debug, &LOCK_audit_debug,
                   MY_MUTEX_INIT_FAST);
  mysql_cond_init(key_COND_audit_debug, &COND_audit_debug, NULL);
}


void sp_debug_finalize()
{
  mysql_cond_destroy(&COND_audit_debug);
  mysql_mutex_destroy(&LOCK_audit_debug);
}


static Sp_debug_frame *find_frame(THD *thd, uint number)
{
  Sp_debug_frame *frame= thd->debug_frame;
  while (frame && number--)
    frame= frame->caller;
  return frame;
}


/**
  May the user of the session see the source of a routine, and so what its
  variables have?

  That is as for SHOW CREATE. A block without a name has no privileges to ask
  for: it is the user's own unless a routine of someone else executes it.
*/

static bool check_source_visible(THD *thd, const Sp_debug_frame *frame)
{
#ifndef NO_EMBEDDED_ACCESS_CHECKS
  sp_head *sp= frame->sp;
  if (!sp->m_name.length)
    return frame->own_rights;

  bool visible;
  Security_context *save_ctx= thd->security_ctx;
  Security_context *user_ctx= &thd->main_security_ctx;
  /*
    It has the privileges on the session's database, and the checks take them
    for those on the current one, which is the routine's.
  */
  const privilege_t save_db_access= user_ctx->db_access;
  if (thd->db.str)
    user_ctx->db_access= acl_get_all3(user_ctx, thd->db.str, FALSE);
  thd->security_ctx= user_ctx;
  if (sp->m_handler->type() == SP_TYPE_TRIGGER)
  {
    TABLE_LIST table;
    table.init_one_table(&sp->m_db, sp->m_trigger_table, NULL, TL_IGNORE);
    visible= sp->m_trigger_table &&
             !check_table_access(thd, TRIGGER_ACL, &table, FALSE, 1, TRUE);
  }
  else
  {
    /* The routines of a package are part of its source */
    if (sp->m_parent)
      sp= sp->m_parent;
    if (check_show_routine_access(thd, sp, &visible))
      visible= false;
  }
  thd->security_ctx= save_ctx;
  user_ctx->db_access= save_db_access;
  return visible;
#else
  return true;
#endif
}


/** The same, asked for once in each execution of the routine */

bool sp_debug_source_visible(THD *thd, Sp_debug_frame *frame)
{
  if (frame->source_visible < 0)
    frame->source_visible= check_source_visible(thd, frame);
  return frame->source_visible;
}


/**
  The variables which a routine sees where it is, those of the innermost block
  first, and then those of its package
*/

class Debug_variables
{
  const sp_pcontext *m_pctx;
  sp_rcontext *m_rctx;
  const sp_pcontext *m_package_pctx;
  sp_rcontext *m_package_rctx;

  static uint count(const sp_pcontext *ctx)
  {
    uint res= 0;
    for (; ctx; ctx= ctx->parent_context())
      res+= ctx->context_var_count();
    return res;
  }
  static const sp_variable *find(const sp_pcontext *ctx, uint *number)
  {
    for (; ctx; ctx= ctx->parent_context())
    {
      if (*number < ctx->context_var_count())
        return ctx->get_context_variable(*number);
      *number-= ctx->context_var_count();
    }
    return NULL;
  }
  static bool is_in(const sp_pcontext *ctx, const sp_pcontext *root)
  {
    while (ctx && ctx != root)
      ctx= ctx->parent_context();
    return ctx != NULL;
  }
  /* m_rctx only has the variables of the routine's own contexts */
  static const sp_pcontext *block(const Sp_debug_frame *frame)
  {
    const sp_pcontext *root= frame->sp->get_parse_context();
    if (!frame->instr)
      return root;
    if (is_in(frame->instr->m_ctx, root))
      return frame->instr->m_ctx;
    return is_in(frame->instr->m_block, root) ? frame->instr->m_block : root;
  }
public:
  Debug_variables(const Sp_debug_frame *frame)
   :m_pctx(block(frame)),
    m_rctx(frame->ctx), m_package_pctx(NULL), m_package_rctx(NULL)
  {
    if (sp_package *package= frame->sp->m_parent)
    {
      if ((m_package_rctx= package->m_rcontext))
        m_package_pctx= package->get_parse_context()->child_context(0);
    }
  }
  uint count() const { return count(m_pctx) + count(m_package_pctx); }
  Item_field *find(uint number, LEX_CSTRING *name) const
  {
    sp_rcontext *rctx= m_rctx;
    const sp_variable *var= find(m_pctx, &number);
    if (!var)
    {
      rctx= m_package_rctx;
      if (!(var= find(m_package_pctx, &number)))
        return NULL;
    }
    *name= var->name;
    return rctx->get_variable(var->offset);
  }
};


/** A variable, or a field or an element in one */

struct Debug_value
{
  LEX_CSTRING name;
  String key;                           ///< has the name of an element
  Field *field;
  /* If it is an array, or in one: the type of that, which its field lacks */
  const Type_handler_composite *array;
  /* The element it is, or is in, which has to be put back when changed */
  Item_field *element;

  static Field_composite *to_array(Field *field)
  {
    return dynamic_cast<Field_composite *>(field);
  }
  static bool is_scalar(Field *field)
  {
    return !to_array(field) && field->type_handler()->is_scalar_type();
  }
  static uint children(Field *field)
  {
    if (Field_composite *arr= to_array(field))
      return arr->rows();
    Virtual_tmp_table *row= field->virtual_tmp_table();
    return row ? row->s->fields : 0;
  }
  bool find(THD *thd, const Sp_debug_frame *frame, const uint *path,
            uint path_length);
};


bool Debug_value::find(THD *thd, const Sp_debug_frame *frame,
                       const uint *path, uint path_length)
{
  array= NULL;
  element= NULL;
  if (!path_length)
    return true;
  Item_field *item= Debug_variables(frame).find(path[0], &name);
  if (!item)
    return true;
  field= item->field;
  if (to_array(field))
    array= item->type_handler()->to_composite();

  for (uint i= 1; i < path_length; i++)
  {
    if (path[i] >= children(field))
      return true;
    Field_composite *arr= to_array(field);
    if (!arr)
    {
      field= field->virtual_tmp_table()->field[path[i]];
      name= field->field_name;
      continue;
    }
    /* One in another has a copy of its own, which nothing would put back */
    if (element || arr->get_key(&key, true))
      return true;
    for (uint n= path[i]; n; n--)
    {
      String next;
      if (arr->get_next_key(&key, &next))
        return true;
      if (key.copy(next))
        return true;
    }
    Item_field *elem= arr->element_by_key(thd, &key);
    if (!elem)
      return true;
    element= elem;
    field= elem->field;
    name= key.to_lex_cstring();
  }
  return false;
}


/** Copy a text for the plugin, as utf8mb4 */

static bool copy_text(THD *thd, MYSQL_CONST_LEX_STRING *to,
                      const char *str, size_t length, CHARSET_INFO *cs)
{
  uint errors;
  size_t size= length * my_charset_utf8mb4_bin.mbmaxlen + 1;
  char *buf= (char *) alloc_root(&thd->debug_event_root, size);
  if (!buf)
    return true;
  if (cs == &my_charset_bin)
    cs= &my_charset_utf8mb4_bin;
  to->length= my_convert(buf, (uint32) size - 1, &my_charset_utf8mb4_bin,
                         str, (uint32) length, cs, &errors);
  buf[to->length]= 0;
  to->str= buf;
  return false;
}


/** What goes wrong is told to the plugin and not to the routine */

class Debug_error_handler: public Internal_error_handler
{
public:
  bool failed= false;
  bool handle_condition(THD *, uint, const char *,
                        Sql_condition::enum_warning_level *level,
                        const char *, Sql_condition **) override
  {
    if (*level != Sql_condition::WARN_LEVEL_NOTE)
      failed= true;
    return true;
  }
};


static int debug_frame(MYSQL_THD thd, unsigned int number,
                       struct mariadb_audit_debug_frame *to)
{
  Sp_debug_frame *frame= find_frame(thd, number);
  if (!frame)
    return 1;
  const sp_head *sp= frame->sp;
  to->routine_type= sp->m_handler->type_str();
  to->database= sp->m_db;
  to->routine= sp->m_name;
  to->package= sp->m_parent ? sp->m_parent->m_name : null_clex_str;
  to->language= sp->chistics().is_external() ? sp->chistics().language :
                                               "SQL"_LEX_CSTRING;
  to->line= frame->line;
  to->own_rights= frame->own_rights;
  to->source_visible= sp_debug_source_visible(thd, frame);
  to->variables= to->source_visible ? Debug_variables(frame).count() : 0;
  return 0;
}


/**
  Describe a value for the plugin

  @param array  The type, if it is an array
*/

static bool describe(THD *thd, Field *field,
                     const Type_handler_composite *array,
                     struct mariadb_audit_debug_value *to)
{
  StringBuffer<MAX_FIELD_WIDTH> type(system_charset_info), buf;
  if (Debug_value::to_array(field) && array)
    type.copy(array->name().ptr(), array->name().length(),
              system_charset_info);
  else
    field->sql_type(type);
  to->children= Debug_value::children(field);
  to->is_null= field->is_null();
  /* FETCH fills the fields of a row, but leaves the row NULL */
  if (Virtual_tmp_table *row= field->virtual_tmp_table())
    for (uint i= 0; to->is_null && i < row->s->fields; i++)
      to->is_null= row->field[i]->is_null();
  to->value.str= NULL;
  to->value.length= 0;
  if (copy_text(thd, &to->type, type.ptr(), type.length(), type.charset()))
    return true;
  if (to->is_null || !Debug_value::is_scalar(field))
    return false;
  String *str= field->val_str(&buf);
  return !str || copy_text(thd, &to->value, str->ptr(), str->length(),
                           str->charset());
}


static int debug_variable(MYSQL_THD thd, unsigned int number,
                          const unsigned int *path, unsigned int path_length,
                          struct mariadb_audit_debug_value *to)
{
  Debug_value value;
  Debug_error_handler errors;
  Sp_debug_frame *frame= find_frame(thd, number);

  free_root(&thd->debug_event_root, MYF(0));
  if (!frame || !sp_debug_source_visible(thd, frame))
    return 1;

  thd->push_internal_handler(&errors);
  bool res= value.find(thd, frame, path, path_length) ||
            copy_text(thd, &to->name, value.name.str, value.name.length,
                      value.element && value.name.str == value.key.ptr() ?
                      value.key.charset() : system_charset_info) ||
            describe(thd, value.field, value.array, to);
  thd->pop_internal_handler();
  return res;
}


static int debug_return_value(MYSQL_THD thd,
                              struct mariadb_audit_debug_value *to)
{
  Debug_error_handler errors;
  Sp_debug_frame *frame= thd->debug_frame;

  free_root(&thd->debug_event_root, MYF(0));
  /* A RETURN which failed has set something, but that is not returned */
  if (!frame || !frame->ctx->return_value() || thd->is_error() ||
      !sp_debug_source_visible(thd, frame))
    return 1;

  to->name.str= NULL;
  to->name.length= 0;
  thd->push_internal_handler(&errors);
  bool res= describe(thd, frame->ctx->return_value(), NULL, to);
  thd->pop_internal_handler();
  return res;
}


/** Store a text in a field, which keeps what it has if that fails */

static bool store_text(THD *thd, Field *field, const char *str, size_t length,
                       bool is_null)
{
  if (is_null)
  {
    if (!field->real_maybe_null())
      return true;
    field->set_null();
    return false;
  }

  Debug_error_handler errors;
  const bool old_null= field->is_null();
  StringBuffer<MAX_FIELD_WIDTH> old_text;
  uchar *old_bytes= NULL;
  const bool is_blob= field->flags & BLOB_FLAG;
  if (is_blob)
  {
    if (!old_null)
    {
      String tmp, *res= field->val_str(&tmp);
      if (!res || old_text.copy(*res))
        return true;
    }
  }
  else if (!(old_bytes= (uchar *) my_malloc(PSI_NOT_INSTRUMENTED,
                                            field->pack_length(), MYF(0))))
    return true;
  else
    memcpy(old_bytes, field->ptr, field->pack_length());

  const enum_check_fields old_count= thd->count_cuted_fields;
  const ha_rows old_cuted= thd->cuted_fields;
  const bool old_abort= thd->abort_on_warning;
  thd->count_cuted_fields= CHECK_FIELD_WARN;
  thd->abort_on_warning= false;
  thd->push_internal_handler(&errors);
  field->set_notnull();
  bool failed= field->store(str, length, &my_charset_utf8mb4_bin) != 0 ||
               errors.failed;
  if (failed)
  {
    if (!is_blob)
      memcpy(field->ptr, old_bytes, field->pack_length());
    else if (!old_null)
      field->store(old_text.ptr(), old_text.length(), old_text.charset());
    if (old_null)
      field->set_null();
  }
  thd->pop_internal_handler();
  thd->abort_on_warning= old_abort;
  thd->cuted_fields= old_cuted;
  thd->count_cuted_fields= old_count;
  my_free(old_bytes);
  return failed;
}


static int debug_set_variable(MYSQL_THD thd, unsigned int number,
                              const unsigned int *path,
                              unsigned int path_length,
                              const char *str, size_t length, int is_null)
{
  Debug_value value;
  Debug_error_handler errors;
  Sp_debug_frame *frame= find_frame(thd, number);

  if (!frame || !frame->own_rights || !sp_debug_source_visible(thd, frame))
    return 1;

  thd->push_internal_handler(&errors);
  bool res= value.find(thd, frame, path, path_length) ||
            !Debug_value::is_scalar(value.field) ||
            /* Such as a cursor reference: its value is not all there is */
            value.field->type_handler()->is_complex() ||
            store_text(thd, value.field, str, length, is_null) ||
            (value.element && value.array->finalize_for_set(value.element));
  thd->pop_internal_handler();
  return res;
}


static int cmp_line(const void *a, const void *b)
{
  uint x= *static_cast<const uint *>(a), y= *static_cast<const uint *>(b);
  return x < y ? -1 : x > y;
}


static unsigned int debug_lines(MYSQL_THD thd, unsigned int number,
                                unsigned int *to, unsigned int size)
{
  Sp_debug_frame *frame= find_frame(thd, number);
  if (!frame || !sp_debug_source_visible(thd, frame))
    return 0;

  const uint instructions= frame->sp->instructions();
  uint *lines= (uint *) my_malloc(PSI_NOT_INSTRUMENTED,
                                  (instructions + 1) * sizeof(uint), MYF(0));
  if (!lines)
    return 0;
  uint n= 0, res= 0;
  for (uint i= 0; i < instructions; i++)
  {
    if (uint line= frame->sp->get_instr(i)->m_stmt_lineno)
      lines[n++]= line;
  }
  qsort(lines, n, sizeof(uint), cmp_line);
  for (uint i= 0; i < n; i++)
  {
    if (i && lines[i] == lines[i - 1])
      continue;
    if (res < size)
      to[res]= lines[i];
    res++;
  }
  my_free(lines);
  return res;
}


static int debug_source(MYSQL_THD thd, unsigned int number,
                        MYSQL_CONST_LEX_STRING *to)
{
  Sp_debug_frame *frame= find_frame(thd, number);

  free_root(&thd->debug_event_root, MYF(0));
  if (!frame || !sp_debug_source_visible(thd, frame))
    return 1;
  /* The lines of a routine of a package are those of the package body */
  sp_head *sp= frame->sp->m_parent ? frame->sp->m_parent : frame->sp;
  if (!sp->m_defstr.length)
    return 1;
  /* A block without a name was not loaded, and has no creation context */
  CHARSET_INFO *cs= sp->get_creation_ctx() ?
                    sp->get_creation_ctx()->get_client_cs() :
                    thd->variables.character_set_client;
  return copy_text(thd, to, sp->m_defstr.str, sp->m_defstr.length, cs);
}


static int debug_wait(MYSQL_THD thd, unsigned int milliseconds)
{
  PSI_stage_info old_stage;
  struct timespec until;
  int res;

  set_timespec_nsec(until, milliseconds * 1000000ULL);
  thd_wait_begin(thd, THD_WAIT_USER_LOCK);
  mysql_mutex_lock(&LOCK_audit_debug);
  THD_ENTER_COND(thd, &COND_audit_debug, &LOCK_audit_debug,
                 &stage_paused_by_audit_plugin, &old_stage);
  int error= 0;
  while (!thd->killed && !thd->debug_woken && !error)
    error= mysql_cond_timedwait(&COND_audit_debug, &LOCK_audit_debug, &until);
  res= thd->killed ? MARIADB_AUDIT_DEBUG_KILLED :
       thd->debug_woken ? MARIADB_AUDIT_DEBUG_WOKEN :
                          MARIADB_AUDIT_DEBUG_TIMEOUT;
  thd->debug_woken= false;
  THD_EXIT_COND(thd, &old_stage);
  thd_wait_end(thd);
  return res;
}


static int debug_wake(unsigned long long thread_id)
{
  THD *thd= find_thread_by_id(thread_id);
  if (!thd)
    return 1;
  mysql_mutex_lock(&LOCK_audit_debug);
  thd->debug_woken= true;
  mysql_cond_broadcast(&COND_audit_debug);
  mysql_mutex_unlock(&LOCK_audit_debug);
  mysql_mutex_unlock(&thd->LOCK_thd_kill);
  return 0;
}


static int debug_check_cookie(unsigned long long thread_id,
                              const char *cookie, size_t length)
{
  THD *thd= find_thread_by_id(thread_id);
  if (!thd)
    return 1;
  bool differs= !length || thd->debug_dap_cookie.length != length;
  if (!differs)
  {
    /* It takes as long wherever the first difference is */
    volatile uchar diff= 0;
    for (size_t i= 0; i < length; i++)
      diff= diff | (uchar) (cookie[i] ^ thd->debug_dap_cookie.str[i]);
    differs= diff != 0;
  }
  mysql_mutex_unlock(&thd->LOCK_thd_kill);
  return differs;
}


/** The cookie is not told: who asks may not be who the user gave it to */

static bool is_cookie(const LEX_CSTRING &name)
{
  return !strcmp(name.str, "debug_dap_cookie");
}


static int debug_other_variable(MYSQL_THD thd, int kind, const char *name,
                                size_t length,
                                struct mariadb_audit_debug_value *to)
{
  Debug_error_handler errors;
  bool res= true;

  free_root(&thd->debug_event_root, MYF(0));
  if (!length || length > NAME_LEN)
    return 1;
  to->children= 0;
  to->is_null= 0;
  to->type= to->value= empty_clex_str;

  thd->push_internal_handler(&errors);
  if (kind == MARIADB_AUDIT_DEBUG_USER)
  {
    LEX_CSTRING key= { name, length };
    if (user_var_entry *entry= get_variable(&thd->user_vars, &key, false))
    {
      StringBuffer<MAX_FIELD_WIDTH> buf;
      /* A text is a blob with a character set there */
      const Type_handler *handler= entry->type_handler();
      const Name type= handler == &type_handler_long_blob &&
                       entry->charset() && entry->charset() != &my_charset_bin ?
                       Name(STRING_WITH_LEN("longtext")) : handler->name();
      bool is_null;
      String *str= entry->val_str(&is_null, &buf, NOT_FIXED_DEC);
      to->is_null= is_null;
      res= (!is_null && !str) ||
           copy_text(thd, &to->name, entry->name.str, entry->name.length,
                     system_charset_info) ||
           copy_text(thd, &to->type, type.ptr(), type.length(),
                     system_charset_info) ||
           (!is_null && copy_text(thd, &to->value, str->ptr(), str->length(),
                                  str->charset()));
    }
  }
  else if (kind == MARIADB_AUDIT_DEBUG_SESSION ||
           kind == MARIADB_AUDIT_DEBUG_GLOBAL)
  {
    const enum_var_type scope= kind == MARIADB_AUDIT_DEBUG_GLOBAL ?
                               OPT_GLOBAL : OPT_SESSION;
    /* Some variables make their text there, once for each time */
    MEM_ROOT *mem_root= thd->mem_root;
    thd->mem_root= &thd->debug_event_root;
    /* This keeps a plugin with its variables */
    mysql_prlock_rdlock(&LOCK_system_variables_hash);
    sys_var *var= intern_find_sys_var(name, length);
    if (var && !var->check_type(scope) && !is_cookie(var->name))
    {
      char buff[SHOW_VAR_FUNC_BUFF_SIZE];
      SHOW_VAR show= { var->name.str, var, SHOW_SYS };
      const CHARSET_INFO *cs= system_charset_info;
      size_t text_length;
      /*
        Only a global value can change under us, e.g. a ptr/size pair. As for
        the session tracker, a plugin's session variable may be copied from
        the global ones, and one only of the session may take the lock
      */
      const bool lock= scope == OPT_GLOBAL || var->cast_pluginvar() ||
                       var->scope() != sys_var::SESSION;
      if (lock)
        mysql_mutex_lock(&LOCK_global_system_variables);
      const char *text= get_one_variable(thd, &show,
                                         lock ? scope : SHOW_OPT_SESSION_NO_LOCK,
                                         SHOW_SYS, NULL, &cs, buff,
                                         &text_length);
      res= copy_text(thd, &to->name, var->name.str, var->name.length,
                     system_charset_info) ||
           copy_text(thd, &to->value, text, text_length, cs);
      if (lock)
        mysql_mutex_unlock(&LOCK_global_system_variables);
    }
    mysql_prlock_unlock(&LOCK_system_variables_hash);
    thd->mem_root= mem_root;
  }
  thd->pop_internal_handler();
  return res;
}


static int cmp_name(const void *a, const void *b)
{
  const LEX_CSTRING *x= static_cast<const LEX_CSTRING *>(a);
  const LEX_CSTRING *y= static_cast<const LEX_CSTRING *>(b);
  int res= memcmp(x->str, y->str, MY_MIN(x->length, y->length));
  return res ? res : (x->length > y->length) - (x->length < y->length);
}


static unsigned int debug_variable_names(MYSQL_THD thd, int kind,
                                         MYSQL_CONST_LEX_STRING *to,
                                         unsigned int size)
{
  MEM_ROOT *root= &thd->debug_event_root;
  LEX_CSTRING *names= NULL;
  uint count= 0;

  free_root(root, MYF(0));
  if (kind == MARIADB_AUDIT_DEBUG_USER)
  {
    const uint records= thd->user_vars.records;
    if (!(names= (LEX_CSTRING *) alloc_root(root, (records + 1) *
                                              sizeof(*names))))
      return 0;
    for (uint i= 0; i < records; i++)
      names[count++]= reinterpret_cast<user_var_entry *>
                      (my_hash_element(&thd->user_vars, i))->name;
  }
  else if (kind == MARIADB_AUDIT_DEBUG_SESSION ||
           kind == MARIADB_AUDIT_DEBUG_GLOBAL)
  {
    const enum_var_type scope= kind == MARIADB_AUDIT_DEBUG_GLOBAL ?
                               OPT_GLOBAL : OPT_SESSION;
    MEM_ROOT *mem_root= thd->mem_root;
    thd->mem_root= root;
    mysql_prlock_rdlock(&LOCK_system_variables_hash);
    uint all= 0;
    SHOW_VAR *vars= enumerate_sys_vars(thd, false, scope);
    while (vars && vars[all].name)
      all++;
    if (vars && (names= (LEX_CSTRING *) alloc_root(root, (all + 1) *
                                                    sizeof(*names))))
      for (uint i= 0; i < all; i++)
      {
        sys_var *var= reinterpret_cast<sys_var *>(vars[i].value);
        /* The plugin which has it can go when the lock is released */
        if (!var->check_type(scope) && !is_cookie(var->name) &&
            (names[count].str= strmake_root(root, var->name.str,
                                            var->name.length)))
          names[count++].length= var->name.length;
      }
    mysql_prlock_unlock(&LOCK_system_variables_hash);
    thd->mem_root= mem_root;
  }
  if (count)
  {
    my_qsort(names, count, sizeof(*names), cmp_name);
    memcpy(to, names, MY_MIN(count, size) * sizeof(*names));
  }
  return count;
}



const struct mariadb_audit_debug_services sp_debug_services=
{
  MARIADB_AUDIT_DEBUG_SERVICES_VERSION,
  debug_frame, debug_variable, debug_set_variable, debug_lines, debug_source,
  debug_wait, debug_wake, debug_return_value, debug_check_cookie,
  debug_other_variable, debug_variable_names
};
