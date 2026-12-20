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

  LEX_CSTRING m_name;
  LEX_CSTRING m_language;
  uint m_result_sets;

  sp_instr_external(uint ip, sp_pcontext *ctx, 
                    const LEX_CSTRING &name, const LEX_CSTRING &language,
                    uint result_sets)
   :sp_instr(ip, ctx),
    m_name(name), m_language(language), m_result_sets(result_sets)
  { }
  virtual ~sp_instr_external() = default;
  
  int execute(THD *thd, uint *nextp) override;

  void print(String *str) override;

  PSI_statement_info* get_psi_info() override { return & psi_info; }
  static PSI_statement_info psi_info;

#ifdef PSM_INLINE_SQL
private:

  MYSQL_PSM_ROUTINE m_routine;
  plugin_ref m_plugin;
  sp_lex_keeper m_lex_keeper;
  String m_str_value;
  enum enum_server_command m_command;
  char* m_packet;
  uint m_packet_length;

public:
  static int psm_field_ptr(MYSQL_PSM_CONTEXT, int idx, 
                           int *field_type, void **ptr, int *length);
  static int psm_store_null(MYSQL_PSM_CONTEXT, int idx);
  static int psm_store_string(MYSQL_PSM_CONTEXT, int idx, 
                              const char *str, int length, 
                              const struct charset_info_st *cs);
  static int psm_store_double(MYSQL_PSM_CONTEXT, int idx, 
                              double nr, int precision);
  static int psm_store_integer(MYSQL_PSM_CONTEXT, int idx, 
                               long long nr, char unsigned_val);
  static int psm_store_time(MYSQL_PSM_CONTEXT, int idx, 
                            struct st_mysql_time *ltime);
  static int psm_val_null(MYSQL_PSM_CONTEXT, int idx);
  static const char *psm_val_string(MYSQL_PSM_CONTEXT, int idx, 
                                    char *buf, int *length, 
                                    const struct charset_info_st **cs);
  static long long psm_val_integer(MYSQL_PSM_CONTEXT, int idx);
  static double psm_val_double(MYSQL_PSM_CONTEXT, int idx);
  static int psm_row_field(MYSQL_PSM_CONTEXT, const char *title,
                           int field_type, int size, int precision);
  static int psm_row_prepare(MYSQL_PSM_CONTEXT);
  static int psm_row_send(MYSQL_PSM_CONTEXT);
  static int psm_row_send_eof(MYSQL_PSM_CONTEXT);
  static int psm_field_metadata(MYSQL_PSM_CONTEXT, int idx,
                        		int *max_length, char *maybe_null,
								char *const_item, char *arg_type,
								const char **attributes, int *attribute_length);
  static int psm_rsstore_null(MYSQL_PSM_CONTEXT, int idx);
  static int psm_rsstore_string(MYSQL_PSM_CONTEXT, int idx, 
                                const char *str, int length, 
                                const struct charset_info_st *cs);
  static int psm_rsstore_double(MYSQL_PSM_CONTEXT, int idx, 
                                double nr, int precision);
  static int psm_rsstore_integer(MYSQL_PSM_CONTEXT, int idx, 
                                 long long nr, char unsigned_val);
  static int psm_rsstore_time(MYSQL_PSM_CONTEXT, int idx, 
                              struct st_mysql_time *ltime);
  static int psm_rsrow_field(MYSQL_PSM_CONTEXT, const char *title,
                           int field_type, int size, int precision);
  static int psm_rsrow_prepare(MYSQL_PSM_CONTEXT);
  static int psm_rsrow_send(MYSQL_PSM_CONTEXT);
  static int psm_rsrow_send_eof(MYSQL_PSM_CONTEXT);
#endif /* PSM_INLINE_SQL */
}; // class sp_instr_external : public sp_instr


void psm_release_routines(THD *thd);
void psm_close_sessions(THD *thd);

bool check_external_routine_access(THD *thd, const st_sp_chistics &chistics);
bool check_external_routine_create(THD *thd, const st_sp_chistics &chistics);

#endif /* _SP_PSM_H_ */
