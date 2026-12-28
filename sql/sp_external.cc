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
#include "sp_cache.h"
#include "sp_rcontext.h"
#include "sp_external.h"
#include "psm_client.h"
#include "psm_fence.h"
#include <string>
#include "sql_parse.h"
#include "sql_prepare.h"
#include "sql_db.h"
#include "sql_show.h"                           // ignore_db_dirs_append
#include "sql_admin.h"
#include "sql_table.h"
#include "sql_cache.h"
#include "sql_audit.h"
#include "transaction.h"
#include "tztime.h"
#include "sql_time.h"
#include "sql_type_json.h"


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

static bool psm_open_session(THD *thd, plugin_ref plugin);

struct psm_language_by_name
{
  const LEX_CSTRING *name;
  plugin_ref plugin;
};

static my_bool psm_find_language(THD *thd, plugin_ref plugin, void *arg)
{
  psm_language_by_name *find= (psm_language_by_name *) arg;
  const st_mysql_psmlanguage *descriptor=
    (const st_mysql_psmlanguage *) plugin_decl(plugin)->info;
  if (!descriptor->language ||
      !Lex_ident_plugin(*find->name).streq(
        Lex_cstring_strlen(descriptor->language)))
    return FALSE;
  find->plugin= my_plugin_lock(thd, plugin);
  return find->plugin != NULL;
}

/* A plugin of that name, or else a plugin which says it is that language */

static plugin_ref lock_language(THD *thd, const LEX_CSTRING *name)
{
  plugin_ref plugin= my_plugin_lock_by_name(thd, name, MariaDB_PSM_PLUGIN);
  if (plugin && plugin_state(plugin) != PLUGIN_IS_READY)
  {
    plugin_unlock(thd, plugin);
    plugin= NULL;
  }
  if (!plugin)
  {
    psm_language_by_name find= { name, NULL };
    plugin_foreach(thd, psm_find_language, MariaDB_PSM_PLUGIN, &find);
    plugin= find.plugin;
  }
  if (!plugin)
    my_error(ER_PLUGIN_IS_NOT_LOADED, MYF(0), name->str);
  return plugin;
}


char *psm_fenced_languages;
READ_ONLY_SYSVAR char *psm_deny_not_fenced_languages;

/* The server's side of psm_fence_service: this is not a fence process */

extern "C" int psm_in_fence(void)
{
  return 0;
}


/*
  The server's side of psm_library_service. Where each language plugin keeps
  what it makes of its libraries, see psm_cache_dir(): by default
  #psm_cache in the data directory, which is never taken for a database: it
  is added to ignore_db_dirs, as the binary log's cache directory is.
*/

READ_ONLY_SYSVAR char *opt_psm_cache_dir;

/*
  The one of fence processes, if it is another: they may be of another
  user, who could change what the server runs
*/

READ_ONLY_SYSVAR char *opt_psm_fenced_cache_dir;
static bool psm_two_caches= false;

/*
  The files of libraries which are named by EXTERNAL NAME, for every
  language: by default psm in the share directory, as the server finds that
  for its messages.
*/

READ_ONLY_SYSVAR char *opt_psm_library_dir;

/* The directory without links or "..", as far as it exists */

static std::string psm_real_dir(const char *dir)
{
  char path[FN_REFLEN], real[FN_REFLEN];
  size_t length;
  std::string rest;

  my_load_path(path, dir, mysql_real_data_home);
  cleanup_dirname(path, path);
  for (length= strlen(path); length; )
  {
    while (length > 1 && path[length - 1] == FN_LIBCHAR)
      path[--length]= 0;
    if (!my_realpath(real, path, MYF(0)))
      return rest.empty() ? real :
             std::string(real) + (real[1] ? FN_DIRSEP : "") + rest;
    size_t name= length;
    while (name && path[name - 1] != FN_LIBCHAR)
      name--;
    rest= std::string(path + name) + (rest.empty() ? "" : FN_DIRSEP) + rest;
    path[length= name]= 0;
  }
  return rest;
}


/* Whether the first is the second, or a directory in it */

static bool psm_is_below(const std::string &dir, const std::string &of)
{
  return !dir.compare(0, of.size(), of) &&
         (dir.size() == of.size() || of.back() == FN_LIBCHAR ||
          dir[of.size()] == FN_LIBCHAR);
}


static bool psm_fence_is_outside()
{
  return psm_fence_socket && *psm_fence_socket;
}


/* What HELLO tells a fence process, whose fmp may have another; or empty */

const char *psm_fence_cache_dir()
{
  if (opt_psm_fenced_cache_dir && *opt_psm_fenced_cache_dir)
    return opt_psm_fenced_cache_dir;
  return psm_fence_is_outside() ? "" : opt_psm_cache_dir;
}


/* True if the server can't start with its directories */

bool psm_library_init()
{
  static char path[FN_REFLEN], library_path[FN_REFLEN],
              fenced_path[FN_REFLEN];
  if (!opt_psm_cache_dir || !*opt_psm_cache_dir)
  {
    fn_format(path, "#psm_cache", mysql_real_data_home, "",
              MY_UNPACK_FILENAME | MY_SAFE_PATH);
    opt_psm_cache_dir= path;
  }
  if (!opt_psm_library_dir || !*opt_psm_library_dir)
  {
    /* SHAREDIR under the base directory is taken as relative to it */
    char share[FN_REFLEN];
    const char *dir= SHAREDIR;
    if (test_if_hard_path(dir) && is_prefix(dir, DEFAULT_MYSQL_HOME) &&
        strcmp(DEFAULT_MYSQL_HOME, FN_ROOTDIR))
    {
      dir+= strlen(DEFAULT_MYSQL_HOME);
      while (*dir == FN_LIBCHAR || *dir == FN_LIBCHAR2)
        dir++;
    }
    if (test_if_hard_path(dir))
      strmake_buf(share, dir);
    else
      strxnmov(share, sizeof(share) - 1, mysql_home, dir, NullS);
    convert_dirname(share, share, NullS);
    fn_format(library_path, "psm", share, "",
              MY_UNPACK_FILENAME | MY_SAFE_PATH);
    opt_psm_library_dir= library_path;
  }
  psm_two_caches= psm_fence_is_outside();
  if (opt_psm_fenced_cache_dir && *opt_psm_fenced_cache_dir)
  {
    /* An fmp has another current directory */
    my_load_path(fenced_path, opt_psm_fenced_cache_dir, mysql_real_data_home);
    opt_psm_fenced_cache_dir= fenced_path;
    std::string fenced= psm_real_dir(opt_psm_fenced_cache_dir),
                server= psm_real_dir(opt_psm_cache_dir);
    if (psm_two_caches && (psm_is_below(fenced, server) ||
                           psm_is_below(server, fenced)))
    {
      sql_print_error("psm_fenced_cache_dir can't be psm_cache_dir, or one "
                      "in the other, with psm_fence_socket: the user of an "
                      "fmp could change what the server runs");
      return true;
    }
    if (fenced != server)
      psm_two_caches= true;
  }
  return false;
}

/*
  The default psm_cache_dir, in the data directory, is not a database, nor
  is psm_fenced_cache_dir if it is there. This
  is called once ignore_db_dirs is read and before plugins start.
*/
void psm_library_ignore_db_dir()
{
  char path[FN_REFLEN];
  fn_format(path, "#psm_cache", mysql_real_data_home, "",
            MY_UNPACK_FILENAME | MY_SAFE_PATH);
  if (!strcmp(path, opt_psm_cache_dir))
    ignore_db_dirs_append("#psm_cache");
  if (opt_psm_fenced_cache_dir && *opt_psm_fenced_cache_dir)
  {
    std::string dir= psm_real_dir(opt_psm_fenced_cache_dir);
    size_t name= dir.rfind(FN_LIBCHAR) + 1;
    if (name > 1 && name < dir.size() &&
        dir.substr(0, name - 1) == psm_real_dir(mysql_real_data_home))
      ignore_db_dirs_append(dir.c_str() + name);
  }
}

extern "C" const char *psm_cache_dir(void)
{
  return opt_psm_cache_dir;
}

extern "C" const char *psm_library_dir(void)
{
  return opt_psm_library_dir;
}

thread_local const st_mysql_psmlanguage *psm_library_caller= NULL;


/*
  The next name of psm_fenced or psm_deny_not_fenced, lists of names
  separated by commas, without the spaces around it; false at the end
*/

static bool psm_next_name(const char **list, LEX_CSTRING *name)
{
  const char *p= *list;
  if (!p || !*p)
    return false;
  const char *end= strchr(p, ',');
  if (!end)
    end= p + strlen(p);
  *list= *end ? end + 1 : end;
  while (p < end && my_isspace(system_charset_info, *p))
    p++;
  while (end > p && my_isspace(system_charset_info, end[-1]))
    end--;
  *name= { p, (size_t) (end - p) };
  return true;
}


static bool psm_same_name(const char *a, const LEX_CSTRING &b)
{
  return strlen(a) == b.length &&
         !my_strnncoll(system_charset_info, (const uchar *) a, b.length,
                       (const uchar *) b.str, b.length);
}


/* Whether a name of psm_fenced is a plugin's: that of its language */

static bool psm_is_language(plugin_ref plugin, const LEX_CSTRING &name)
{
  const st_mysql_psmlanguage *descriptor=
    (const st_mysql_psmlanguage *) plugin_decl(plugin)->info;
  return psm_same_name(descriptor->language ? descriptor->language :
                                              plugin_name(plugin)->str, name);
}


/*
  For psm_deny_not_fenced its own name counts too: LANGUAGE takes either, so
  a list with only that name must not let the language run in the server
*/

static bool psm_is_language_or_plugin(plugin_ref plugin,
                                      const LEX_CSTRING &name)
{
  return psm_is_language(plugin, name) ||
         psm_same_name(plugin_name(plugin)->str, name);
}


static bool psm_in_list(const char *const *list, plugin_ref plugin,
                        bool (*is_name)(plugin_ref, const LEX_CSTRING &))
{
  bool found= false;
  LEX_CSTRING name;
  mysql_mutex_lock(&LOCK_global_system_variables);
  for (const char *p= *list; !found && psm_next_name(&p, &name); )
    found= is_name(plugin, name);
  mysql_mutex_unlock(&LOCK_global_system_variables);
  return found;
}


static bool psm_is_denied_language(plugin_ref plugin)
{
  return psm_in_list(&psm_deny_not_fenced_languages, plugin,
                     psm_is_language_or_plugin);
}


/* For psm_deny_not_fenced_check(): stops at the plugin of a name */

static my_bool psm_has_name(THD *, plugin_ref plugin, void *name)
{
  return psm_is_language_or_plugin(plugin, *(const LEX_CSTRING *) name);
}


/*
  At the server's start with psm_fence_socket: the DBA wants routines away
  from the server's user, so the error log says of which languages they
  aren't when they say so
*/

static my_bool psm_note_not_denied(THD *, plugin_ref plugin, void *)
{
  const st_mysql_psmlanguage *descriptor=
    (const st_mysql_psmlanguage *) plugin_decl(plugin)->info;
  if (!(descriptor->psm_flags & PSM_FLAGS_FENCE_REQUIRED) &&
      !psm_is_denied_language(plugin))
    sql_print_information("psm_fence_socket: routines of %s which are NOT "
                          "FENCED run in the server; psm_deny_not_fenced "
                          "can deny it", plugin_name(plugin)->str);
  return FALSE;
}


/*
  At the server's start: a name in psm_deny_not_fenced which is no plugin
  or language, as a misspelt one, denies nothing, so the error log says so
*/

void psm_deny_not_fenced_check()
{
  LEX_CSTRING name;
  bool any= false;
  for (const char *p= psm_deny_not_fenced_languages; psm_next_name(&p, &name); )
  {
    if (!name.length)
      continue;
    any= true;
    if (!plugin_foreach(NULL, psm_has_name, MariaDB_PSM_PLUGIN, &name))
      sql_print_warning("psm_deny_not_fenced: '%.*s' is no installed "
                        "plugin or its language", (int) name.length, name.str);
  }
  if (any && !psm_fence_available())
    sql_print_warning("psm_deny_not_fenced: fenced routines are not "
                      "available, so calls of the languages it names fail");
  if (psm_fence_socket && *psm_fence_socket)
    plugin_foreach(NULL, psm_note_not_denied, MariaDB_PSM_PLUGIN, NULL);
}


/*
  Whether a routine of a language runs fenced, in a process of its own: as
  the routine says, else as the language does by default, which is fenced if
  the language must be, or if it can be and is in psm_fenced. It is an error
  for the routine to say what its language can't do. While fenced routines
  are not available (psm_fence_available()), psm_fenced counts for nothing:
  only a routine which says FENCED, or whose language must be, is fenced,
  and its call fails. A language in psm_deny_not_fenced never runs in the
  server: its routines are fenced, or it is an error.
*/

static bool psm_is_fenced(const st_sp_chistics &chistics, plugin_ref plugin,
                          bool *fenced)
{
  const st_mysql_psmlanguage *descriptor=
    (const st_mysql_psmlanguage *) plugin_decl(plugin)->info;
  ulong fence= descriptor->psm_flags & PSM_FLAGS_FENCE_MASK;
  switch (chistics.fence) {
  case SP_FENCED:
    if (!fence)
    {
      my_error(ER_WRONG_USAGE, MYF(0), "FENCED",
               "a language which can't be fenced");
      return true;
    }
    *fenced= true;
    return false;
  case SP_NOT_FENCED:
    if (fence & PSM_FLAGS_FENCE_REQUIRED)
    {
      my_error(ER_WRONG_USAGE, MYF(0), "NOT FENCED",
               "a language which is only run fenced");
      return true;
    }
    if (psm_is_denied_language(plugin))
      goto denied;
    *fenced= false;
    return false;
  case SP_FENCE_DEFAULT:
    break;
  }
  if (psm_is_denied_language(plugin))
  {
    if (!fence)
      goto denied;
    *fenced= true;
    return false;
  }
  *fenced= (fence & PSM_FLAGS_FENCE_REQUIRED) ||
           ((fence & PSM_FLAGS_FENCE_SUPPORTED) && psm_fence_available() &&
            psm_in_list(&psm_fenced_languages, plugin, psm_is_language));
  return false;

denied:
  my_error(ER_OPTION_PREVENTS_STATEMENT, MYF(0), "--psm-deny-not-fenced");
  return true;
}


/*
  Whether psm_deny_not_fenced refuses each call of a routine: it says NOT
  FENCED, or says neither and its language can't be fenced. Not of a
  language which must be fenced, where NOT FENCED is an error at CREATE.
*/

static bool psm_is_denied(const st_sp_chistics &chistics, plugin_ref plugin)
{
  ulong fence= ((const st_mysql_psmlanguage *) plugin_decl(plugin)->info)->
                 psm_flags & PSM_FLAGS_FENCE_MASK;
  return !(fence & PSM_FLAGS_FENCE_REQUIRED) &&
         (chistics.fence == SP_NOT_FENCED ||
          (chistics.fence == SP_FENCE_DEFAULT && !fence)) &&
         psm_is_denied_language(plugin);
}


/*
  WITH COMMIT OR ROLLBACK, WITH FLUSH and WITH RESET say what a routine does
  by other means than SQL, so it must be NO SQL. A table function too, as the
  tables it would use must be opened and locked before the statement starts,
  and nothing tells which they are. This is not checked when a stored routine is
  loaded.
*/

bool check_external_routine_flags(const sp_head *sp,
                                  enum_sp_data_access daccess)
{
  const char *clause;

  if (!sp->chistics().is_external() || daccess == SP_NO_SQL)
    return false;
  if (sp->m_flags & sp_head::HAS_COMMIT_OR_ROLLBACK)
    clause= "WITH COMMIT OR ROLLBACK";
  else if (sp->m_flags & sp_head::HAS_SQLCOM_FLUSH)
    clause= "WITH FLUSH";
  else if (sp->m_flags & sp_head::HAS_SQLCOM_RESET)
    clause= "WITH RESET";
  else if (sp->is_table_function())
    clause= "RETURNS TABLE";
  else
    return false;
  my_error(ER_WRONG_USAGE, MYF(0), clause,
           daccess == SP_READS_SQL_DATA ? "READS SQL DATA" :
           daccess == SP_MODIFIES_SQL_DATA ? "MODIFIES SQL DATA" :
           "CONTAINS SQL");
  return true;
}


/*
  The type of a parameter or result as SHOW CREATE writes it, but "json"
  for JSON, which a field stores as a LONGTEXT. A type taken from a table
  column or a ROW has no such text here.
*/

static LEX_CSTRING psm_type_text(THD *thd, const Spvar_definition &def,
                                 TABLE_SHARE *share, TABLE *table)
{
  if (!def.is_explicit_data_type())
    return empty_clex_str;
  if (def.is_row())
    return { STRING_WITH_LEN("ROW") };
  if (Type_handler_json_common::is_json_type_handler(def.type_handler()))
    return { STRING_WITH_LEN("json") };
  Field *field= def.make_field(share, thd->mem_root, &empty_clex_str);
  if (!field)
    return empty_clex_str;
  field->table= table;
  table->in_use= thd;
  StringBuffer<MAX_FIELD_WIDTH> type(system_charset_info);
  field->sql_type(type);
  return thd->strmake_lex_cstring(type.ptr(), type.length());
}


/*
  The parameters of a routine for compile(), see st_mysql_psm_param, with
  the RETURN entry last for a function. On the statement's MEM_ROOT.
*/

static st_mysql_psm_param *psm_routine_params(THD *thd, sp_head *sp,
                                              int *count)
{
  sp_pcontext *pcont= sp->get_parse_context();
  const uint params= pcont->context_var_count();
  const bool is_function= sp->m_handler->type() == SP_TYPE_FUNCTION;
  st_mysql_psm_param *list=
    thd->alloc<st_mysql_psm_param>(params + is_function + 1);
  TABLE_SHARE share;
  TABLE table;

  if (!list)
    return NULL;
  bzero((char *) &table, sizeof(table));
  init_tmp_table_share(thd, &share, "", 0, "", "", true);
  for (uint i= 0; i < params; i++)
  {
    const sp_variable *spvar= pcont->find_variable(i);
    LEX_CSTRING type= psm_type_text(thd, spvar->field_def, &share, &table);
    list[i].name= spvar->name.str;
    list[i].name_length= spvar->name.length;
    list[i].mode= spvar->mode == sp_variable::MODE_OUT ? MYSQL_PSM_PARAM_OUT :
                  spvar->mode == sp_variable::MODE_INOUT ?
                  MYSQL_PSM_PARAM_INOUT : MYSQL_PSM_PARAM_IN;
    list[i].type= type.str;
    list[i].type_length= type.length;
  }
  *count= (int) params;
  if (is_function)
  {
    LEX_CSTRING type= sp->is_table_function() ?
      LEX_CSTRING{ STRING_WITH_LEN("TABLE") } :
      psm_type_text(thd, sp->m_return_field_def, &share, &table);
    list[params]= { "", 0, MYSQL_PSM_PARAM_RETURN, type.str, type.length };
    (*count)++;
  }
  free_table_share(&share);
  return list;
}


static int psm_using_libraries(THD *thd, const sp_head *sp,
                               st_mysql_psm_using **list);

/* compile() of the language, with an error set if it failed */

static bool psm_compile(THD *thd, Psm_language *language,
                        MYSQL_PSM_ROUTINE *handle, const LEX_CSTRING &code,
                        sp_head *sp, const st_mysql_psm_param *params,
                        int count)
{
  st_mysql_psm_using *libs;
  int lib_count= psm_using_libraries(thd, sp, &libs);
  if (lib_count < 0)
    return true;
  if (!language->compile(thd, handle, code.str, code.length, params, count,
                         libs, lib_count))
    return false;
  /* A KILL can be why it failed: then its error, as for execute() */
  if (!thd->is_error() && !thd->check_killed())
    my_error(ER_CANT_INITIALIZE_UDF, MYF(0), sp->m_name.str,
             "the code after AS does not compile");
  return true;
}


static bool psm_compile(THD *thd, Psm_language *language,
                        MYSQL_PSM_ROUTINE *handle, const LEX_CSTRING &code,
                        sp_head *sp)
{
  int count;
  st_mysql_psm_param *params= psm_routine_params(thd, sp, &count);
  return !params ||
         psm_compile(thd, language, handle, code, sp, params, count);
}


/*
  The key of a handle: the code or EXTERNAL NAME, then the mode, name and
  type of each parameter, a zero byte after each part, then the libraries
  of USING. On the statement's MEM_ROOT.
*/

static bool psm_signature(THD *thd, const LEX_CSTRING &code,
                          const st_mysql_psm_param *params, int count,
                          const LEX_CSTRING &libraries, LEX_CSTRING *to)
{
  size_t length= code.length + 1 + libraries.length;
  char *key;
  for (int i= 0; i < count; i++)
    length+= params[i].name_length + params[i].type_length + 3;
  if (!(key= (char *) thd->alloc(length)))
    return true;
  to->str= key;
  to->length= length;
  memcpy(key, code.str, code.length);
  key+= code.length;
  *key++= 0;
  for (int i= 0; i < count; i++)
  {
    *key++= (char) ('0' + params[i].mode);
    memcpy(key, params[i].name, params[i].name_length);
    key+= params[i].name_length;
    *key++= 0;
    memcpy(key, params[i].type, params[i].type_length);
    key+= params[i].type_length;
    *key++= 0;
  }
  if (libraries.length)
    memcpy(key, libraries.str, libraries.length);
  return false;
}


/*
  The instruction of a routine with an external body: its last, after those
  which set the DEFAULT of a parameter.
*/

static sp_instr_external *external_instr(const sp_head *sp)
{
  sp_head *head= const_cast<sp_head *>(sp);
  uint count= head->instructions();
  return count ? dynamic_cast<sp_instr_external *>(head->get_instr(count - 1))
               : NULL;
}


/*
  The checks of CREATE for a block in an external language
  (BEGIN NOT ATOMIC LANGUAGE x ... AS ... END), before it runs.
*/

bool sp_external_block_check(THD *thd, sp_head *sp)
{
  const st_sp_chistics &chistics= sp->chistics();
  if (check_external_routine_access(thd, chistics))
    return true;
  plugin_ref plugin= lock_language(thd, &chistics.language);
  if (!plugin)
    return true;
  if (!((const st_mysql_psmlanguage *) plugin_decl(plugin)->info)->compile)
  {
    my_error(ER_SP_EXTERNAL_NO_INLINE, MYF(0), chistics.language.str);
    return true;
  }
  return false;
}


/*
  A block compiled for its statement, at PREPARE or before it runs directly;
  nothing to do if it has been. The privilege is checked again at each run.
  The handle goes with the instruction, when the statement goes: at its end,
  at DEALLOCATE PREPARE, when it is prepared again, or with the session.
*/

bool sp_external_block_compile(THD *thd, sp_head *sp)
{
  sp_instr_external *instr= external_instr(sp);
  DBUG_ASSERT(instr && instr->m_inline);
  if (!instr)
    return true;
  if (instr->m_block_handle)
    return check_external_routine_access(thd, sp->chistics());
  if (sp_external_block_check(thd, sp))
    return true;

  plugin_ref plugin= lock_language(NULL, &sp->chistics().language);
  if (!plugin)
    return true;
  Psm_language_in_process language(plugin);
  MYSQL_PSM_ROUTINE handle= NULL;
  bool fenced;
  if (psm_is_fenced(sp->chistics(), plugin, &fenced))
  {
    plugin_unlock(NULL, plugin);
    return true;
  }
  /*
    A fenced block is compiled in the session's fence process, whose handle
    it keeps as long as that process runs, see sp_instr_external::execute().
    While fenced routines are not available this fails, as a run would.
  */
  if (fenced)
  {
    Psm_language *fence;
    if (!(fence= psm_fence_language(thd, plugin)) ||
        psm_compile(thd, fence, &handle, instr->m_name, sp))
    {
      plugin_unlock(NULL, plugin);
      return true;
    }
    instr->m_block_fenced= true;
    instr->m_block_serial= psm_fence_serial(fence);
  }
  else if ((language.has_sessions() && psm_open_session(thd, plugin)) ||
           psm_compile(thd, &language, &handle, instr->m_name, sp))
  {
    plugin_unlock(NULL, plugin);
    return true;
  }
  instr->m_block_handle= handle;
  instr->m_block_plugin= plugin;
  instr->m_block_thd= thd;
  return false;
}


sp_instr_external::~sp_instr_external()
{
  if (m_block_handle)
  {
    if (m_block_fenced)
      psm_fence_release_kept(m_block_thd, m_block_plugin, m_block_serial,
                             m_block_handle);
    else
      Psm_language_in_process(m_block_plugin).release(m_block_thd,
                                                      m_block_handle);
    plugin_unlock(NULL, m_block_plugin);
  }
}


/*
  CREATE LIBRARY needs a language which has libraries. Unlike a routine it
  needs no SUPER: what runs is only what a routine with USING runs.
*/

static bool check_library_create(THD *thd, const sp_head *sp)
{
  const st_sp_chistics &chistics= sp->chistics();
  plugin_ref plugin= lock_language(thd, &chistics.language);
  if (!plugin)
    return true;
  if (!Psm_language_in_process(plugin).can_load_library())
  {
    my_error(ER_SP_EXTERNAL_NO_LIBRARIES, MYF(0), chistics.language.str);
    return true;
  }
  return false;
}


/*
  The full path of the EXTERNAL NAME of a library, which must be a file in
  psm_library_dir or below it: a name which is absolute, or which leaves the
  directory by .. or by a symbolic link, is not found there. The path given
  to the language is the one in psm_library_dir, as the name says.
*/

static bool psm_library_file(const LEX_CSTRING &name, char *path)
{
  char file[FN_REFLEN], real_dir[FN_REFLEN], real_file[FN_REFLEN];
  MY_STAT stat;
  size_t dir_length;

  strmake(file, name.str, MY_MIN(name.length, sizeof(file) - 1));
  if (!name.length || strlen(file) != name.length ||
      test_if_hard_path(file) ||
      strxnmov(path, FN_REFLEN - 1, opt_psm_library_dir, FN_DIRSEP, file,
               NullS) >= path + FN_REFLEN - 1 ||
      my_realpath(real_dir, opt_psm_library_dir, MYF(0)) ||
      my_realpath(real_file, path, MYF(0)))
    goto not_found;
  dir_length= strlen(real_dir);
  if (dir_length && real_dir[dir_length - 1] == FN_LIBCHAR)
    dir_length--;
  if (strncmp(real_file, real_dir, dir_length) ||
      real_file[dir_length] != FN_LIBCHAR ||
      !my_stat(real_file, &stat, MYF(0)) || MY_S_ISDIR(stat.st_mode))
    goto not_found;
  return false;

not_found:
  my_error(ER_SP_LIBRARY_NOT_FOUND, MYF(0), file);
  return true;
}


/*
  On a replica's applier a library which fails to load is stored all the
  same, and replication goes on: the error goes to the error log, and the
  routines which use the library fail until OPTIMIZE LIBRARY is run there.
*/

static bool psm_library_failed(THD *thd, const LEX_CSTRING &db,
                               const LEX_CSTRING &name)
{
  if (!thd->slave_thread)
    return true;
  sql_print_warning("LIBRARY %s.%s was stored, but failed to load: %s",
                    db.str, name.str,
                    thd->is_error() ? thd->get_stmt_da()->message() : "");
  thd->clear_error();
  return false;
}


/*
  The version of a library: a hash of its definition, that is, of its code
  or its EXTERNAL NAME. sp_head is a session's own, so no lock is needed.
*/

const char *sp_instr_external::version() const
{
  if (!m_version[0])
  {
    static const char kinds[]= { 'E', 'A' };
    uchar digest[32];           // SHA-256
    my_sha256_multi(digest, &kinds[m_inline], (size_t) 1,
                    m_name.str, m_name.length, NullS);
    octet2hex(m_version, digest, (sizeof(m_version) - 1) / 2);
    for (char *c= m_version; *c; c++)
      *c= my_tolower(&my_charset_latin1, *c);
  }
  return m_version;
}


/*
  The language's load_library for a library: in the server or in the
  session's fence process, as its routines would run by default. CREATE
  gives the new definition, OPTIMIZE the stored one.
*/

/*
  What a language gets of a library: path is where the full path of its
  EXTERNAL NAME is put, FN_REFLEN long
*/

static bool psm_library_of(const sp_head *sp, st_mysql_psm_library *library,
                           char *path)
{
  const sp_instr_external *instr= external_instr(sp);
  DBUG_ASSERT(instr);
  library->db= sp->m_db.str;
  library->db_length= sp->m_db.length;
  library->name= sp->m_name.str;
  library->name_length= sp->m_name.length;
  library->external= instr && !instr->m_inline;
  library->body= instr ? instr->m_name.str : "";
  library->body_length= instr ? instr->m_name.length : 0;
  library->version= instr ? instr->version() : "";
  library->version_length= strlen(library->version);
  if (library->external)
  {
    if (psm_library_file(instr->m_name, path))
      return true;
    library->body= path;
    library->body_length= strlen(path);
  }
  return false;
}


bool psm_load_library(THD *thd, enum enum_psm_library_op op,
                      const sp_head *sp)
{
  const st_sp_chistics &chistics= sp->chistics();
  st_mysql_psm_library library;
  char path[FN_REFLEN];
  plugin_ref plugin;
  bool fenced;

  if (psm_library_of(sp, &library, path))
    return psm_library_failed(thd, sp->m_db, sp->m_name);

  if (!(plugin= lock_language(thd, &chistics.language)) ||
      psm_is_fenced(chistics, plugin, &fenced))
    return psm_library_failed(thd, sp->m_db, sp->m_name);
  Psm_language_in_process in_process(plugin);
  Psm_language *language= &in_process;
  if (fenced && !(language= psm_fence_language(thd, plugin)))
    return psm_library_failed(thd, sp->m_db, sp->m_name);
  if (!language->can_load_library())
    my_error(ER_SP_EXTERNAL_NO_LIBRARIES, MYF(0), chistics.language.str);
  else if ((!fenced && in_process.has_sessions() &&
            psm_open_session(thd, plugin)) ||
           !language->load_library(thd, op, &library))
    return false;
  else if (!thd->is_error())
    my_error(ER_CANT_INITIALIZE_UDF, MYF(0), sp->m_name.str,
             "the library does not load");
  return psm_library_failed(thd, sp->m_db, sp->m_name);
}


/*
  The libraries of USING are kept in mysql.proc.libraries one on each line,
  in order, as `db`.`name` AS `alias`, with a backquote in a name doubled.
*/

static bool append_quoted(String *to, const LEX_CSTRING &name)
{
  if (to->append('`'))
    return true;
  for (size_t i= 0; i < name.length; i++)
    if ((name.str[i] == '`' && to->append('`')) || to->append(name.str[i]))
      return true;
  return to->append('`');
}


bool psm_append_using(String *to, const LEX_CSTRING &db,
                      const LEX_CSTRING &name, const LEX_CSTRING &alias)
{
  return append_quoted(to, db) || to->append('.') ||
         append_quoted(to, name) || to->append(STRING_WITH_LEN(" AS ")) ||
         append_quoted(to, alias);
}


/* A name in backquotes at p, into to; NULL if there is none */

static const char *read_quoted(THD *thd, const char *p, const char *end,
                               const char **to, size_t *to_length)
{
  char *name, *n;
  if (p >= end || *p++ != '`' || !(name= n= (char *) thd->alloc(end - p + 1)))
    return NULL;
  for (; p < end; p++)
  {
    if (*p == '`' && (p + 1 == end || p[1] != '`'))
    {
      *n= 0;
      *to= name;
      *to_length= n - name;
      return p + 1;
    }
    *n++= *p;
    if (*p == '`')
      p++;
  }
  return NULL;
}


/*
  USING as find() and compile() get it, on the statement's MEM_ROOT.
  Returns the count, -1 after an error.
*/

int psm_using_list(THD *thd, const LEX_CSTRING &libraries,
                   st_mysql_psm_using **list)
{
  const char *p= libraries.str, *end= p + libraries.length;
  int count= 0;
  *list= NULL;
  if (!libraries.length)
    return 0;
  /* An entry is at least ``.`` AS `` long */
  if (!(*list= (st_mysql_psm_using *)
        thd->alloc(sizeof(**list) * (libraries.length / 11 + 1))))
    return -1;
  while (p < end)
  {
    st_mysql_psm_using *entry= *list + count++;
    if (!(p= read_quoted(thd, p, end, &entry->db, &entry->db_length)) ||
        p >= end || *p++ != '.' ||
        !(p= read_quoted(thd, p, end, &entry->name, &entry->name_length)) ||
        end - p < 4 || memcmp(p, " AS ", 4) ||
        !(p= read_quoted(thd, p + 4, end, &entry->alias,
                         &entry->alias_length)) ||
        (p < end && *p++ != '\n'))
    {
      my_error(ER_SP_PROC_TABLE_CORRUPT, MYF(0), "libraries", 0);
      return -1;
    }
    entry->version= "";
    entry->version_length= 0;
  }
  return count;
}


/*
  A library as it is now: sp_find_routine() would give the one the session
  has from an earlier statement, though another session has replaced or
  dropped it since. No lock keeps others from that while it is read, so one
  read here counts as no newer than the cache was before, and the next
  statement reads it again if there was a change. NULL if it doesn't exist,
  with no error set; or after an error.
*/

static sp_head *psm_current_library(THD *thd,
                                    const Database_qualified_name *name)
{
  sp_head *sp;
  ulong version= sp_cache_version();
  if (sp_handler_library.sp_cache_routine(thd, name, &sp) || !sp)
    return NULL;
  if (sp->sp_cache_version() > version)
    sp->set_sp_cache_version(version);
  return sp;
}


/*
  USING for a language's find() or compile(): with the libraries' versions.
  One which doesn't exist has none. No privilege is checked: the language
  gets the library itself from psm_library(), which does.
*/

static int psm_using_libraries(THD *thd, const sp_head *sp,
                               st_mysql_psm_using **list)
{
  int count= psm_using_list(thd, sp->chistics().libraries, list);
  for (int i= 0; i < count; i++)
  {
    st_mysql_psm_using *entry= *list + i;
    LEX_CSTRING db= { entry->db, entry->db_length };
    LEX_CSTRING name= { entry->name, entry->name_length };
    Database_qualified_name qname(Lex_ident_db(db), name);
    sp_head *library= psm_current_library(thd, &qname);
    const sp_instr_external *instr= library ? external_instr(library) : NULL;
    if (thd->is_error())
      return -1;
    if (instr)
    {
      if (!(entry->version= thd->strdup(instr->version())))
        return -1;
      entry->version_length= strlen(entry->version);
    }
  }
  return count;
}


/* USING (...) of SHOW CREATE: the lines of libraries joined by ", " */

bool psm_show_using(String *buf, const LEX_CSTRING &libraries)
{
  bool quoted= false;
  if (!libraries.length)
    return false;
  if (buf->append(STRING_WITH_LEN("    USING (")))
    return true;
  for (size_t i= 0; i < libraries.length; i++)
  {
    char c= libraries.str[i];
    if (c == '`')
      quoted= !quoted;
    if (c == '\n' && !quoted ? buf->append(STRING_WITH_LEN(", "))
                             : buf->append(c))
      return true;
  }
  return buf->append(STRING_WITH_LEN(")\n"));
}


/*
  A library, which the session must be allowed to execute, and which is of
  the language desc (when it is not NULL). NULL if it doesn't exist, with
  no error set; or after an error.
*/

static sp_head *psm_find_library(THD *thd, const LEX_CSTRING &db,
                                 const LEX_CSTRING &name,
                                 const st_mysql_psmlanguage *desc)
{
  Database_qualified_name qname(Lex_ident_db(db), name);
  sp_head *sp;
  plugin_ref plugin;
  if (check_routine_access(thd, EXECUTE_ACL, &db, &name, &sp_handler_library,
                           false) ||
      !(sp= psm_current_library(thd, &qname)))
    return NULL;
  if (desc)
  {
    if (!(plugin= lock_language(thd, &sp->chistics().language)))
      return NULL;
    if ((const st_mysql_psmlanguage *) plugin_decl(plugin)->info != desc)
    {
      my_error(ER_SP_LIBRARY_OTHER_LANGUAGE, MYF(0),
               ErrConvDQName(&qname).ptr(), sp->chistics().language.str);
      return NULL;
    }
  }
  return sp;
}


/*
  At CREATE of a routine with USING: its language has libraries, and each
  library exists, is of that language, and may be used by the creator
*/

static bool psm_check_using(THD *thd, const sp_head *sp, plugin_ref plugin)
{
  const st_mysql_psmlanguage *desc=
    (const st_mysql_psmlanguage *) plugin_decl(plugin)->info;
  st_mysql_psm_using *list;
  int count;
  if (!desc->load_library)
  {
    my_error(ER_SP_EXTERNAL_NO_LIBRARIES, MYF(0),
             sp->chistics().language.str);
    return true;
  }
  if ((count= psm_using_list(thd, sp->chistics().libraries, &list)) < 0)
    return true;
  for (int i= 0; i < count; i++)
  {
    LEX_CSTRING db= { list[i].db, list[i].db_length };
    LEX_CSTRING name= { list[i].name, list[i].name_length };
    if (!psm_find_library(thd, db, name, desc))
    {
      Database_qualified_name qname(Lex_ident_db(db), name);
      if (!thd->is_error())
        my_error(ER_SP_DOES_NOT_EXIST, MYF(0), "LIBRARY",
                 ErrConvDQName(&qname).ptr());
      return true;
    }
  }
  return false;
}


extern "C" int psm_library(MYSQL_THD thd, const char *db, size_t db_length,
                           const char *name, size_t name_length,
                           struct st_mysql_psm_library *library)
{
  LEX_CSTRING db_name, library_name;
  char *path;
  sp_head *sp;
  if (!(db_name.str= thd->strmake(db, db_length)) ||
      !(library_name.str= thd->strmake(name, name_length)) ||
      !(path= (char *) thd->alloc(FN_REFLEN)))
    return -1;
  db_name.length= db_length;
  library_name.length= name_length;
  if (!(sp= psm_find_library(thd, db_name, library_name, psm_library_caller)))
    return thd->is_error() ? -1 : 1;
  return psm_library_of(sp, library, path) ? -1 : 0;
}


/*
  The language forgets the library, in the server or in the session's fence
  process: an error is set if it doesn't
*/

static void psm_forget_library(THD *thd, plugin_ref plugin, bool fenced,
                               const st_mysql_psm_library *library)
{
  Psm_language_in_process in_process(plugin);
  Psm_language *language= &in_process;
  if ((!fenced || (language= psm_fence_language(thd, plugin))) &&
      language->can_load_library() &&
      (fenced || !in_process.has_sessions() ||
       !psm_open_session(thd, plugin)) &&
      language->load_library(thd, PSM_LIBRARY_DROP, library) &&
      !thd->is_error())
    my_error(ER_CANT_INITIALIZE_UDF, MYF(0), library->name,
             "the library is not forgotten");
}


/* Keeps the message of the first error, of which the statement has none */

class Psm_first_error: public Internal_error_handler
{
  char m_message[MYSQL_ERRMSG_SIZE];
  bool m_set;
public:
  Psm_first_error() :m_set(false) { m_message[0]= 0; }
  bool handle_condition(THD *, uint, const char *,
                        Sql_condition::enum_warning_level *level,
                        const char *msg, Sql_condition **) override
  {
    if (*level != Sql_condition::WARN_LEVEL_ERROR)
      return false;
    if (!m_set)
      strmake_buf(m_message, msg);
    return m_set= true;
  }
  bool is_set() const { return m_set; }
  const char *message() const { return m_message; }
};


/*
  With two cache directories a library is loaded for one place, the server
  or fence processes. After it has changed or is dropped the other forgets
  what it has of it: a copy whose version is that of the definition may
  still be of a file which has changed, and import() of JavaScript can't ask
  for the version. An error is only a warning, as the library is stored.
*/

static void psm_forget_elsewhere(THD *thd, plugin_ref plugin, bool fenced,
                                 const st_mysql_psm_library *library)
{
  ulong fence= ((const st_mysql_psmlanguage *) plugin_decl(plugin)->info)->
                 psm_flags & PSM_FLAGS_FENCE_MASK;
  if (!psm_two_caches || thd->is_error() ||
      (fenced ? (fence & PSM_FLAGS_FENCE_REQUIRED) ||
                psm_is_denied_language(plugin) :
                !fence || !psm_fence_available()))
    return;
  /*
    Nothing was loaded in the server yet: a language which only runs fenced,
    as a JVM, is not started in it for this
  */
  if (fenced && access(opt_psm_cache_dir, F_OK) && errno == ENOENT)
    return;
  Psm_first_error error;
  thd->push_internal_handler(&error);
  psm_forget_library(thd, plugin, !fenced, library);
  thd->pop_internal_handler();
  /* What no fmp runs has nothing there */
  if (error.is_set() && (fenced || !psm_fence_refused(plugin)))
  {
    const char *dir= fenced ? opt_psm_cache_dir : psm_fence_cache_dir();
    push_warning_printf(thd, Sql_condition::WARN_LEVEL_WARN,
                        ER_UNKNOWN_ERROR,
                        "%s may still have an old copy of LIBRARY %s.%s: %s",
                        *dir ? dir : "The fmp's --cache-dir", library->db,
                        library->name, error.message());
  }
}


/* After CREATE or OPTIMIZE LIBRARY, when psm_load_library() has loaded it */

void psm_library_changed(THD *thd, const sp_head *sp)
{
  const st_sp_chistics &chistics= sp->chistics();
  st_mysql_psm_library library;
  char path[FN_REFLEN];
  plugin_ref plugin;
  bool fenced;

  if (!psm_two_caches || thd->is_error())
    return;
  if (!psm_library_of(sp, &library, path) &&
      (plugin= lock_language(thd, &chistics.language)) &&
      !psm_is_fenced(chistics, plugin, &fenced))
    psm_forget_elsewhere(thd, plugin, fenced, &library);
  thd->clear_error();
}


/*
  After a library was dropped, by DROP LIBRARY or DROP DATABASE: its
  language forgets it. The library is gone whatever the language says, so
  an error of the language is only a warning, and a language which is not
  installed has nothing to forget.
*/

void psm_drop_library(THD *thd, const LEX_CSTRING &db,
                      const LEX_CSTRING &name, const LEX_CSTRING &language)
{
  st_mysql_psm_library library;
  plugin_ref plugin;
  bool fenced;
  st_sp_chistics chistics;

  if (thd->is_error())                  // not to lose it, see below
    return;
  chistics.init();
  chistics.language= language;
  library.db= db.str;
  library.db_length= db.length;
  library.name= name.str;
  library.name_length= name.length;
  library.external= 0;
  library.body= NULL;
  library.body_length= 0;
  library.version= "";
  library.version_length= 0;

  if (!(plugin= lock_language(thd, &language)))
  {
    thd->clear_error();
    return;
  }
  bool known= !psm_is_fenced(chistics, plugin, &fenced);
  if (known)
    psm_forget_library(thd, plugin, fenced, &library);
  if (thd->is_error())
  {
    push_warning(thd, Sql_condition::WARN_LEVEL_WARN,
                 thd->get_stmt_da()->sql_errno(),
                 thd->get_stmt_da()->message());
    thd->clear_error();
  }
  if (known)
    psm_forget_elsewhere(thd, plugin, fenced, &library);
}

/*
  The rows of OPTIMIZE LIBRARY, as mysql_admin_table() sends those of
  OPTIMIZE TABLE: what the language said (its notes, warnings or error),
  then the status
*/

static bool send_optimize_library_rows(THD *thd, const char *library)
{
  Protocol *protocol= thd->protocol;
  static const LEX_CSTRING op= { STRING_WITH_LEN("optimize") };
  bool failed= thd->is_error();
  Diagnostics_area::Sql_condition_iterator it=
    thd->get_stmt_da()->sql_conditions();
  const Sql_condition *err;
  while ((err= it++))
  {
    const char *msg= err->get_message_text();
    protocol->prepare_for_resend();
    protocol->store(library, strlen(library), system_charset_info);
    protocol->store(&op, system_charset_info);
    protocol->store(warning_level_names[err->get_level()].str,
                    warning_level_names[err->get_level()].length,
                    system_charset_info);
    protocol->store(msg, strlen(msg), system_charset_info);
    if (protocol->write())
      return true;
  }
  thd->clear_error();
  thd->get_stmt_da()->clear_warning_info(thd->query_id);
  protocol->prepare_for_resend();
  protocol->store(library, strlen(library), system_charset_info);
  protocol->store(&op, system_charset_info);
  protocol->store(STRING_WITH_LEN("status"), system_charset_info);
  if (failed)
    protocol->store(STRING_WITH_LEN("Operation failed"), system_charset_info);
  else
    protocol->store(STRING_WITH_LEN("OK"), system_charset_info);
  return protocol->write();
}


bool Sql_cmd_optimize_library::execute(THD *thd)
{
  List<Item> field_list;
  MEM_ROOT *mem_root= thd->mem_root;
  DBUG_ENTER("Sql_cmd_optimize_library::execute");

  /* As for OPTIMIZE TABLE, every name is checked before any is done */
  for (sp_name &name : m_names)
    if (check_routine_access(thd, ALTER_PROC_ACL, &name.m_db, &name.m_name,
                             &sp_handler_library, false))
      DBUG_RETURN(true);

  field_list.push_back(new (mem_root)
                       Item_empty_string(thd, "Library", NAME_CHAR_LEN * 2),
                       mem_root);
  field_list.push_back(new (mem_root)
                       Item_empty_string(thd, "Op", 10), mem_root);
  field_list.push_back(new (mem_root)
                       Item_empty_string(thd, "Msg_type", 10), mem_root);
  field_list.push_back(new (mem_root)
                       Item_empty_string(thd, "Msg_text",
                                         SQL_ADMIN_MSG_TEXT_SIZE),
                       mem_root);
  if (thd->protocol->send_result_set_metadata(&field_list,
                                              Protocol::SEND_NUM_ROWS |
                                              Protocol::SEND_EOF))
    DBUG_RETURN(true);

  /* Those of an earlier statement, which a row must not show */
  thd->get_stmt_da()->opt_clear_warning_info(thd->query_id);
  for (sp_name &name : m_names)
  {
    char library[NAME_LEN * 2 + 2];
    sp_head *sp;
    strxnmov(library, sizeof(library) - 1, name.m_db.str, ".",
             name.m_name.str, NullS);
    if ((sp= psm_current_library(thd, &name)))
    {
      if (!psm_load_library(thd, PSM_LIBRARY_OPTIMIZE, sp))
        psm_library_changed(thd, sp);
    }
    else if (!thd->is_error())
      my_error(ER_SP_DOES_NOT_EXIST, MYF(0), "LIBRARY",
               ErrConvDQName(&name).ptr());
    if (send_optimize_library_rows(thd, library))
      DBUG_RETURN(true);
  }

  if (!thd->lex->no_write_to_binlog &&
      write_bin_log(thd, true, thd->query(), thd->query_length()))
    DBUG_RETURN(true);
  my_eof(thd);
  DBUG_RETURN(false);
}


bool check_external_routine_create(THD *thd, const sp_head *sp)
{
  const st_sp_chistics &chistics= sp->chistics();

  if (!chistics.is_external())
  {
    if (chistics.libraries.length)
    {
      my_error(ER_WRONG_USAGE, MYF(0), "USING", "LANGUAGE SQL");
      return true;
    }
    /* Not in the parser: information_schema uses a body of its own */
    if (!sp->is_table_function())
      return false;
    my_error(ER_WRONG_USAGE, MYF(0), "RETURNS TABLE", "an SQL routine body");
    return true;
  }
  if (sp->m_handler->type() == SP_TYPE_LIBRARY)
    return check_library_create(thd, sp);
  if (check_external_routine_access(thd, chistics) ||
      check_external_routine_flags(sp, chistics.daccess))
    return true;
  plugin_ref plugin= lock_language(thd, &chistics.language);
  if (!plugin)
    return true;
  Psm_language_in_process language(plugin);
  bool fenced= false;
  /* Created all the same, for a dump or a replica: its call is an error */
  bool denied= psm_is_denied(chistics, plugin);
  if ((!denied && psm_is_fenced(chistics, plugin, &fenced)) ||
      (chistics.libraries.length && psm_check_using(thd, sp, plugin)))
    return true;
  if (denied)
    push_warning_printf(thd, Sql_condition::WARN_LEVEL_WARN,
                        ER_OPTION_PREVENTS_STATEMENT,
                        "The routine can't be called: LANGUAGE %s may not run "
                        "in the server (--psm-deny-not-fenced)",
                        chistics.language.str);
  const sp_instr_external *instr= external_instr(sp);
  if (!instr || !instr->m_inline)
    return false;
  if (!language.can_compile())
  {
    my_error(ER_SP_EXTERNAL_NO_INLINE, MYF(0), chistics.language.str);
    return true;
  }
  if (denied)                           // not to compile it in the server
    return false;
  /*
    Fenced code is compiled in the session's fence process to check it,
    never in the server. While fenced routines are not available it isn't
    checked, so that CREATE works, as from a dump or on a replica, and the
    call fails; unless the language only runs fenced, which has no code
    there to run.
  */
  if (fenced)
  {
    MYSQL_PSM_ROUTINE handle= NULL;
    Psm_language *fence;
    if (!psm_fence_available())
    {
      if (!(((const st_mysql_psmlanguage *) plugin_decl(plugin)->info)->
              psm_flags & PSM_FLAGS_FENCE_REQUIRED))
        return false;
      my_error(ER_OPTION_PREVENTS_STATEMENT, MYF(0), "--skip-psm-fence");
      return true;
    }
    if (!(fence= psm_fence_language(thd, plugin)) ||
        psm_compile(thd, fence, &handle, instr->m_name,
                    const_cast<sp_head *>(sp)))
      return true;
    fence->release(thd, handle);
    return false;
  }
  /* A compile error fails the CREATE */
  MYSQL_PSM_ROUTINE handle= NULL;
  if ((language.has_sessions() && psm_open_session(thd, plugin)) ||
      psm_compile(thd, &language, &handle, instr->m_name,
                  const_cast<sp_head *>(sp)))
    return true;
  language.release(thd, handle);
  return false;
}


class Psm_connection;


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
  List<Spvar_definition> *m_table;      // the columns of RETURNS TABLE
  uint m_described_columns;             // with row_field()
  uint *m_column_order;         // of the values, NULL if it is the declared one
  Virtual_tmp_table *m_row;
  List<Item> m_row_items;
  uint m_next_column;
  String *m_strings;            // for val_string()

  Psm_context *m_caller;        // an external routine whose SQL called this
  bool m_read_only;             // READS SQL DATA, here or in a caller
  Psm_connection *m_connections;
  bool m_db_saved;
public:
  bool m_in_command;            // The server runs a command for the routine
private:
  char m_db_buffer[SAFE_NAME_LEN + 1];
  LEX_STRING m_db;              // current database before the first connection
  const st_mysql_psmlanguage *m_descriptor;

  static const st_mysql_psmcallbacks callbacks;

  static Psm_context *get(MYSQL_PSM_CONTEXT context)
  { return static_cast<Psm_context*>(context); }

public:
  Psm_context(THD *thd_arg, const sp_instr_external *instr,
              select_result *result)
   :m_instr(instr), m_spcont(thd_arg->spcont), m_result(result),
    m_result_sets(instr->m_result_sets), m_state(NO_RESULT_SET),
    m_table(NULL), m_described_columns(0), m_column_order(NULL),
    m_row(NULL), m_next_column(0), m_strings(NULL),
    m_caller(thd_arg->psm_call), m_connections(NULL), m_db_saved(false),
    m_in_command(false),
    m_descriptor(NULL)
  {
    cb= &callbacks;
    thd= thd_arg;
    arg_count= m_spcont->argument_count();
    if (m_spcont->m_sp->is_table_function())
      m_table= m_spcont->m_sp->m_return_field_def.row_field_definitions();
    is_function= m_spcont->m_sp->m_handler->type() == SP_TYPE_FUNCTION &&
                 !m_table;
    no_sql= m_spcont->m_sp->daccess() == SP_NO_SQL || m_table;
    latin1= &my_charset_latin1;
    utf8mb4= &my_charset_utf8mb4_general_ci;
    binary= &my_charset_bin;
    routine_name= m_spcont->m_sp->m_qname.str ?
                  m_spcont->m_sp->m_qname.str : "";
    connection_id= thd->thread_id;
    m_read_only= m_spcont->m_sp->daccess() == SP_READS_SQL_DATA ||
                 (m_caller && m_caller->m_read_only);
    thd->psm_call= this;
  }
  ~Psm_context()
  {
    close_connections();
    thd->psm_call= m_caller;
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

  /* SQL of the routine. See plugin_psm.h for the results */
  int open_connection(ulonglong client_flags, uint collation,
                      MYSQL_PSM_SQL *sql);
  static Psm_connection **find_connection(THD *thd, MYSQL_PSM_SQL sql);
  void save_db();
  void close_connections();
  bool is_read_only() const { return m_read_only; }
  bool may_run_sql() const { return !no_sql; }
  void set_descriptor(const st_mysql_psmlanguage *descriptor)
  { m_descriptor= descriptor; }
  void sql_hook(enum_mysql_psm_sql_event event) const
  {
    if (m_descriptor && m_descriptor->sql_hook)
      m_descriptor->sql_hook(thd, event);
  }
  /* The statement comes from the code of this routine, not from deeper */
  bool is_direct() const { return thd->spcont == m_spcont; }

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
  bool start_table();
  bool add_table_column(const char *title);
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

  static int sql_open(MYSQL_PSM_CONTEXT context,
                      unsigned long long client_flags,
                      unsigned int collation, MYSQL_PSM_SQL *sql)
  { return psm_sql_open(context->thd, client_flags, collation, sql); }
  static int sql_command(MYSQL_PSM_CONTEXT context, MYSQL_PSM_SQL sql,
                         const unsigned char *packet, size_t length,
                         const unsigned char **reply, size_t *reply_length)
  {
    return psm_sql_command(context->thd, sql, packet, length, reply,
                           reply_length);
  }
  static void sql_close(MYSQL_PSM_CONTEXT context, MYSQL_PSM_SQL sql)
  { psm_sql_close(context->thd, sql); }

  static int set_error(MYSQL_PSM_CONTEXT context, unsigned int errnum,
                       const char *sqlstate, const char *message)
  {
    context->thd->raise_condition(errnum, sqlstate,
                                  Sql_condition::WARN_LEVEL_ERROR, message);
    return 0;
  }
  static int time_to_seconds(MYSQL_PSM_CONTEXT context,
                             const MYSQL_TIME *ltime, long long *seconds,
                             unsigned long *microseconds);
  static int seconds_to_time(MYSQL_PSM_CONTEXT context, long long seconds,
                             unsigned long microseconds, MYSQL_TIME *ltime);
  static unsigned int session_status(MYSQL_PSM_CONTEXT context)
  { return context->thd->server_status & ~SERVER_STATUS_CLEAR_SET; }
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
  Psm_context::row_send_eof,
  Psm_context::sql_open,
  Psm_context::sql_command,
  Psm_context::sql_close,
  Psm_context::set_error,
  Psm_context::time_to_seconds,
  Psm_context::seconds_to_time,
  Psm_context::session_status
};


/*
  The offset of the session's time zone from UTC, in seconds, at an instant
  clamped into the range of TIMESTAMP: Time_zone converts only inside it, so
  outside it the offset at the nearest end is used.
*/
static long long psm_zone_offset(const Time_zone *tz, long long seconds)
{
  my_time_t at= (my_time_t) MY_MIN(MY_MAX(seconds, 0LL),
                                   (long long) TIMESTAMP_MAX_VALUE);
  MYSQL_TIME local;
  tz->gmt_sec_to_TIME(&local, at);
  long long local_seconds=
    (calc_daynr(local.year, local.month, local.day) -
     calc_daynr(1970, 1, 1)) * 86400LL +
    local.hour * 3600LL + local.minute * 60LL + local.second;
  return local_seconds - (long long) at;
}


int Psm_context::time_to_seconds(MYSQL_PSM_CONTEXT context,
                                 const MYSQL_TIME *ltime, long long *seconds,
                                 unsigned long *microseconds)
{
  const Time_zone *tz= context->thd->variables.time_zone;
  if (ltime->time_type != MYSQL_TIMESTAMP_DATETIME &&
      ltime->time_type != MYSQL_TIMESTAMP_DATE)
    return 1;
  if (!ltime->month || !ltime->day || check_datetime_range(ltime) ||
      ltime->neg)
    return 1;
  long long local_seconds=
    (calc_daynr(ltime->year, ltime->month, ltime->day) -
     calc_daynr(1970, 1, 1)) * 86400LL +
    ltime->hour * 3600LL + ltime->minute * 60LL + ltime->second;
  uint error= 0;
  my_time_t t= validate_timestamp_range(ltime) ?
    tz->TIME_to_gmt_sec(ltime, &error) : 0;
  if (t && !error)
    *seconds= (long long) t;
  else
    *seconds= local_seconds - psm_zone_offset(tz, local_seconds);
  *microseconds= ltime->second_part;
  return 0;
}


int Psm_context::seconds_to_time(MYSQL_PSM_CONTEXT context, long long seconds,
                                 unsigned long microseconds,
                                 MYSQL_TIME *ltime)
{
  const Time_zone *tz= context->thd->variables.time_zone;
  if (seconds >= 0 && seconds <= (long long) TIMESTAMP_MAX_VALUE)
    tz->gmt_sec_to_TIME(ltime, (my_time_t) seconds);
  else
  {
    long long local= seconds + psm_zone_offset(tz, seconds);
    long long days= local >= 0 ? local / 86400 : -((-local + 86399) / 86400);
    long long rest= local - days * 86400;
    uint year, month, day;
    long daynr= (long) (days + calc_daynr(1970, 1, 1));
    if (daynr <= 0)
      return 1;
    get_date_from_daynr(daynr, &year, &month, &day);
    bzero(ltime, sizeof(*ltime));
    ltime->year= year;
    ltime->month= month;
    ltime->day= day;
    ltime->hour= (uint) (rest / 3600);
    ltime->minute= (uint) (rest / 60 % 60);
    ltime->second= (uint) (rest % 60);
    ltime->time_type= MYSQL_TIMESTAMP_DATETIME;
    if (check_datetime_range(ltime))
      return 1;
  }
  ltime->second_part= microseconds;
  return 0;
}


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
    {
      uint column= m_next_column++;
      return m_row->field[m_column_order ? m_column_order[column] : column];
    }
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
  if (m_table)
    return (m_state == NO_RESULT_SET && start_table()) ||
           add_table_column(title);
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

  bool is_unsigned= field_type & MYSQL_PSM_UNSIGNED;
  bool is_json= field_type & MYSQL_PSM_JSON;
  field_type&= ~(MYSQL_PSM_UNSIGNED | MYSQL_PSM_JSON);
  switch (field_type) {
  case MYSQL_TYPE_STRING:
  case MYSQL_TYPE_VAR_STRING:
  case MYSQL_TYPE_VARCHAR:
  case MYSQL_TYPE_ENUM:
  case MYSQL_TYPE_SET:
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
  case MYSQL_TYPE_YEAR:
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
  case MYSQL_TYPE_BIT:
    def->set_handler(&type_handler_bit);
    def->length= size ? MY_MIN(size, 64) : 1;
    break;
  default:
    return misuse("unsupported type of column");
  }
  if (is_json)
  {
    /* JSON is a text of utf8mb4, as a declared JSON column is */
    if (def->type_handler()->result_type() != STRING_RESULT ||
        def->type_handler()->cmp_type() != STRING_RESULT ||
        field_type == MYSQL_TYPE_ENUM || field_type == MYSQL_TYPE_SET)
      return misuse("unsupported type of column");
    def->charset= &my_charset_utf8mb4_bin;
    def->set_handler(&type_handler_long_blob);
    def->length= 0;
  }
  if (is_unsigned)
  {
    if (def->type_handler()->cmp_type() != INT_RESULT &&
        def->type_handler()->cmp_type() != REAL_RESULT &&
        def->type_handler()->cmp_type() != DECIMAL_RESULT)
      return misuse("unsupported type of column");
    def->flags|= UNSIGNED_FLAG;
    def->set_handler(def->type_handler()->type_handler_unsigned());
  }

  if (def->check(thd))
    return true;
  /*
    A JSON column is checked as a LONGTEXT: check() of JSON would give it the
    JSON_VALID() check of a table's column, which names it
  */
  if (is_json)
    def->set_handler(&type_handler_long_blob_json);
  if (def->sp_prepare_create_field(thd, thd->mem_root) ||
      m_columns.push_back(def, thd->mem_root))
    return true;
  m_state= COLUMNS;
  return false;
}


/*
  The result set of a table function. The columns are known, so the routine
  can leave out row_field(). Their types are ignored.
*/

bool Psm_context::start_table()
{
  DBUG_ASSERT(m_state == NO_RESULT_SET);
  if (!m_result_sets)
    return misuse("more than one result set for a table");
  m_described_columns= 0;
  if (!(m_column_order= thd->alloc<uint>(m_table->elements)))
    return true;
  m_state= COLUMNS;
  return false;
}


/*
  Rows which were made from a hash or a struct have names, but no order which
  the routine has chosen. So if the titles are the names of the columns then
  they tell where the values go.
*/

bool Psm_context::add_table_column(const char *title)
{
  const LEX_CSTRING name= { title, strlen(title) };
  uint place= m_described_columns++, column= 0;

  if (!m_column_order)
    return false;
  if (place < m_table->elements)
  {
    List_iterator_fast<Spvar_definition> it(*m_table);
    const Spvar_definition *def;
    while ((def= it++) && !def->field_name.streq(name))
      column++;
    for (uint i= 0; def && i < place; i++)
    {
      if (m_column_order[i] == column)
        def= NULL;
    }
    if (def)
    {
      m_column_order[place]= column;
      return false;
    }
  }
  m_column_order= NULL;
  return false;
}


bool Psm_context::send_columns()
{
  DBUG_ASSERT(m_state == COLUMNS);
  if (m_table && m_described_columns &&
      m_described_columns != m_table->elements)
    return misuse("wrong number of columns for the table");
  if (!m_described_columns)
    m_column_order= NULL;
  if (!(m_row= create_virtual_tmp_table(thd, m_table ? *m_table : m_columns)))
    return true;
  for (Field **field= m_row->field; *field; field++)
  {
    Item *item= new (thd->mem_root) Item_field(thd, *field);
    if (!item || m_row_items.push_back(item, thd->mem_root))
      return true;
  }
  if (!m_table &&
      m_result->send_result_set_metadata(m_row_items,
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
  if (m_table && m_state == NO_RESULT_SET && start_table())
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
  if (m_table && m_state == NO_RESULT_SET && start_table())
    return true;
  if (m_state != COLUMNS && m_state != ROWS)
    return misuse("row_send_eof() without columns or in a row");
  if (m_state == COLUMNS && send_columns())
    return true;
  if (m_result->send_eof())
    return true;

  if (!m_table)
  {
    /* As after a statement of an SQL routine */
    thd->update_server_status();
    thd->protocol->end_statement();
    thd->get_stmt_da()->reset_diagnostics_area();
  }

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

  if (!m_table && (m_state == ROWS || m_state == IN_ROW))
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
  LEX_CSTRING language, name;   // name: see psm_find_routine()
  LEX_CSTRING signature;        // the code, then the parameters
  Psm_routine *owner;           // whose handle this is, NULL for its own
  bool is_inline;
  bool fenced;                  // run in a fence process, see psm_is_fenced()
  /* Fenced: the process whose handle it is, see psm_fence_serial() */
  ulonglong serial;
  /* in_process, or the session's fenced language, see psm_fence.h */
  Psm_language *impl;
  Psm_language_in_process in_process;
};


static bool same_text(const LEX_CSTRING &a, const LEX_CSTRING &b)
{
  return a.length == b.length && !memcmp(a.str, b.str, a.length);
}


/*
  A fenced routine whose session's process was replaced, by a crash or a
  KILL, during the statement which keeps it: the routine is found, or
  compiled, again in the new process. A handle of the old one must not be
  used there, where it may be another routine's. One which shares the
  handle of another (owner) has the same code, and takes that one's new
  handle.
*/
static bool psm_find_again(THD *thd, Psm_routine *routine,
                           const LEX_CSTRING &code, sp_head *sp,
                           const st_mysql_psm_param *params, int count)
{
  Psm_routine *owner= routine->owner ? routine->owner : routine;
  if (psm_fence_serial(owner->impl) != owner->serial)
  {
    /* The session's language, with a new process if it has none */
    Psm_language *impl= psm_fence_language(thd, owner->plugin);
    if (!impl)
      return true;
    owner->impl= impl;
    owner->handle= NULL;
    st_mysql_psm_using *libs;
    int lib_count;
    if (owner->is_inline ?
        psm_compile(thd, owner->impl, &owner->handle, code, sp, params,
                    count) :
        ((lib_count= psm_using_libraries(thd, sp, &libs)) < 0 ||
         owner->impl->find(thd, &owner->handle, code.str, code.length,
                           params, count, libs, lib_count)))
      return true;
    owner->serial= psm_fence_serial(owner->impl);
  }
  routine->impl= owner->impl;
  routine->handle= owner->handle;
  routine->serial= owner->serial;
  return false;
}


/*
  Returns NULL after an error, which is not always set.
  sp is the routine. code is its EXTERNAL NAME, or, for a routine with code
  after AS (is_inline), the code, which is compiled.

  A handle is for a signature: the code or EXTERNAL NAME with the
  parameters find() and compile() get, their modes, names and types and
  the type of the result. Routines with the same signature share a handle,
  and two with the same EXTERNAL NAME or code but other parameters each
  have their own. Making the parameter list takes time, so a routine is
  found again by its db.name and whole definition, and the signature is
  made at its first call in the statement only.
*/

static Psm_routine *psm_find_routine(THD *thd, const LEX_CSTRING &language,
                                     const LEX_CSTRING &code, sp_head *sp,
                                     bool is_inline)
{
  Psm_routine *routine;
  char *language_copy, *name_copy, *signature_copy, *key;
  LEX_CSTRING name, signature;
  const st_mysql_psm_param *params;
  int count;
  DBUG_ENTER("psm_find_routine");

  name.length= sp->m_db.length + sp->m_name.length + sp->m_defstr.length + 2;
  if (!(key= (char *) thd->alloc(name.length)))
    DBUG_RETURN(NULL);
  name.str= key;
  key= strnmov(key, sp->m_db.str, sp->m_db.length);
  *key++= '.';
  key= strnmov(key, sp->m_name.str, sp->m_name.length);
  *key++= 0;
  memcpy(key, sp->m_defstr.str, sp->m_defstr.length);

  Psm_routine *stale= NULL;
  for (routine= thd->psm_routines; routine; routine= routine->next)
  {
    if (routine->is_inline == is_inline &&
        same_text(routine->name, name) &&
        same_text(routine->language, language))
    {
      thd->psm_call->set_descriptor(routine->impl->sql_hook_descriptor());
      if (!routine->fenced ||
          psm_fence_serial(routine->impl) == routine->serial)
        DBUG_RETURN(routine);
      /* Its handle went with the process which gave it */
      stale= routine;
      break;
    }
  }

  if (stale)
  {
    if (!(params= psm_routine_params(thd, sp, &count)) ||
        psm_find_again(thd, stale, code, sp, params, count))
      DBUG_RETURN(NULL);
    DBUG_RETURN(stale);
  }

  /* The statement's MEM_ROOT can be that of a call, which ends earlier */
  if (!(params= psm_routine_params(thd, sp, &count)) ||
      psm_signature(thd, code, params, count, sp->chistics().libraries,
                    &signature) ||
      !my_multi_malloc(PSI_INSTRUMENT_ME, MYF(MY_WME | MY_THREAD_SPECIFIC),
                       &routine, sizeof(*routine),
                       &language_copy, language.length + 1,
                       &name_copy, name.length + 1,
                       &signature_copy, signature.length, NullS))
    DBUG_RETURN(NULL);
  memcpy(signature_copy, signature.str, signature.length);
  routine->signature= { signature_copy, signature.length };
  memcpy(language_copy, language.str, language.length);
  language_copy[language.length]= 0;
  memcpy(name_copy, name.str, name.length);
  name_copy[name.length]= 0;
  routine->language= { language_copy, language.length };
  routine->name= { name_copy, name.length };
  routine->handle= NULL;
  routine->owner= NULL;
  routine->serial= 0;
  routine->is_inline= is_inline;

  if (!(routine->plugin= lock_language(NULL, &language)))
    goto err;
  if (psm_is_fenced(sp->chistics(), routine->plugin, &routine->fenced))
    goto err_unlock;
  if (routine->fenced)
  {
    if (!(routine->impl= psm_fence_language(thd, routine->plugin)))
      goto err_unlock;
  }
  else
  {
    routine->impl= new (&routine->in_process)
                       Psm_language_in_process(routine->plugin);
    if (routine->impl->has_sessions() &&
        psm_open_session(thd, routine->plugin))
    {
      my_error(ER_PLUGIN_IS_NOT_LOADED, MYF(0), language.str);
      goto err_unlock;
    }
  }
  thd->psm_call->set_descriptor(routine->impl->sql_hook_descriptor());
  {
    for (Psm_routine *other= thd->psm_routines; other; other= other->next)
    {
      if (!other->owner && other->is_inline == is_inline &&
          other->fenced == routine->fenced &&
          same_text(other->signature, routine->signature) &&
          same_text(other->language, language))
      {
        routine->owner= other;
        routine->handle= other->handle;
        routine->serial= other->serial;
        break;
      }
    }
    st_mysql_psm_using *libs;
    int lib_count;
    if (!routine->owner &&
        (is_inline ? psm_compile(thd, routine->impl,
                                 &routine->handle, code, sp, params, count)
                   : ((lib_count= psm_using_libraries(thd, sp, &libs)) < 0 ||
                      routine->impl->find(thd, &routine->handle,
                                          code.str, code.length,
                                          params, count, libs, lib_count))))
      goto err_unlock;
    if (!routine->owner)
      routine->serial= routine->fenced ? psm_fence_serial(routine->impl) : 0;
  }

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
    if (!routine->owner)
      routine->impl->release(thd, routine->handle);
    plugin_unlock(NULL, routine->plugin);
    my_free(routine);
  }
  DBUG_VOID_RETURN;
}


/* Called when the session ends, or is reset for another user */

void psm_close_sessions(THD *thd)
{
  DBUG_ENTER("psm_close_sessions");
  /*
    No statement is there to have an error, as when a fence process ended
    before its session: the last one has its status already
  */
  Dummy_error_handler no_errors;
  thd->push_internal_handler(&no_errors);
  psm_release_routines(thd);
  psm_fence_close_sessions(thd);
  while (Psm_session *session= thd->psm_sessions)
  {
    thd->psm_sessions= session->next;
    ((const st_mysql_psmlanguage *)
     plugin_decl(session->plugin)->info)->close_session(thd);
    plugin_unlock(NULL, session->plugin);
    my_free(session);
  }
  thd->pop_internal_handler();
  DBUG_VOID_RETURN;
}


/*
  SQL from the code of a routine, in the session which runs it.

  A connection is made of command packets and reply packets, as with a client.
  A command runs like one statement of an SQL routine, see
  sp_head::execute(). But its result and its errors go only to the routine: it
  has its own diagnostics area, and a NET which writes to memory.
*/

/* The packets which a client would get */

struct Psm_reply
{
  uchar *data= NULL;
  size_t length= 0, size= 0;
  bool failed= false;

  Psm_reply() = default;
  Psm_reply(const Psm_reply &) = delete;
  void operator=(const Psm_reply &) = delete;
  ~Psm_reply() { clear(); }

  void clear()
  {
    my_free(data);
    data= NULL;
    length= size= 0;
  }
  void take(Psm_reply *other)
  {
    clear();
    data= other->data;
    length= other->length;
    size= other->size;
    other->data= NULL;
    other->length= other->size= 0;
  }
  bool append(const uchar *from, size_t n)
  {
    if (n > size - length)
    {
      size_t new_size= MY_MAX(size * 2, MY_ALIGN(length + n, 1024));
      uchar *new_data= (uchar *) my_realloc(PSI_INSTRUMENT_ME, data, new_size,
                                            MYF(MY_ALLOW_ZERO_PTR |
                                                MY_THREAD_SPECIFIC));
      if (!new_data)
        return failed= true;
      data= new_data;
      size= new_size;
    }
    memcpy(data + length, from, n);
    length+= n;
    return false;
  }
};


/* The network of a connection. There is nothing to wait for or to close */

struct Psm_vio
{
  Vio vio;                      // the first member, see write()
  Psm_reply reply;

  static size_t write(Vio *vio, const uchar *data, size_t length)
  {
    return ((Psm_vio *) vio)->reply.append(data, length) ? (size_t) -1
                                                         : length;
  }

  Psm_vio()
  {
    bzero((char *) &vio, sizeof(vio));
    vio.mysql_socket= MYSQL_INVALID_SOCKET;
    vio.type= VIO_TYPE_SOCKET;
    vio.localhost= TRUE;
    vio.desc= "external routine";
    vio.write= write;
    vio.read= [](Vio *, uchar *, size_t) -> size_t { return (size_t) -1; };
    vio.viodelete= [](Vio *) {};
    vio.vioerrno= [](Vio *) { return 0; };
    vio.timeout= [](Vio *, uint, my_bool) { return 0; };
    vio.vioblocking= [](Vio *, my_bool, my_bool *old) { *old= TRUE; return 0; };
    vio.is_blocking= [](Vio *) -> my_bool { return TRUE; };
    vio.viokeepalive= [](Vio *, my_bool) { return 0; };
    vio.fastsend= [](Vio *) { return 0; };
    vio.should_retry= [](Vio *) -> my_bool { return FALSE; };
    vio.was_timeout= [](Vio *) -> my_bool { return FALSE; };
    vio.vioclose= [](Vio *) { return 0; };
    vio.is_connected= [](Vio *) -> my_bool { return TRUE; };
    vio.shutdown= [](Vio *, int) { return 0; };
    vio.has_data= [](Vio *) -> my_bool { return FALSE; };
  }
};


/* A statement which the routine has prepared */

struct Psm_statement
{
  Psm_statement *next;
  ulong id;
  bool in_use;                  // it is running, and called another routine
  bool closed;                  // ... which has closed it
};


class Psm_connection
{
  friend class Psm_command;

  ulonglong m_client_flags;
  CHARSET_INFO *m_client_cs, *m_connection_cs, *m_results_cs;
  Psm_statement *m_statements;
  Psm_reply m_reply;            // to the last command
  Diagnostics_area m_da;        // and its warnings
  uint m_running;               // commands can be nested

  static std::atomic<MYSQL_PSM_SQL> last_id;

public:
  Psm_connection *next;
  const MYSQL_PSM_SQL id;
  bool closed;                  // by the routine, while a command runs

  Psm_connection(ulonglong client_flags, CHARSET_INFO *cs)
   :m_client_flags(client_flags), m_client_cs(cs), m_connection_cs(cs),
    m_results_cs(cs), m_statements(NULL), m_da(0, false, true), m_running(0),
    next(NULL), id(++last_id), closed(false)
  { }

  bool is_running() const { return m_running; }
  bool command(THD *thd, const uchar *packet, size_t length);
  void close_statement(THD *thd, Psm_statement **ptr);
  void close_statements(THD *thd);
  const Psm_reply &reply() const { return m_reply; }
};

std::atomic<MYSQL_PSM_SQL> Psm_connection::last_id;


/*
  One command. The constructor puts everything aside which belongs to the
  statement that called the routine, and the destructor puts it back.
  It is too large for the stack.
*/

class Psm_command
{
  THD *thd;
  Psm_connection *m_connection;
  Psm_vio m_vio;
  LEX m_lex;
  MEM_ROOT m_mem_root;
  Query_arena m_arena, m_backup_arena;
  Diagnostics_area m_nested_da; // if the connection is busy

  Diagnostics_area *m_old_da;
  NET m_old_net;
  Protocol *m_old_protocol;
  Protocol_text m_old_protocol_text;
  Protocol_binary m_old_protocol_binary;
  String m_old_packet, m_old_convert_buffer;
  ulonglong m_old_client_capabilities;
  uint m_old_server_status;
  CSET_STRING m_old_query;
  query_id_t m_old_query_id;
  LEX *m_old_lex;
  Query_arena *m_old_stmt_arena;
  Statement *m_old_last_stmt;
  void *m_old_bulk_param;
  sql_digest_state *m_old_digest;
  PSI_statement_locker *m_old_statement_psi;
  MEM_ROOT *m_old_user_var_events_alloc;
  CHARSET_INFO *m_old_client_cs, *m_old_connection_cs, *m_old_results_cs;
  bool m_net_failed;
  bool m_old_end_partial_result_set;
  bool m_old_enable_slow_log;
  bool m_old_modified_non_trans_table;
  uint m_old_unsafe_rollback_flags;

  /* This statement goes to the binary log on its own */
  bool is_logged_separately() const
  { return thd->locked_tables_mode <= LTM_LOCK_TABLES; }

  void set_net(const NET *net);
  void begin_statement();
  void end_statement();
  void query(char *text, size_t length);
  void prepare(char *packet, size_t length);
  void use_statement(enum enum_server_command command, char *packet,
                     size_t length);
  void dispatch(const uchar *packet, size_t length);
  void send_failure();

public:
  bool failed;                  // before the command could start

  Psm_command(THD *thd_arg, Psm_connection *connection);
  ~Psm_command();
  void run(const uchar *packet, size_t length);
};


/* Another thread may look at it to stop this one */

void Psm_command::set_net(const NET *net)
{
  mysql_mutex_lock(&thd->LOCK_thd_data);
  thd->net= *net;
  mysql_mutex_unlock(&thd->LOCK_thd_data);
}


Psm_command::Psm_command(THD *thd_arg, Psm_connection *connection)
 :thd(thd_arg), m_connection(connection),
  m_arena(&m_mem_root, Query_arena::STMT_INITIALIZED_FOR_SP),
  m_nested_da(0, false, true),
  m_old_da(thd->get_stmt_da()), m_old_net(thd->net),
  m_old_protocol(thd->protocol), m_old_protocol_text(thd->protocol_text),
  m_old_protocol_binary(thd->protocol_binary),
  m_old_client_capabilities(thd->client_capabilities),
  m_old_server_status(thd->server_status), m_old_query(thd->query_string),
  m_old_query_id(thd->query_id), m_old_lex(thd->lex),
  m_old_stmt_arena(thd->stmt_arena), m_old_last_stmt(thd->last_stmt),
  m_old_bulk_param(thd->bulk_param), m_old_digest(thd->m_digest),
  m_old_statement_psi(thd->m_statement_psi),
  m_old_client_cs(thd->variables.character_set_client),
  m_old_connection_cs(thd->variables.collation_connection),
  m_old_results_cs(thd->variables.character_set_results),
  m_old_end_partial_result_set(thd->spcont->end_partial_result_set),
  m_old_enable_slow_log(thd->enable_slow_log),
  m_old_modified_non_trans_table(
    thd->transaction->stmt.modified_non_trans_table),
  m_old_unsafe_rollback_flags(
    thd->transaction->stmt.m_unsafe_rollback_flags)
{
  NET net;
  DBUG_ASSERT(thd->Item_change_list::is_empty());

  init_sql_alloc(PSI_INSTRUMENT_ME, &m_mem_root, MEM_ROOT_BLOCK_SIZE, 0,
                 MYF(MY_THREAD_SPECIFIC));
  bool net_failed= my_net_init(&net, &m_vio.vio, thd, MY_THREAD_SPECIFIC);
  bool alloc_failed= net_failed;
  if (net_failed)
    net= m_old_net;
  else
    net.pkt_nr= 1;              // the command was number 0
  set_net(&net);

  m_old_packet.swap(thd->packet);
  m_old_convert_buffer.swap(thd->convert_buffer);
  /* COM_STMT_FETCH expects that it has space for the NULL bits of a row */
  if (thd->packet.alloc(MAX_FIELDS / 8 + 16))
    alloc_failed= true;
  thd->protocol= &thd->protocol_text;
  thd->client_capabilities= CLIENT_LONG_PASSWORD | CLIENT_LONG_FLAG |
                            CLIENT_PROTOCOL_41 | CLIENT_TRANSACTIONS |
                            CLIENT_SECURE_CONNECTION | CLIENT_MULTI_RESULTS |
                            CLIENT_PS_MULTI_RESULTS |
                            (connection->m_client_flags &
                             (CLIENT_FOUND_ROWS | CLIENT_MULTI_STATEMENTS |
                              MARIADB_CLIENT_EXTENDED_METADATA));
  thd->server_status&= ~SERVER_STATUS_CLEAR_SET;

  thd->set_stmt_da(connection->m_running++ ? &m_nested_da :
                   &connection->m_da);
  thd->set_n_backup_active_arena(&m_arena, &m_backup_arena);
  thd->lex= &m_lex;
  lex_start(thd);
  thd->bulk_param= NULL;
  thd->m_digest= NULL;
  thd->m_statement_psi= NULL;
  thd->spcont->end_partial_result_set= false;
  thd->update_charset(connection->m_client_cs, connection->m_connection_cs,
                      connection->m_results_cs);
  m_net_failed= net_failed;
  failed= alloc_failed;
}


Psm_command::~Psm_command()
{
  NET net= thd->net;
  bool fatal= thd->is_fatal_error && thd->is_error();
  uint sql_errno= 0;
  char message[MYSQL_ERRMSG_SIZE];

  if (fatal)
  {
    sql_errno= thd->get_stmt_da()->sql_errno();
    strmake_buf(message, thd->get_stmt_da()->message());
  }

  m_connection->m_client_cs= thd->variables.character_set_client;
  m_connection->m_connection_cs= thd->variables.collation_connection;
  m_connection->m_results_cs= thd->variables.character_set_results;
  thd->update_charset(m_old_client_cs, m_old_connection_cs, m_old_results_cs);

  thd->spcont->end_partial_result_set= m_old_end_partial_result_set;
  thd->enable_slow_log= m_old_enable_slow_log;
  thd->m_statement_psi= m_old_statement_psi;
  thd->m_digest= m_old_digest;
  thd->bulk_param= m_old_bulk_param;
  thd->last_stmt= m_old_last_stmt;

  delete_explain_query(&m_lex);
  lex_end(&m_lex);
  thd->lex= m_old_lex;
  thd->stmt_arena= m_old_stmt_arena;
  thd->restore_active_arena(&m_arena, &m_backup_arena);
  /* SHOW PROCESSLIST must not see a text which is in the memory root */
  thd->set_query(m_old_query);
  thd->set_query_id(m_old_query_id);
  free_root(&m_mem_root, MYF(0));

  thd->get_stmt_da()->reset_diagnostics_area();
  thd->set_stmt_da(m_old_da);
  m_connection->m_running--;

  thd->server_status= (thd->server_status & ~SERVER_STATUS_CLEAR_SET) |
                      (m_old_server_status & SERVER_STATUS_CLEAR_SET);
  thd->client_capabilities= m_old_client_capabilities;
  thd->protocol_text= m_old_protocol_text;
  thd->protocol_binary= m_old_protocol_binary;
  thd->protocol= m_old_protocol;
  m_old_convert_buffer.swap(thd->convert_buffer);
  m_old_packet.swap(thd->packet);

  set_net(&m_old_net);
  if (!m_net_failed)
    net_end(&net);

  /* A part of what the calling statement has done */
  thd->transaction->stmt.modified_non_trans_table|=
    m_old_modified_non_trans_table;
  thd->transaction->stmt.m_unsafe_rollback_flags|=
    m_old_unsafe_rollback_flags;

  /* The routine can not recover from this */
  if (fatal && !thd->is_error())
    my_message(sql_errno, message, MYF(ME_FATAL));
}


/* As in sp_head::execute() before and after an instruction */

void Psm_command::begin_statement()
{
  Diagnostics_area *da= thd->get_stmt_da();
  da->reset_diagnostics_area();
  da->reset_for_next_command();
  thd->set_query_id(next_query_id());
  if (!thd->in_sub_stmt)
    thd->set_start_time();
  thd->transaction->stmt.modified_non_trans_table= false;
  thd->transaction->stmt.m_unsafe_rollback_flags= 0;
  if (is_logged_separately())
  {
    m_old_user_var_events_alloc= thd->user_var_events_alloc;
    thd->user_var_events_alloc= thd->mem_root;
  }
}


void Psm_command::end_statement()
{
  /* If there is a complete result, the caller sees that it was killed */
  if (thd->killed && !thd->get_stmt_da()->is_set())
    thd->send_kill_message();

  thd->update_server_status();
  thd->protocol->end_statement();
  query_cache_end_of_result(thd);
  if (thd->killed && !psm_is_killed(thd))
    thd->reset_kill_query();

  m_old_modified_non_trans_table|=
    thd->transaction->stmt.modified_non_trans_table;
  m_old_unsafe_rollback_flags|=
    thd->transaction->stmt.m_unsafe_rollback_flags;
  if (is_logged_separately())
  {
    reset_dynamic(&thd->user_var_events);
    thd->user_var_events_alloc= m_old_user_var_events_alloc;
  }
  thd->cleanup_after_query();
}


/* COM_QUERY, which can have several statements */

void Psm_command::query(char *text, size_t length)
{
  while (length && my_isspace(thd->charset(), *text))
    text++, length--;
  while (length && (text[length - 1] == ';' ||
                    my_isspace(thd->charset(), text[length - 1])))
    length--;

  for (;;)
  {
    size_t next= 0;
    Sub_statement_state backup;
    bool error;

    begin_statement();
    thd->store_slow_query_state(&backup);
    thd->reset_slow_query_state(&backup);
    general_log_write(thd, COM_QUERY, text, length);
    error= mysql_stmt_execute_direct(thd, text, (uint) length, &next) ||
           thd->is_error();
    thd->enable_slow_log= m_old_enable_slow_log;
    thd->add_slow_query_state(&backup);
    end_statement();
    thd->server_status&= ~SERVER_STATUS_CLEAR_SET;

    if (error || thd->killed || !next)
      break;
    text+= next;
    length-= next;
    while (length && my_isspace(thd->charset(), *text))
      text++, length--;
  }
}


void Psm_command::prepare(char *packet, size_t length)
{
  Psm_statement *statement;
  begin_statement();
  if ((statement= (Psm_statement *) my_malloc(PSI_INSTRUMENT_ME,
                                              sizeof(*statement),
                                              MYF(MY_WME |
                                                  MY_THREAD_SPECIFIC))))
  {
    thd->clear_last_stmt();
    mysqld_stmt_prepare(thd, packet, (uint) length);
    if (thd->last_stmt)
    {
      statement->id= thd->last_stmt->id;
      statement->in_use= statement->closed= false;
      statement->next= m_connection->m_statements;
      m_connection->m_statements= statement;
    }
    else
      my_free(statement);
  }
  end_statement();
}


/* A command for a statement, whose id is at the start of the packet */

void Psm_command::use_statement(enum enum_server_command command,
                                char *packet, size_t length)
{
  Psm_statement **ptr;
  ulong id= uint4korr(packet);
  bool has_reply= command != COM_STMT_CLOSE &&
                  command != COM_STMT_SEND_LONG_DATA;

  for (ptr= &m_connection->m_statements; *ptr; ptr= &(*ptr)->next)
  {
    if ((*ptr)->id == id && !(*ptr)->closed)
      break;
  }

  begin_statement();
  if (!*ptr || (*ptr)->in_use)
  {
    if (has_reply && !*ptr)
    {
      char number[22];
      longlong10_to_str(id, number, 10);
      my_error(ER_UNKNOWN_STMT_HANDLER, MYF(0), (int) strlen(number), number,
               "external routine");
    }
    else if (has_reply)
      my_error(ER_PS_NO_RECURSION, MYF(0));
    else
    {
      if (*ptr && command == COM_STMT_CLOSE)
        (*ptr)->closed= true;
      thd->get_stmt_da()->disable_status();
    }
    end_statement();
    return;
  }

  switch (command) {
  case COM_STMT_EXECUTE:
  {
    Psm_statement *statement= *ptr;
    statement->in_use= true;
    mysqld_stmt_execute(thd, packet, (uint) length);
    statement->in_use= false;
    break;
  }
  case COM_STMT_FETCH:
    mysqld_stmt_fetch(thd, packet, (uint) length);
    break;
  case COM_STMT_RESET:
    mysqld_stmt_reset(thd, packet);
    break;
  case COM_STMT_SEND_LONG_DATA:
    mysql_stmt_get_longdata(thd, packet, (ulong) length);
    break;
  default:
    DBUG_ASSERT(command == COM_STMT_CLOSE);
    m_connection->close_statement(thd, ptr);
  }
  end_statement();

  /* The list can be different after a nested command */
  for (ptr= &m_connection->m_statements; *ptr; ptr= &(*ptr)->next)
  {
    if ((*ptr)->closed && !(*ptr)->in_use)
    {
      m_connection->close_statement(thd, ptr);
      thd->get_stmt_da()->reset_diagnostics_area();
      break;
    }
  }
}


void Psm_command::dispatch(const uchar *from, size_t length)
{
  enum enum_server_command command= (enum enum_server_command) from[0];
  char *packet;

  /* As after my_net_read(): it can be changed, and has a 0 at the end */
  if (!(packet= (char *) alloc_root(&m_mem_root, length + 8)))
    return;
  memcpy(packet, from + 1, --length);
  bzero(packet + length, 8);

  switch (command) {
  case COM_QUERY:
    query(packet, length);
    return;
  case COM_STMT_PREPARE:
    prepare(packet, length);
    return;
  case COM_STMT_EXECUTE:
  case COM_STMT_RESET:
  case COM_STMT_CLOSE:
  case COM_STMT_SEND_LONG_DATA:
    if (length >= 4)
    {
      use_statement(command, packet, length);
      return;
    }
    break;
  case COM_STMT_FETCH:
    if (length >= 8)
    {
      use_statement(command, packet, length);
      return;
    }
    break;
  default:
    break;
  }

  begin_statement();
  switch (command) {
  case COM_INIT_DB:
  {
    LEX_CSTRING db= { packet, length };
    if (!mysql_change_db(thd, db, false))
      my_ok(thd);
    break;
  }
  case COM_PING:
    my_ok(thd);
    break;
  case COM_SET_OPTION:
    switch (length >= 2 ? uint2korr(packet) : 99) {
    case MYSQL_OPTION_MULTI_STATEMENTS_ON:
      m_connection->m_client_flags|= CLIENT_MULTI_STATEMENTS;
      my_eof(thd);
      break;
    case MYSQL_OPTION_MULTI_STATEMENTS_OFF:
      m_connection->m_client_flags&= ~(ulonglong) CLIENT_MULTI_STATEMENTS;
      my_eof(thd);
      break;
    default:
      my_message(ER_UNKNOWN_COM_ERROR, ER_THD(thd, ER_UNKNOWN_COM_ERROR),
                 MYF(0));
    }
    break;
  default:
    my_message(ER_UNKNOWN_COM_ERROR, ER_THD(thd, ER_UNKNOWN_COM_ERROR),
               MYF(0));
  }
  end_statement();
}


/* Nothing but the error which is set, or an error about memory */

void Psm_command::send_failure()
{
  Diagnostics_area *da= thd->get_stmt_da();
  query_cache_abort(thd, &thd->query_cache_tls);
  m_vio.reply.clear();
  m_vio.reply.failed= false;
  thd->net.error= 0;
  thd->net.pkt_nr= 1;
  thd->net.write_pos= thd->net.buff;
  if (!da->is_error())
  {
    da->reset_diagnostics_area();
    my_error(ER_OUT_OF_RESOURCES, MYF(0));
  }
  da->set_is_sent(false);
  thd->protocol->end_statement();
}


void Psm_command::run(const uchar *packet, size_t length)
{
  if (check_stack_overrun(thd, 7 * STACK_MIN_SIZE, (uchar *) &packet) ||
      (thd->killed && thd->send_kill_message()))
    thd->protocol->end_statement();
  else
    dispatch(packet, length);
  if (m_vio.reply.failed)
    send_failure();
  net_flush(&thd->net);
  m_connection->m_reply.take(&m_vio.reply);
}


/* Returns true for a failure without a reply */

bool Psm_connection::command(THD *thd, const uchar *packet, size_t length)
{
  Psm_command *command= new (std::nothrow) Psm_command(thd, this);
  bool failed= !command || command->failed;
  if (!failed)
    command->run(packet, length);
  delete command;
  return failed;
}


void Psm_connection::close_statement(THD *thd, Psm_statement **ptr)
{
  Psm_statement *statement= *ptr;
  char packet[8];
  *ptr= statement->next;
  int4store(packet, statement->id);
  mysqld_stmt_close(thd, packet);
  my_free(statement);
}


void Psm_connection::close_statements(THD *thd)
{
  Diagnostics_area *old_da= thd->get_stmt_da();
  thd->set_stmt_da(&m_da);
  while (m_statements)
  {
    m_da.reset_diagnostics_area();
    close_statement(thd, &m_statements);
  }
  thd->set_stmt_da(old_da);
}


int Psm_context::open_connection(ulonglong client_flags, uint collation,
                                 MYSQL_PSM_SQL *sql)
{
  CHARSET_INFO *cs= collation ? get_charset(collation, MYF(0)) :
                                &my_charset_utf8mb4_general_ci;
  Psm_connection *connection;

  if (!cs || !is_supported_parser_charset(cs))
    cs= &my_charset_utf8mb4_general_ci;

  save_db();
  if (!(connection= new (std::nothrow) Psm_connection(client_flags, cs)))
    return -1;
  connection->next= m_connections;
  m_connections= connection;
  *sql= connection->id;
  return 0;
}


/* A routine can also change the database with a connection of its caller */

void Psm_context::save_db()
{
  if (m_db_saved)
    return;
  m_db.str= m_db_buffer;
  m_db.length= thd->db.length;
  strmake(m_db_buffer, thd->db.str ? thd->db.str : "",
          MY_MIN(thd->db.length, sizeof(m_db_buffer) - 1));
  m_db_saved= true;
}


/* A connection of the running routine or of one which has called it */

Psm_connection **Psm_context::find_connection(THD *thd, MYSQL_PSM_SQL sql)
{
  for (Psm_context *call= thd->psm_call; call; call= call->m_caller)
  {
    for (Psm_connection **ptr= &call->m_connections; *ptr;
         ptr= &(*ptr)->next)
    {
      if ((*ptr)->id == sql && !(*ptr)->closed)
        return ptr;
    }
  }
  return NULL;
}


void Psm_context::close_connections()
{
  while (Psm_connection *connection= m_connections)
  {
    DBUG_ASSERT(!connection->is_running());
    m_connections= connection->next;
    connection->close_statements(thd);
    delete connection;
  }
  if (m_db_saved)
  {
    m_db_saved= false;
    /* As in sp_head::execute(): the session goes on after KILL QUERY */
    if (thd->killed != KILL_CONNECTION &&
        (m_db.length != thd->db.length ||
         (m_db.length && memcmp(m_db.str, thd->db.str, m_db.length))))
    {
      LEX_CSTRING db= { m_db.length ? m_db.str : NULL, m_db.length };
      mysql_change_db(thd, db, true);
    }
  }
}


int psm_sql_open(THD *thd, ulonglong client_flags, uint collation,
                 MYSQL_PSM_SQL *sql)
{
  if (!thd || thd != current_thd || !thd->psm_call)
    return -1;
  if (!thd->psm_call->may_run_sql())
    return 1;
  return thd->psm_call->open_connection(client_flags, collation, sql);
}


int psm_sql_command(THD *thd, MYSQL_PSM_SQL sql, const uchar *packet,
                    size_t length, const uchar **reply, size_t *reply_length)
{
  Psm_connection **ptr, *connection;
  Psm_context *call;
  bool failed;

  if (!thd || thd != current_thd || !thd->psm_call || !length ||
      thd->psm_call->m_in_command ||
      !thd->psm_call->may_run_sql() ||
      !(ptr= Psm_context::find_connection(thd, sql)))
    return 1;
  connection= *ptr;
  call= thd->psm_call;
  call->save_db();
  call->sql_hook(MYSQL_PSM_SQL_BEFORE);
  call->m_in_command= true;
  failed= connection->command(thd, packet, length);
  call->m_in_command= false;
  call->sql_hook(MYSQL_PSM_SQL_AFTER);
  *reply= connection->reply().data;
  *reply_length= connection->reply().length;
  return failed ? -1 : 0;
}


void psm_sql_close(THD *thd, MYSQL_PSM_SQL sql)
{
  Psm_connection **ptr, *connection;
  if (!thd || thd != current_thd ||
      !(ptr= Psm_context::find_connection(thd, sql)))
    return;
  connection= *ptr;
  if (connection->is_running())
  {
    /* It is deleted when the routine which made it returns */
    connection->closed= true;
    return;
  }
  *ptr= connection->next;
  connection->close_statements(thd);
  delete connection;
}


/* For a fenced lookup, whose SQL is that of the call, see psm_fence.cc */
MYSQL_PSM_CONTEXT psm_current_context(THD *thd)
{
  return thd->psm_call;
}


/*
  For the client library, see psm_client.cc. While the server runs a command
  for the routine, it is not the routine which connects but perhaps a UDF or a
  storage engine, and these want a session of their own.
*/

bool psm_client_in_routine()
{
  THD *thd= current_thd;
  return thd && thd->psm_call && !thd->psm_call->m_in_command;
}


int psm_client_open(unsigned long long client_flags, unsigned int collation,
                    unsigned long long *sql, Psm_client_info *info)
{
  THD *thd= current_thd;
  int error= psm_sql_open(thd, client_flags, collation, sql);
  if (!error)
  {
    info->server_version= server_version;
    info->db= thd->db.str;
    info->thread_id= (unsigned long) thd->thread_id;
    info->server_status= thd->server_status & ~SERVER_STATUS_CLEAR_SET;
  }
  return error;
}


int psm_client_command(unsigned long long sql, const unsigned char *packet,
                       size_t length, const unsigned char **reply,
                       size_t *reply_length)
{
  return psm_sql_command(current_thd, sql, packet, length, reply,
                         reply_length);
}


void psm_client_close(unsigned long long sql)
{
  psm_sql_close(current_thd, sql);
}


void psm_client_in_use()
{
  THD *thd= current_thd;
  if (thd && thd->psm_call)
    thd->psm_call->sql_hook(MYSQL_PSM_SQL_IN_USE);
}


static bool sets_autocommit(LEX *lex)
{
  List_iterator_fast<set_var_base> it(lex->var_list);
  while (set_var_base *var= it++)
  {
    const set_var *sys= dynamic_cast<const set_var *>(var);
    if (sys && sys->var == Sys_autocommit_ptr && sys->type != OPT_GLOBAL)
      return true;
  }
  return lex->autocommit;
}


/*
  In a function or trigger the server must know all tables before the
  statement starts, and it can not commit. An SQL routine is checked when it
  is created, but here the statement is not known before.
*/

bool psm_check_command(THD *thd, LEX *lex)
{
  if (!thd->psm_call || !thd->in_sub_stmt || !thd->psm_call->is_direct())
    return false;

  uint flags= sp_get_flags_for_command(lex);
  if (flags & sp_head::HAS_COMMIT_OR_ROLLBACK)
    my_error(ER_COMMIT_NOT_ALLOWED_IN_SF_OR_TRG, MYF(0));
  else if (lex->sql_command == SQLCOM_SET_OPTION && sets_autocommit(lex))
    my_error(ER_SP_CANT_SET_AUTOCOMMIT, MYF(0));
  else if (flags & sp_head::CONTAINS_DYNAMIC_SQL)
    my_error(ER_STMT_NOT_ALLOWED_IN_SF_OR_TRG, MYF(0), "Dynamic SQL");
  else if (flags & sp_head::HAS_SQLCOM_RESET)
    my_error(ER_STMT_NOT_ALLOWED_IN_SF_OR_TRG, MYF(0), "RESET");
  else if (flags & sp_head::HAS_SQLCOM_FLUSH)
    my_error(ER_STMT_NOT_ALLOWED_IN_SF_OR_TRG, MYF(0), "FLUSH");
  else if (stmt_causes_implicit_commit(thd, CF_AUTO_COMMIT_TRANS))
    my_error(ER_COMMIT_NOT_ALLOWED_IN_SF_OR_TRG, MYF(0));
  else if (lex->sql_command == SQLCOM_LOCK_TABLES ||
           lex->sql_command == SQLCOM_UNLOCK_TABLES)
    my_error(ER_STMT_NOT_ALLOWED_IN_SF_OR_TRG, MYF(0),
             "LOCK TABLES and UNLOCK TABLES");
  else if (lex->query_tables || lex->uses_stored_routines() ||
           lex->sql_command == SQLCOM_CALL)
    my_error(ER_STMT_NOT_ALLOWED_IN_SF_OR_TRG, MYF(0),
             "SQL of an external routine with tables or routines");
  else
    return false;
  return true;
}


/*
  Somebody wants to stop the whole statement of the client. The code of the
  routine can ignore the error which it gets for that, so this must not be
  forgotten before the routine returns. Other values are only about the last
  statement, like KILL_BAD_DATA.
*/

bool psm_is_killed(const THD *thd)
{
  killed_state killed= killed_mask_hard(thd->killed);
  return killed == KILL_QUERY || killed == KILL_TIMEOUT ||
         killed >= KILL_CONNECTION;
}


static bool refuse_change()
{
  my_printf_error(ER_OPTION_PREVENTS_STATEMENT,
                  "A routine with READS SQL DATA can not change data", MYF(0));
  return true;
}


/*
  READS SQL DATA is for all statements below the routine, also in SQL routines.
  As with --read-only, temporary tables may be changed.

  This is before anything which can commit. What a statement changes besides
  its own tables, or in a SELECT, is found by psm_check_locks().
*/

bool psm_check_data_access(THD *thd, uint command_flags, TABLE_LIST *tables)
{
  const LEX *lex= thd->lex;
  bool all= false;                      // Not only those marked as updating

  if (!thd->psm_call->is_read_only() ||
      !(command_flags & (CF_CHANGES_DATA | CF_DISALLOW_IN_RO_TRANS)))
    return false;

  switch (lex->sql_command) {
  case SQLCOM_CREATE_TABLE:
  case SQLCOM_CREATE_SEQUENCE:
    return !lex->tmp_table() && refuse_change();
  case SQLCOM_DROP_TABLE:
  case SQLCOM_DROP_SEQUENCE:
    if (lex->tmp_table())
      return false;
    /* fall through */
  case SQLCOM_ALTER_TABLE:
  case SQLCOM_ALTER_SEQUENCE:
  case SQLCOM_CREATE_INDEX:
  case SQLCOM_DROP_INDEX:
  case SQLCOM_TRUNCATE:
  case SQLCOM_OPTIMIZE:
  case SQLCOM_REPAIR:
    all= true;
    break;
  case SQLCOM_INSERT:
  case SQLCOM_INSERT_SELECT:
  case SQLCOM_REPLACE:
  case SQLCOM_REPLACE_SELECT:
  case SQLCOM_LOAD:
  case SQLCOM_UPDATE:
  case SQLCOM_DELETE:
  case SQLCOM_DELETE_MULTI:
    break;
  case SQLCOM_UPDATE_MULTI:
    return false;                       // Not known yet which it changes
  default:
    return refuse_change();
  }

  for (TABLE_LIST *table= tables; table; table= table->next_global)
    if ((all || table->updating) && !thd->find_tmp_table_share(table))
      return refuse_change();
  return false;
}


/* The tables are open. The caller can have locked them with LOCK TABLES */

bool psm_check_locks(THD *thd, TABLE_LIST *tables)
{
  if (!thd->psm_call->is_read_only())
    return false;
  for (TABLE_LIST *table= tables; table; table= table->next_global)
    if (!table->placeholder() && table->lock_type >= TL_FIRST_WRITE &&
        !table->table->s->tmp_table)
      return refuse_change();
  return false;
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

  select_send client(thd);
  select_result *result= &client;
  if (thd->spcont->m_sp->is_table_function())
    result= thd->psm_rows;
  Psm_context context(thd, this, result);

  if (!context.init())
  {
    bool error;
    if (m_block_handle && m_block_fenced)
      error= execute_fenced_block(thd, &context);
    else if (m_block_handle)
      error= Psm_language_in_process(m_block_plugin).
               execute(m_block_handle, &context);
    else
    {
      Psm_routine *routine= psm_find_routine(thd, m_language, m_name,
                                             thd->spcont->m_sp, m_inline);
      error= !routine ||
             routine->impl->execute(routine->handle, &context);
    }
    context.close_connections();
    res= context.finish(error);
  }

  DBUG_RETURN(res ? -1 : 0);
}


/*
  The fenced block's handle, if the session's process which gave it still
  runs; else it went with that process, and the block is compiled again in
  the session's new one.
*/
bool sp_instr_external::execute_fenced_block(THD *thd, Psm_context *context)
{
  Psm_language *fence= psm_fence_language(thd, m_block_plugin);
  if (!fence)
    return true;
  if (psm_fence_serial(fence) != m_block_serial)
  {
    MYSQL_PSM_ROUTINE handle= NULL;
    if (psm_compile(thd, fence, &handle, m_name, thd->spcont->m_sp))
      return true;
    m_block_handle= handle;
    m_block_serial= psm_fence_serial(fence);
  }
  return fence->execute(m_block_handle, context) != 0;
}


void sp_instr_external::print(String *str)
{
  str->append(STRING_WITH_LEN("external "));
  str->append(&m_language);
  str->append(' ');
  str->append(&m_name);
}


/* RETURNS TABLE(...) */

void psm_returns_table(THD *thd, String &result,
                       const Virtual_tmp_table &table)
{
  result.append(STRING_WITH_LEN("TABLE("));
  for (Field **field= table.field; *field; field++)
  {
    /* Has labels of ENUM and SET, which are converted to it */
    StringBuffer<64> type(result.charset());
    if (field != table.field)
      result.append(STRING_WITH_LEN(", "));
    append_identifier(thd, &result, &(*field)->field_name);
    result.append(' ');
    (*field)->sql_type_for_sp_returns(type);
    result.append(type);
  }
  result.append(')');
}


sp_cache **Sp_handler_library::get_cache(THD *thd) const
{
  return &thd->sp_library_cache;
}


/* The language of a dropped library forgets it, see psm_drop_library() */

int
Sp_handler_library::sp_find_and_drop_routine(THD *thd, TABLE *table,
                                             const Database_qualified_name
                                             *name) const
{
  int ret;
  LEX_CSTRING language;
  if ((ret= db_find_routine_aux(thd, name, table)) != SP_OK)
    return ret;
  table->field[MYSQL_PROC_FIELD_LANGUAGE]->val_str_nopad(thd->mem_root,
                                                         &language);
  if ((ret= sp_drop_routine_internal(thd, name, table)) == SP_OK)
    psm_drop_library(thd, name->m_db, name->m_name, language);
  return ret;
}


/* CREATE LIBRARY [db.]name LANGUAGE lang [COMMENT 'text'] AS ... */

bool
Sp_handler_library::show_create_sp(THD *thd, String *buf,
                                   const LEX_CSTRING &db,
                                   const LEX_CSTRING &name,
                                   const LEX_CSTRING &params,
                                   const LEX_CSTRING &returns,
                                   const LEX_CSTRING &body,
                                   const st_sp_chistics &chistics,
                                   const AUTHID &definer,
                                   const DDL_options_st ddl_options,
                                   sql_mode_t sql_mode) const
{
  Sql_mode_instant_set sms(thd, sql_mode);
  return
    buf->append(STRING_WITH_LEN("CREATE ")) ||
    (ddl_options.or_replace() &&
     buf->append(STRING_WITH_LEN("OR REPLACE "))) ||
    append_definer(thd, buf, &definer.user, &definer.host) ||
    buf->append(STRING_WITH_LEN("LIBRARY ")) ||
    (ddl_options.if_not_exists() &&
     buf->append(STRING_WITH_LEN("IF NOT EXISTS "))) ||
    (db.length > 0 &&
     (append_identifier(thd, buf, db.str, db.length) ||
      buf->append('.'))) ||
    append_identifier(thd, buf, name.str, name.length) ||
    buf->append(STRING_WITH_LEN("\n    LANGUAGE ")) ||
    append_identifier(thd, buf, &chistics.language) ||
    buf->append('\n') ||
    append_comment(buf, chistics.comment) ||
    buf->append(body.str, body.length);
}
