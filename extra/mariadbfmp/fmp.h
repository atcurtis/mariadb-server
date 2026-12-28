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
  mariadbfmp: a fence process, which runs the fenced routines of one
  language for the server, on a socket on fd 3 which the fmp leader gives it;
  the server starts the leader with one on fd 0. Their protocol is that of
  sql/psm_fence_protocol.h.

  fmp_main.cc     the start, the reader thread and the requests
  fmp_plugin.cc   the plugin: its library, services, variables and init, as
                  sql_plugin.cc does them in the server
  fmp_context.cc  a call: the callbacks of the psm interface, which keep
                  what the routine does and send it with the reply
  fmp_client.cc   the client library in a routine, as in the server
  fmp_leader.cc   the leader, which starts the others
  fmp_listen.cc   a listener, which starts a leader for each connection
  fmp_options.cc  the options of a leader which the server didn't start
*/

#ifndef FMP_INCLUDED
#define FMP_INCLUDED

#include <my_global.h>
#include <my_sys.h>
#include <mysql/plugin.h>
#include <mysql/plugin_psm.h>
#include <atomic>
#include <map>
#include <set>
#include <string>
#include <vector>
#include "psm_fence_protocol.h"

class Fmp_context;

/* A session of the server, which MYSQL_THD points to in the plugin */
struct Fmp_session
{
  uint64 id;
  char *vars;                   /* the storage of THDVAR() */
  std::atomic<int> killed;      /* enum thd_kill_levels, from KILL */
  std::map<uint64, std::string> replies;        /* by SQL connection */
  /* For the client library, from SQL_OPEN */
  std::string server_version, db;
  bool no_db;
  uint64 thread_id;
  /*
    The session's status, session_status(): from EXECUTE, and after each
    SQL_COMMAND, as well as from SQL_OPEN for the client library
  */
  uint32 server_status;
  /* The session variables as the server knows them, "--name=value" */
  std::vector<std::string> known;
  /* From FIND and COMPILE, not yet released */
  std::set<MYSQL_PSM_ROUTINE> handles;
  /* The statement whose requests these are: KILL is for it */
  std::atomic<uint64> call_id;
  Fmp_session(uint64 id_arg)
    :id(id_arg), vars(NULL), killed(0), no_db(true), thread_id(0),
     server_status(0), call_id(0) {}
};

/* What a routine did, or what was said while a request ran: in order */
class Fmp_ops
{
  Psm_fence_writer m_ops;
  uint32 m_count= 0;
public:
  Psm_fence_writer &add(Psm_fence_op op)
  {
    m_count++;
    m_ops.u8(op);
    return m_ops;
  }
  size_t size() const { return m_ops.buffer().size(); }
  uint32 count() const { return m_count; }
  /* The list, as a message has it */
  void write(Psm_fence_writer *to) const;
  void clear() { m_ops= Psm_fence_writer(); m_count= 0; }
};

/* Where my_error() and friends go: the innermost request or call */
extern Fmp_ops *fmp_current_ops;
void fmp_message(uint nr, ulonglong flags, const char *text);

/* fmp_plugin.cc */
extern const st_mysql_psmlanguage *fmp_language;
extern const char *fmp_plugin_name;
/* cache_dir: the leader's --cache-dir, empty for what the server says */
bool fmp_load(const char *library, const char *name,
              const std::string &cache_dir);

/* fmp_options.cc: a leader's options */
struct Fmp_leader_options
{
  /*
    The system or the DBA started it, without --trust-server, maybe as
    another user than the server's: it doesn't trust the server with what
    it loads, nor just anyone with a connection. Without it, it is the
    server's own, and what follows is not used.
  */
  bool external= false;
  std::vector<std::string> languages;   /* empty: all */
  std::string plugin_dir;
  std::string cache_dir;                /* empty: what the server says */
  uid_t allow_uid= (uid_t) -1;          /* that: the leader's own user */
  /* mariadbfmp --listen: the socket's path, and whom root becomes */
  std::string listen, user;
  bool runs(const std::string &plugin, const std::string &language) const;
};
/* -1 if they are read, else the exit status */
int fmp_read_options(int argc, char **argv, Fmp_leader_options *leader);

/* A fence process on the socket on fd 3; the leader (fmp_leader.cc) */
int fmp_run(const char *library, const char *plugin,
            const std::string &cache_dir);
int fmp_leader(const Fmp_leader_options &options);
/* False if the peer of a connection is whom the leader serves; else logged */
bool fmp_may_connect(int fd, const Fmp_leader_options &options);
void fmp_no_trace();
void fmp_set_title(const char *name, const char *plugin);
/* Lines on stderr, as those of an error log */
void fmp_log_warning(const char *format, ...)
  ATTRIBUTE_FORMAT(printf, 1, 2);
void fmp_log_note(const char *format, ...) ATTRIBUTE_FORMAT(printf, 1, 2);
/* fmp_listen.cc: a leader for each connection; the exit status */
int fmp_listen(const Fmp_leader_options &options);
/* The length of argv[0], the space a process title has at least */
extern size_t fmp_argv0_length;
bool fmp_hello(Psm_fence_reader *r);
bool fmp_set_options(Fmp_session *session, const std::vector<std::string> &options);
bool fmp_session_start(Fmp_session *session);
void fmp_session_end(Fmp_session *session);
/* "--name=value" of each session variable which is sent back */
void fmp_session_options(Fmp_session *session, std::vector<std::string> *out);
void fmp_unload();

/* fmp_main.cc */
extern Psm_fence_channel *fmp_channel;
/* Waits for the reply to a request of ours, serving the server's meanwhile */
int fmp_wait_reply(std::string *body);
bool fmp_send(Psm_fence_msg type, uint64 call_id, const Psm_fence_writer &w);

/* fmp_context.cc */
/* The call which runs, if any: NULL in a thread which is not the main one */
extern thread_local Fmp_context *fmp_call;
int fmp_execute(Fmp_session *session, MYSQL_PSM_ROUTINE handle, uint64 call_id,
                Psm_fence_reader *r, Fmp_ops *ops);
/*
  FIND or COMPILE: the plugin's find() or compile(), as a call of the
  request, so that SQL it runs reaches the caller's session
*/
int fmp_find(Fmp_session *session, uint64 call_id, Fmp_ops *ops,
             bool compile, MYSQL_PSM_ROUTINE *handle, const char *text,
             size_t length, const st_mysql_psm_param *params, int count,
             const st_mysql_psm_using *libs, int lib_count);
/* LOAD_LIBRARY: the plugin's load_library(), as a call of the request */
int fmp_load_library(Fmp_session *session, uint64 call_id, Fmp_ops *ops,
                     enum_psm_library_op op,
                     const st_mysql_psm_library *library);
/* psm_library() of the plugin, which asks the server (LIBRARY) */
int fmp_ask_library(const char *db, size_t db_length, const char *name,
                    size_t name_length, st_mysql_psm_library *library);
/* Sends what the call has kept, before a request which needs an answer */
bool fmp_flush(Fmp_context *call);
uint64 fmp_call_id(Fmp_context *call);
Fmp_session *fmp_call_session(Fmp_context *call);
bool fmp_in_command(Fmp_context *call);
void fmp_set_in_command(Fmp_context *call, bool in_command);
void fmp_sql_hook(Fmp_session *session, enum enum_mysql_psm_sql_event event);
/* SQL in the caller's session; for the callbacks and the client library */
int fmp_sql_open(Fmp_context *call, bool client, unsigned long long flags,
                 unsigned int collation, uint64 *sql);
int fmp_sql_command(Fmp_context *call, uint64 sql,
                    const unsigned char *packet, size_t length,
                    const unsigned char **reply, size_t *reply_length);
void fmp_sql_close(Fmp_context *call, uint64 sql);

#endif
