#ifndef TABLE_FUNCTION_INCLUDED
#define TABLE_FUNCTION_INCLUDED

/* Copyright (c) 2020, MariaDB Corporation. All rights reserved.

   This program is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation; version 2 of the License.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with this program; if not, write to the Free Software
   Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1335  USA */

class Open_table_context;

/* For the handlers of table functions */
handlerton *table_function_hton();

/*
  Class represents the table function, the function
  that returns the table as a result so supposed to appear
  in the FROM list of the SELECT statement.

  As the parser finds the table function in the list it
  creates an instance of a child of this class, storing it
  into the TABLE_LIST::table_function.
  Then the TABLE is created based on it by create_table(), when
  the tables of the statement are opened. Its handler makes the rows.
*/

class Table_function : public Sql_alloc
{
public:
  virtual ~Table_function() = default;

  /*** Name resolution functions ***/
  bool setup(THD *thd, TABLE_LIST *sql_table, SELECT_LEX *s_lex);
  void set_name_resolution_context(Name_resolution_context *arg)
  {
    m_context= arg;
  }

  virtual int walk_items(Item_processor processor,
                         void *argument, item_walk_flags flags)= 0;

  /*** Functions for interaction with the Query Optimizer ***/
  virtual void fix_after_pullout(TABLE_LIST *sql_table,
                                 st_select_lex *new_parent, bool merge)= 0;
  virtual void update_used_tables()= 0;
  virtual table_map used_tables() const= 0;
  bool join_cache_allowed() const
  {
    /*
      Can use join cache when we have an outside reference.
      If there's dependency on any other table or randomness,
      cannot use it.
    */
    return !(used_tables() & ~OUTER_REF_TABLE_BIT);
  }
  /* If the optimizer should not read it to find out a value */
  virtual bool is_expensive() const { return false; }
  virtual void get_estimates(ha_rows *out_rows,
                             double *scan_time, double *startup_cost);

  virtual int print(THD *thd, TABLE_LIST *sql_table,
                    String *str, enum_query_type query_type)= 0;
  /* Name for EXPLAIN, returns true for an error */
  virtual bool explain_name(String *str) const= 0;

  /* Make sql_table->table. Returns NULL for an error */
  virtual TABLE *create_table(THD *thd, TABLE_LIST *sql_table,
                              Open_table_context *ot_ctx)= 0;

protected:
  Table_function(): m_context(NULL), m_context_setup_done(false) {}

  /* Fix the arguments, whose names are resolved in m_context */
  virtual bool fix_arguments(THD *thd)= 0;

  /* Context to be used for resolving the arguments. */
  Name_resolution_context *m_context;

private:
  bool m_context_setup_done;
};

#endif /* TABLE_FUNCTION_INCLUDED */
