/*
  Copyright (c) 2026 Antony T Curtis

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

#include "mariadb.h"
#include "sql_priv.h"
#include "sql_class.h"
#include "sql_select.h"
#include "create_tmp_table.h"
#include "sql_base.h"
#include "sql_show.h"                           // append_identifier
#include "sql_acl.h"
#include "sql_parse.h"                          // any_db
#include "sp.h"
#include "sp_head.h"
#include "sp_rcontext.h"
#include "psm_table_function.h"


/* The table in FROM. It reads what the routine has sent */

class ha_psm_table final: public handler
{
  Table_function_psm *m_function;
  select_unit m_rows;
  bool m_filled;
  /*
    The position of a row is its number. It stays the same if the routine has
    run again with the same arguments, as DuplicateWeedout needs it. The
    position in m_rows can be an address in memory.
  */
  DYNAMIC_ARRAY m_positions;            // in m_rows, by the number of the row
  ulonglong m_row;                      // number of the current one

  bool fill();

public:
  ha_psm_table(THD *thd, TABLE_SHARE *share_arg, Table_function_psm *function)
   :handler(table_function_hton(), share_arg), m_function(function),
    m_rows(thd), m_filled(false), m_row(0)
  {
    bzero(&m_positions, sizeof(m_positions));
    /* There is no ha_data for mark_trx_read_write_internal() */
    mark_trx_read_write_done= 1;
    ref_length= 8;
  }
  ~ha_psm_table() override
  {
    if (m_rows.table)
      free_tmp_table(m_rows.table->in_use, m_rows.table);
    delete_dynamic(&m_positions);
  }

  handler *clone(const char *name, MEM_ROOT *mem_root) override
  { return NULL; }
  const char *table_type() const override { return "TABLE function"; }
  ulonglong table_flags() const override
  {
    return HA_FAST_KEY_READ | HA_NULL_IN_KEY | HA_REC_NOT_IN_SEQ |
           HA_NO_TRANSACTIONS | HA_HAS_RECORDS;
  }
  ulong index_flags(uint inx, uint part, bool all_parts) const override
  { return HA_ONLY_WHOLE_INDEX | HA_KEY_SCAN_NOT_ROR; }
  ha_rows records() override { return HA_POS_ERROR; }

  int open(const char *name, int mode, uint test_if_locked) override
  { return 0; }
  int close(void) override { return 0; }
  int create(const char *name, TABLE *form, HA_CREATE_INFO *create_info)
    override
  { return 1; }
  void update_optimizer_costs(OPTIMIZER_COSTS *costs) override
  { *costs= heap_optimizer_costs; }
  int info(uint) override
  {
    /* Not 0 or 1. The optimizer uses Table_function::get_estimates() */
    stats.records= 4;
    return 0;
  }
  int extra(enum ha_extra_function operation) override { return 0; }
  THR_LOCK_DATA **store_lock(THD *thd, THR_LOCK_DATA **to,
                             enum thr_lock_type lock_type) override
  { return NULL; }

  int rnd_init(bool scan) override;
  int rnd_end() override { return m_rows.table->file->ha_rnd_end(); }
  int rnd_next(uchar *buf) override
  {
    m_row++;
    return m_rows.table->file->ha_rnd_next(buf);
  }
  int rnd_pos(uchar *buf, uchar *pos) override;
  void position(const uchar *record) override;
  void print_error(int error, myf errflag) override
  {
    /* The routine has already given the reason */
    if (!table->in_use->is_error())
      handler::print_error(error, errflag);
  }
};


void ha_psm_table::position(const uchar *record)
{
  handler *file= m_rows.table->file;
  file->position(record);
  /* If there is no memory then the error is set, and rnd_pos() fails */
  if (!m_positions.size_of_element)
    my_init_dynamic_array(PSI_INSTRUMENT_ME, &m_positions, file->ref_length,
                          0, 1024, MYF(MY_WME | MY_THREAD_SPECIFIC));
  (void) set_dynamic(&m_positions, file->ref, (size_t) m_row);
  int8store(ref, m_row);
}


int ha_psm_table::rnd_pos(uchar *buf, uchar *pos)
{
  m_row= uint8korr(pos);
  if (m_row >= m_positions.elements)
    return HA_ERR_OUT_OF_MEM;
  return m_rows.table->file->ha_rnd_pos(buf, dynamic_array_ptr(&m_positions,
                                                               (size_t) m_row));
}


/*
  The routine runs once for each execution of the query, and again for each
  scan if its arguments can have other values.
*/

int ha_psm_table::rnd_init(bool scan)
{
  DBUG_ENTER("ha_psm_table::rnd_init");
  if (m_rows.table && m_rows.table->file->inited == RND)
    m_rows.table->file->ha_rnd_end();           // a second scan without an end
  if ((!m_filled || (scan && m_function->used_tables())) && fill())
    DBUG_RETURN(HA_ERR_GENERIC);
  if (scan)
    m_row= 0;
  DBUG_RETURN(m_rows.table->file->ha_rnd_init(scan));
}


bool ha_psm_table::fill()
{
  THD *thd= table->in_use;
  DBUG_ENTER("ha_psm_table::fill");

  reset_dynamic(&m_positions);

  if (!m_rows.table)
  {
    if (m_function->create_rows(thd, &m_rows))
      DBUG_RETURN(true);
  }
  else
  {
    handler *file= m_rows.table->file;
    int error;
    m_filled= false;
    if ((error= file->extra(HA_EXTRA_RESET_STATE)) ||
        (error= file->ha_delete_all_rows()))
    {
      file->print_error(error, MYF(0));
      DBUG_RETURN(true);
    }
  }

  if (m_function->execute(thd, &m_rows))
    DBUG_RETURN(true);
  m_filled= true;
  DBUG_RETURN(false);
}


/* Makes both tables: the one in FROM, and the one which keeps the rows */

class Create_psm_table final: public Create_tmp_table
{
  Table_function_psm *m_function;       // NULL for the one with the rows

public:
  Create_psm_table(Table_function_psm *function)
   :Create_tmp_table((ORDER *) 0, 0, 0, TMP_TABLE_ALL_COLUMNS, HA_POS_ERROR),
    m_function(function)
  { }

  bool choose_engine(THD *thd, TABLE *table, TMP_TABLE_PARAM *param) override
  {
    if (!m_function)
      return Create_tmp_table::choose_engine(thd, table, param);
    table->file= new (&table->mem_root) ha_psm_table(thd, table->s,
                                                     m_function);
    if (!table->file)
      return true;
    table->file->init();
    return false;
  }

  TABLE *create(THD *thd, TMP_TABLE_PARAM *param, const LEX_CSTRING *alias,
                List<Spvar_definition> &columns);

private:
  bool add_columns(THD *thd, TABLE *table, List<Spvar_definition> &columns);
};


bool Create_psm_table::add_columns(THD *thd, TABLE *table,
                                   List<Spvar_definition> &columns)
{
  TABLE_SHARE *share= table->s;
  MEM_ROOT *root= &table->mem_root;
  List_iterator_fast<Spvar_definition> it(columns);
  uint fieldnr= 0;

  current_counter= other;
  while (const Spvar_definition *column= it++)
  {
    /* The function can leave the cache while the table still exists */
    Spvar_definition def(*column);
    LEX_CSTRING name= safe_lexcstrdup_root(root, column->field_name);
    if (!name.str)
      return true;
    if (def.typelib())
    {
      const TYPELIB *typelib= copy_typelib(root, def.typelib());
      if (!typelib)
        return true;
      def.set_typelib(typelib);
    }

    const uint uneven_bits= m_uneven_bit_length;
    Field *field= def.make_field(share, root, &name);
    if (!field)
      return true;
    field->init(table);
    add_field(table, field, fieldnr++, false);
    m_uneven_bit[current_counter]+= m_uneven_bit_length - uneven_bits;
  }

  share->fields= fieldnr;
  share->blob_fields= m_blob_count;
  table->field[fieldnr]= 0;
  share->blob_field[m_blob_count]= 0;
  share->column_bitmap_size= bitmap_buffer_size(share->fields);
  return false;
}


TABLE *Create_psm_table::create(THD *thd, TMP_TABLE_PARAM *param,
                                const LEX_CSTRING *alias,
                                List<Spvar_definition> &columns)
{
  TABLE *table;
  DBUG_ENTER("Create_psm_table::create");

  param->init();
  param->table_charset= system_charset_info;
  param->field_count= columns.elements;
  param->tmp_name= "psm";
  if (!(table= start(thd, param, alias)))
    DBUG_RETURN(NULL);
  if (add_columns(thd, table, columns) ||
      finalize(thd, table, param, m_function != NULL, true))
  {
    free_tmp_table(thd, table);
    DBUG_RETURN(NULL);
  }
  DBUG_RETURN(table);
}


bool Table_function_psm::create_rows(THD *thd, select_unit *rows) const
{
  rows->table= Create_psm_table(NULL).
                 create(thd, &rows->tmp_table_param, &empty_clex_str,
                        *m_sp->m_return_field_def.row_field_definitions());
  return !rows->table;
}


TABLE *Table_function_psm::create_table(THD *thd, TABLE_LIST *sql_table,
                                        Open_table_context *ot_ctx)
{
  TMP_TABLE_PARAM param;
  TABLE *table;
  MDL_request mdl_request;
  DBUG_ENTER("Table_function_psm::create_table");

  /*
    The routines of the statement are locked and loaded after its tables, but
    the columns are needed here. open_and_process_routine() will find the same
    lock and the same routine.
  */
  MDL_key key(sp_handler_function.get_mdl_type(), m_name->m_db.str,
              m_name->m_name.str);
  MDL_REQUEST_INIT_BY_KEY(&mdl_request, &key, MDL_SHARED, MDL_TRANSACTION);
  if (sp_acquire_mdl(thd, &mdl_request, ot_ctx) ||
      sp_handler_function.sp_cache_routine(thd, m_name, &m_sp))
    DBUG_RETURN(NULL);

  if (!m_sp || !m_sp->is_table_function() ||
      !(thd->lex->context_analysis_only & CONTEXT_ANALYSIS_ONLY_VIEW) ||
      thd->lex->sql_command == SQLCOM_CREATE_VIEW)
  {
    /*
      Without the right to execute it, nothing is told about it. The names of
      its columns could be found out with USING before fix_arguments().
    */
    Security_context *save_security_ctx= thd->security_ctx;
    if (sql_table->security_ctx)
      thd->security_ctx= sql_table->security_ctx;
    bool denied= m_sp ? m_sp->check_execute_access(thd) :
                        check_routine_access(thd, EXECUTE_ACL, &m_name->m_db,
                                             &m_name->m_name,
                                             &sp_handler_function, false);
    thd->security_ctx= save_security_ctx;
    if (!denied && !m_sp)
      my_error(ER_SP_DOES_NOT_EXIST, MYF(0), "FUNCTION",
               ErrConvDQName(m_name).ptr());
    else if (!denied && !m_sp->is_table_function())
      my_error(ER_WRONG_USAGE, MYF(0), "TABLE()",
               "a function without RETURNS TABLE");
    if (denied || !m_sp || !m_sp->is_table_function())
    {
      if (sql_table->belong_to_view)
        sql_table->replace_view_error_with_generic(thd);
      DBUG_RETURN(NULL);
    }
  }

  if (!(table= Create_psm_table(this).
                 create(thd, &param, &sql_table->alias,
                        *m_sp->m_return_field_def.row_field_definitions())))
    DBUG_RETURN(NULL);

  table->db_stat= HA_OPEN_KEYFILE;
  if (unlikely(table->file->ha_open(table, table->s->path.str, O_RDWR,
                                    HA_OPEN_TMP_TABLE | HA_OPEN_INTERNAL_TABLE |
                                    HA_OPEN_SIZE_TRACKING)))
  {
    free_tmp_table(thd, table);
    DBUG_RETURN(NULL);
  }
  table->set_created();
  table->s->max_rows= ~(ha_rows) 0;
  table->s->db= any_db;
  table->s->table_name= { STRING_WITH_LEN("table_function") };
  table->s->tmp_table= INTERNAL_TMP_TABLE;
  table->alias_name_used= true;
  table->grant.privilege= SELECT_ACL;
  bitmap_clear_all(table->read_set);
  table->next= thd->derived_tables;
  thd->derived_tables= table;

  sql_table->schema_table_name.length= 0;
  sql_table->table= table;
  DBUG_RETURN(table);
}


/* create_table() has checked the access */

bool Table_function_psm::fix_arguments(THD *thd)
{
  thd->where= THD_WHERE::FROM_CLAUSE;
  if (m_sp->check_argument_count(m_arg_count))
    return true;
  for (uint i= 0; i < m_arg_count; i++)
  {
    if (m_args[i]->fix_fields_if_needed_for_scalar(thd, &m_args[i]))
      return true;
  }
  return false;
}


/* See Item_sp::execute_impl() */

bool Table_function_psm::execute(THD *thd, select_unit *rows)
{
  Sub_statement_state statement_state;
  Security_context *save_security_ctx= thd->security_ctx;
  sp_rcontext *context= NULL;
  MEM_ROOT call_root;
  LEX *lex= thd->lex;
  const ulonglong save_limit= lex->limit_rows_examined_cnt;
  const ulonglong save_accessed= thd->accessed_rows_and_keys;
  bool error;
  DBUG_ENTER("Table_function_psm::execute");

  /* LIMIT ROWS EXAMINED is for reading the rows, all of them are needed */
  lex->limit_rows_examined_cnt= ULONGLONG_MAX;

  if (m_context->security_ctx)
    thd->security_ctx= m_context->security_ctx;

  if (!(error= m_sp->check_execute_access(thd)))
  {
    init_sql_alloc(key_memory_sp_head_call_root, &call_root,
                   MEM_ROOT_BLOCK_SIZE, 0, MYF(0));
    Query_arena call_arena(&call_root, Query_arena::STMT_SP_QUERY_ARGUMENTS);

    thd->reset_sub_statement_state(&statement_state, SUB_STMT_FUNCTION);
    error= m_sp->execute_table_function(thd, m_args, m_arg_count, rows,
                                        &context, &call_arena);
    delete context;
    call_arena.free_items();
    free_root(&call_root, MYF(0));
    thd->restore_sub_statement_state(&statement_state);
  }

  lex->limit_rows_examined_cnt= save_limit;
  thd->accessed_rows_and_keys= save_accessed;
  thd->security_ctx= save_security_ctx;
  if (error && thd->is_error())
    m_context->process_error(thd);
  if (thd->killed)
    thd->send_kill_message();
  DBUG_RETURN(error);
}


int Table_function_psm::walk_items(Item_processor processor, void *argument,
                                   item_walk_flags flags)
{
  for (uint i= 0; i < m_arg_count; i++)
  {
    if (m_args[i]->walk(processor, argument, flags))
      return 1;
  }
  return 0;
}


void Table_function_psm::fix_after_pullout(TABLE_LIST *sql_table,
                                           st_select_lex *new_parent,
                                           bool merge)
{
  for (uint i= 0; i < m_arg_count; i++)
    m_args[i]->fix_after_pullout(new_parent, &m_args[i], merge);
  sql_table->dep_tables= used_tables();
}


void Table_function_psm::update_used_tables()
{
  for (uint i= 0; i < m_arg_count; i++)
    m_args[i]->update_used_tables();
}


table_map Table_function_psm::used_tables() const
{
  table_map map= 0;
  for (uint i= 0; i < m_arg_count; i++)
    map|= m_args[i]->used_tables();
  return map;
}


int Table_function_psm::print(THD *thd, TABLE_LIST *sql_table, String *str,
                              enum_query_type query_type)
{
  if (str->append(STRING_WITH_LEN("TABLE(")) ||
      append_identifier(thd, str, &m_name->m_db) ||
      str->append('.') ||
      append_identifier(thd, str, &m_name->m_name) ||
      str->append('('))
    return 1;
  for (uint i= 0; i < m_arg_count; i++)
  {
    if (i && str->append(','))
      return 1;
    m_args[i]->print(str, query_type);
  }
  return str->append(STRING_WITH_LEN("))"));
}


bool Table_function_psm::explain_name(String *str) const
{
  return str->append(m_name->m_db) || str->append('.') ||
         str->append(m_name->m_name);
}
