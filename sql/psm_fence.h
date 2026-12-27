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

#ifndef PSM_FENCE_INCLUDED
#define PSM_FENCE_INCLUDED

/*
  How the server calls the language of an external routine: in the server,
  through the plugin's descriptor, or fenced, in a fence process of its own
  (mariadbfmp, see psm_fence.cc), which runs the plugin's library for the
  session.
*/

#include "mysql/plugin_psm.h"
#include "sql_plugin.h"

class THD;

class Psm_language
{
public:
  virtual int find(THD *thd, MYSQL_PSM_ROUTINE *handle, const char *name,
                   size_t name_length, const st_mysql_psm_param *params,
                   int count, const st_mysql_psm_using *libs,
                   int lib_count)= 0;
  virtual int compile(THD *thd, MYSQL_PSM_ROUTINE *handle, const char *body,
                      size_t body_length, const st_mysql_psm_param *params,
                      int count, const st_mysql_psm_using *libs,
                      int lib_count)= 0;
  virtual bool can_compile() const= 0;
  /* The language has libraries: load_library() can be called */
  virtual bool can_load_library() const= 0;
  virtual int load_library(THD *thd, enum_psm_library_op op,
                           const st_mysql_psm_library *library)= 0;
  virtual int release(THD *thd, MYSQL_PSM_ROUTINE handle)= 0;
  virtual int execute(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context)= 0;
  /* The language is told when the session ends */
  virtual bool has_sessions() const= 0;
  virtual void close_session(THD *thd)= 0;
  /* Run around the server's SQL commands for a routine; NULL if none */
  virtual const st_mysql_psmlanguage *sql_hook_descriptor() const= 0;
  virtual ~Psm_language() {}
};


/*
  The language whose find(), compile() or load_library() runs in this
  thread, for psm_library(), which refuses a library of another language
*/

extern thread_local const st_mysql_psmlanguage *psm_library_caller;

class Psm_library_caller
{
  const st_mysql_psmlanguage *m_saved;
public:
  explicit Psm_library_caller(const st_mysql_psmlanguage *descriptor)
   :m_saved(psm_library_caller)
  { psm_library_caller= descriptor; }
  ~Psm_library_caller() { psm_library_caller= m_saved; }
};


/* The plugin in the server */

class Psm_language_in_process : public Psm_language
{
  const st_mysql_psmlanguage *m_descriptor;
public:
  explicit Psm_language_in_process(const st_mysql_psmlanguage *descriptor)
   :m_descriptor(descriptor) {}
  explicit Psm_language_in_process(plugin_ref plugin)
   :m_descriptor((const st_mysql_psmlanguage *) plugin_decl(plugin)->info) {}
  int find(THD *thd, MYSQL_PSM_ROUTINE *handle, const char *name,
           size_t name_length, const st_mysql_psm_param *params,
           int count, const st_mysql_psm_using *libs, int lib_count) override
  {
    Psm_library_caller caller(m_descriptor);
    return m_descriptor->find(thd, handle, name, name_length, params, count,
                              libs, lib_count);
  }
  int compile(THD *thd, MYSQL_PSM_ROUTINE *handle, const char *body,
              size_t body_length, const st_mysql_psm_param *params,
              int count, const st_mysql_psm_using *libs,
              int lib_count) override
  {
    Psm_library_caller caller(m_descriptor);
    return m_descriptor->compile(thd, handle, body, body_length, params,
                                 count, libs, lib_count);
  }
  bool can_compile() const override { return m_descriptor->compile; }
  bool can_load_library() const override
  { return m_descriptor->load_library; }
  int load_library(THD *thd, enum_psm_library_op op,
                   const st_mysql_psm_library *library) override
  {
    Psm_library_caller caller(m_descriptor);
    return m_descriptor->load_library(thd, op, library);
  }
  int release(THD *thd, MYSQL_PSM_ROUTINE handle) override
  { return m_descriptor->release(thd, handle); }
  int execute(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context) override
  { return m_descriptor->execute(handle, context); }
  bool has_sessions() const override { return m_descriptor->close_session; }
  void close_session(THD *thd) override { m_descriptor->close_session(thd); }
  const st_mysql_psmlanguage *sql_hook_descriptor() const override
  { return m_descriptor; }
};


/* Server variables, see sys_vars.cc */
extern my_bool psm_fence;
extern char *psm_fence_program;
extern char *psm_fence_socket;
extern ulong psm_fence_pool_size, psm_fence_max_processes;
extern ulong psm_fence_wait_timeout, psm_fence_kill_timeout;
/* Status: the fence processes which run, idle ones included */
extern uint psm_fence_processes;

/*
  The session's fenced language for the plugin: it has a fence process for
  the session from now on. NULL after an error.
*/
Psm_language *psm_fence_language(THD *thd, plugin_ref plugin);
/*
  A fenced handle kept beyond its statement, as a prepared block's is, is
  good only in the session's process which gave it: psm_fence_serial() of
  the language names that process, 0 if there is none. A kept handle is
  released if that process still runs the session's language.
*/
ulonglong psm_fence_serial(Psm_language *language);
void psm_fence_release_kept(THD *thd, plugin_ref plugin, ulonglong serial,
                            MYSQL_PSM_ROUTINE handle);
/* The external routine's call which runs, if any (sp_external.cc) */
MYSQL_PSM_CONTEXT psm_current_context(THD *thd);
/*
  psm_fence is on, and the server's own fmp leader answered at its start, or
  psm_fence_socket is set
*/
bool psm_fence_available();
/* Whether no leader runs the language, as far as they were asked */
bool psm_fence_refused(plugin_ref plugin);
/* At the end of a session: its processes go back to the pool */
void psm_fence_close_sessions(THD *thd);
/* SET GLOBAL psm_fence_pool_size: idle processes above it end */
void psm_fence_trim_pool();
/*
  At the server's start, after its paths are known (psm_fence_socket, and the
  default of psm_fence_program; true if it can't start with them), after its error log is open (the fmp leader starts),
  and at its end
*/
bool psm_fence_init();
void psm_fence_start();
void psm_fence_end();

#endif /* PSM_FENCE_INCLUDED */
