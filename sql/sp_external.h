/* -*- C++ -*- */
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

#ifndef _SP_PSM_H_
#define _SP_PSM_H_

#include "sp_instr.h"
#include <mysql/plugin_psm.h>


//
// Run a routine which is written in an external language: the only
// instruction of its sp_head.
//
class sp_instr_external : public sp_instr
{
public:

  LEX_CSTRING m_name;           // EXTERNAL NAME, or the code after AS
  LEX_CSTRING m_language;
  uint m_result_sets;
  bool m_inline;                // m_name is code for compile()
  /*
    A block (BEGIN NOT ATOMIC LANGUAGE x ... END) keeps its code compiled for
    as long as the statement lives, as a prepared statement keeps its Item
    tree: see sp_external_block_compile(). Routines use psm_find_routine().
  */
  MYSQL_PSM_ROUTINE m_block_handle;
  plugin_ref m_block_plugin;
  THD *m_block_thd;
  /* A fenced block's handle is of the process psm_fence_serial() names */
  bool m_block_fenced;
  ulonglong m_block_serial;
  /* Of a library, see version(); empty until asked for */
  mutable char m_version[33];

  sp_instr_external(uint ip, sp_pcontext *ctx, 
                    const LEX_CSTRING &name, const LEX_CSTRING &language,
                    uint result_sets, bool is_inline)
   :sp_instr(ip, ctx),
    m_name(name), m_language(language), m_result_sets(result_sets),
    m_inline(is_inline), m_block_handle(NULL), m_block_plugin(NULL),
    m_block_thd(NULL), m_block_fenced(false), m_block_serial(0)
  { m_version[0]= 0; }
  virtual ~sp_instr_external();
  
  int execute(THD *thd, uint *nextp) override;
  bool execute_fenced_block(THD *thd, class Psm_context *context);
  const char *version() const;

  void print(String *str) override;

  PSI_statement_info* get_psi_info() override { return & psi_info; }
  static PSI_statement_info psi_info;
}; // class sp_instr_external : public sp_instr


/* psm_fenced: the languages whose routines are fenced by default */
extern char *psm_fenced_languages;
/* psm_deny_not_fenced: the languages which may not run in the server */
extern char *psm_deny_not_fenced_languages;
void psm_deny_not_fenced_check();
extern char *opt_psm_cache_dir, *opt_psm_fenced_cache_dir;
extern char *opt_psm_library_dir;
bool psm_library_init();
const char *psm_fence_cache_dir();
/* Adds those of the cache directories in the data directory to ignore_db_dirs */
void psm_library_ignore_db_dir();

void psm_release_routines(THD *thd);
void psm_close_sessions(THD *thd);

/* SQL in the session of the routine which is running, see plugin_psm.h */
int psm_sql_open(THD *thd, ulonglong client_flags, uint collation,
                 MYSQL_PSM_SQL *sql);
int psm_sql_command(THD *thd, MYSQL_PSM_SQL sql, const uchar *packet,
                    size_t length, const uchar **reply, size_t *reply_length);
void psm_sql_close(THD *thd, MYSQL_PSM_SQL sql);

bool psm_check_command(THD *thd, LEX *lex);
bool psm_is_killed(const THD *thd);
bool psm_check_data_access(THD *thd, uint command_flags, TABLE_LIST *tables);
bool psm_check_locks(THD *thd, TABLE_LIST *tables);

bool check_external_routine_access(THD *thd, const st_sp_chistics &chistics);
bool check_external_routine_create(THD *thd, const sp_head *sp);
bool psm_load_library(THD *thd, enum enum_psm_library_op op,
                      const sp_head *library);
void psm_library_changed(THD *thd, const sp_head *library);
void psm_drop_library(THD *thd, const LEX_CSTRING &db,
                      const LEX_CSTRING &name, const LEX_CSTRING &language);
bool sp_external_block_check(THD *thd, sp_head *sp);
bool psm_append_using(String *to, const LEX_CSTRING &db,
                      const LEX_CSTRING &name, const LEX_CSTRING &alias);
int psm_using_list(THD *thd, const LEX_CSTRING &libraries,
                   st_mysql_psm_using **list);
bool psm_show_using(String *buf, const LEX_CSTRING &libraries);
void psm_returns_table(THD *thd, String &result,
                       const Virtual_tmp_table &table);

/*
  OPTIMIZE [LOCAL | NO_WRITE_TO_BINLOG] LIBRARY name [, name ...]: each
  library's language loads it again, with PSM_LIBRARY_OPTIMIZE. A row is
  sent for each name, as OPTIMIZE TABLE sends them.
*/

class Sql_cmd_optimize_library: public Sql_cmd
{
  List<sp_name> m_names;
public:
  bool add_name(THD *thd, sp_name *name)
  { return m_names.push_back(name, thd->mem_root); }
  bool execute(THD *thd) override;
  enum_sql_command sql_command_code() const override
  { return SQLCOM_OPTIMIZE_LIBRARY; }
};

bool sp_external_block_compile(THD *thd, sp_head *sp);
bool check_external_routine_flags(const sp_head *sp,
                                  enum_sp_data_access daccess);

#endif /* _SP_PSM_H_ */
