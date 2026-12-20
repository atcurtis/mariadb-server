#ifndef PSM_TABLE_FUNCTION_INCLUDED
#define PSM_TABLE_FUNCTION_INCLUDED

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

#include "table_function.h"

class sp_name;
class sp_head;
class select_unit;

/*
  TABLE(f(...)) in FROM, where f is an external function with
  RETURNS TABLE(...).

  The columns come from the declaration of the function, so it is loaded when
  the tables of the statement are opened. The routine runs when the table is
  scanned: it makes all its rows, which are kept in a temporary table.
*/

class Table_function_psm final: public Table_function
{
public:
  Table_function_psm(sp_name *name, Item **args, uint arg_count)
   :m_name(name), m_sp(NULL), m_args(args), m_arg_count(arg_count)
  { }

  int walk_items(Item_processor processor, void *argument,
                 item_walk_flags flags) override;
  void fix_after_pullout(TABLE_LIST *sql_table, st_select_lex *new_parent,
                         bool merge) override;
  void update_used_tables() override;
  table_map used_tables() const override;
  int print(THD *thd, TABLE_LIST *sql_table, String *str,
            enum_query_type query_type) override;
  bool explain_name(String *str) const override;
  /* EXPLAIN must not run the routine */
  bool is_expensive() const override { return true; }
  TABLE *create_table(THD *thd, TABLE_LIST *sql_table,
                      Open_table_context *ot_ctx) override;

  /* Run the routine, which sends its rows. Returns true for an error */
  bool execute(THD *thd, select_unit *rows);
  /* A table for the rows, with the same record format as the one in FROM */
  bool create_rows(THD *thd, select_unit *rows) const;

protected:
  bool fix_arguments(THD *thd) override;

private:
  sp_name *m_name;
  sp_head *m_sp;                // for the current execution
  Item **m_args;
  uint m_arg_count;
};

#endif /* PSM_TABLE_FUNCTION_INCLUDED */
