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

#ifndef _my_psm_h
#define _my_psm_h

#include "plugin.h"
#include "service_psm_fence.h"
#include "service_psm_library.h"

/*************************************************************************
  API for PSM Language plugin. (MariaDB_PSM_PLUGIN)
*/

/* handlertons of different MySQL releases are incompatible */
#define MariaDB_PSM_INTERFACE_VERSION (MYSQL_VERSION_ID << 8)


/* Belongs to the plugin, the server only passes it around */
typedef struct st_mysql_psmroutine *MYSQL_PSM_ROUTINE;

typedef struct st_mysql_psmcontext *MYSQL_PSM_CONTEXT;

/* A number, so an old one is never mistaken for another connection */
typedef unsigned long long MYSQL_PSM_SQL;

struct st_mysql_time;
struct charset_info_st;

/*
  For the descriptor's psm_flags: whether the language's routines can run in
  a fence process of their own, outside the server, and whether they must.
  0 is neither: a language that needs the server beyond this interface and
  its services can't be fenced.

  Nothing comes on the stdin of a fence process, but it ends when the process
  is to shut down, also while a routine runs: a language can have a thread
  that waits for that.
*/
#define PSM_FLAGS_FENCE_SUPPORTED 1UL
#define PSM_FLAGS_FENCE_REQUIRED 2UL
#define PSM_FLAGS_FENCE_MASK (PSM_FLAGS_FENCE_SUPPORTED | PSM_FLAGS_FENCE_REQUIRED)

/* For row_field() */
#define MYSQL_PSM_UNSIGNED 0x100
#define MYSQL_PSM_JSON 0x200

/*
  Services for a running routine.

  They may be used only by the thread which called execute(), and only until
  execute() returns. Unless noted they return 0 for success. On failure the
  error is already set in the session and execute() should return non-zero.

  idx is the number of a parameter, starting from 0, or -1 for the result of
  a function. Between row_prepare() and row_send() idx is ignored and each
  store fills the next column of the row.
*/
struct st_mysql_psmcallbacks
{
  /* store with idx == -1 for function results */
  int (*store_null)(MYSQL_PSM_CONTEXT, int idx);
  /* cs == NULL means utf8 */
  int (*store_string)(MYSQL_PSM_CONTEXT, int idx, 
                      const char *str, size_t length,
                      const struct charset_info_st *cs);
  int (*store_double)(MYSQL_PSM_CONTEXT, int idx, double nr, int precision);
  int (*store_integer)(MYSQL_PSM_CONTEXT, int idx, long long nr, char unsigned_val);
  int (*store_time)(MYSQL_PSM_CONTEXT, int idx,
                    const struct st_mysql_time *ltime);

  /* 1 if NULL, 0 if not NULL, -1 for an error */
  int (*val_null)(MYSQL_PSM_CONTEXT, int idx);
  /*
    The string belongs to the server. It is valid until the next val_string()
    for the same parameter, or until execute() returns.
    NULL if the value is NULL, and also for an error.
  */
  const char *(*val_string)(MYSQL_PSM_CONTEXT, int idx, size_t *length,
                            const struct charset_info_st **cs);
  long long (*val_integer)(MYSQL_PSM_CONTEXT, int idx);
  double (*val_double)(MYSQL_PSM_CONTEXT, int idx);
  /*
    The type as in the metadata of a result set (enum_field_types), or -1 for
    an error. TEXT and BLOB types are all MYSQL_TYPE_BLOB, val_string() tells
    by the character set which one it is.
  */
  int (*param_type)(MYSQL_PSM_CONTEXT, int idx);

  /*
    A result set: row_field() for each column, then the rows, then eof.

    The type is one of enum_field_types. MYSQL_PSM_UNSIGNED can be added to a
    numeric one, and MYSQL_PSM_JSON to a text or blob one for a JSON column.
    ENUM and SET columns are text, as a result's column has no members.

    A function with RETURNS TABLE sends one result set, the rows of the table.
    Its columns are declared, so row_field() can be left out and the types are
    ignored. If all titles are names of declared columns then the values go to
    these columns, otherwise they go to the columns in the declared order.
  */
  int (*row_field)(MYSQL_PSM_CONTEXT, const char *title,
                   int field_type, unsigned int size, unsigned int precision);
  int (*row_prepare)(MYSQL_PSM_CONTEXT);
  int (*row_send)(MYSQL_PSM_CONTEXT);
  int (*row_send_eof)(MYSQL_PSM_CONTEXT);

  /*
  int (*field_metadata)(MYSQL_PSM_CONTEXT, int idx,
                        int *max_length, char *maybe_null,
						char *const_item, char *arg_type,
						const char **attributes, int *attribute_length);
  */

  /*
    SQL in the session of the caller. The routine talks to the server as a
    client does, in the client/server protocol, but after the handshake and
    without a network. The current database and the transaction are those of
    the caller.

    sql_open() takes the CLIENT_xxx flags and the number of the collation as
    in a handshake, 0 for utf8mb4. Of the flags of MariaDB above the 32 bits
    of a handshake, MARIADB_CLIENT_EXTENDED_METADATA is taken: the results
    then have the type and format names, such as json, of their columns. It returns 1 if the routine may not run SQL,
    -1 for a failure. No error is set in the session.
    The server closes what is still open after execute().
  */
  int (*sql_open)(MYSQL_PSM_CONTEXT, unsigned long long client_flags,
                  unsigned int collation, MYSQL_PSM_SQL *sql);
  /*
    Run one command: its code and data, without the packet header.
    The reply is what the server would send, with packet headers. It is empty
    for commands without a reply, and valid until the next command.
    An error of the command is an error packet, it is not set in the session.
    Returns 1 if there is no such connection (any more), -1 for a failure.
  */
  int (*sql_command)(MYSQL_PSM_CONTEXT, MYSQL_PSM_SQL sql,
                     const unsigned char *packet, size_t length,
                     const unsigned char **reply, size_t *reply_length);
  void (*sql_close)(MYSQL_PSM_CONTEXT, MYSQL_PSM_SQL sql);

  /*
    Set an error in the session as SIGNAL does: its number, its SQLSTATE of
    5 characters and its message. execute() should then return non-zero.
  */
  int (*set_error)(MYSQL_PSM_CONTEXT, unsigned int errnum,
                   const char *sqlstate, const char *message);
  /*
    A DATETIME or TIMESTAMP in the time zone of the session to seconds since
    the epoch, and back as a DATETIME. time_to_seconds() returns 1, setting
    no error, if the value is no such instant: a zero date, out of range.
  */
  int (*time_to_seconds)(MYSQL_PSM_CONTEXT, const struct st_mysql_time *ltime,
                         long long *seconds, unsigned long *microseconds);
  int (*seconds_to_time)(MYSQL_PSM_CONTEXT, long long seconds,
                         unsigned long microseconds,
                         struct st_mysql_time *ltime);
  /*
    The session's SERVER_STATUS_xxx flags as an OK packet would carry them
    now: autocommit, a transaction open, and the like. They are those of the
    session, which the routine's own SQL may have changed since the call.
  */
  unsigned int (*session_status)(MYSQL_PSM_CONTEXT);
};


struct st_mysql_psmcontext
{
  const struct st_mysql_psmcallbacks *cb;
  MYSQL_THD thd;
  unsigned int arg_count;
  char is_function;             /* there is a result to store */
  char no_sql;                  /* the routine was declared NO SQL */
  const struct charset_info_st *latin1; /* for store_string() */
  /* For store_string(): utf8mb4, which a NULL character set also means */
  const struct charset_info_st *utf8mb4;
  /*
    For store_string() of bytes: a type which holds only bytes, such as
    VECTOR, takes no other character set
  */
  const struct charset_info_st *binary;
  /*
    db.name as the server's messages give it, the name in lower case; utf8,
    zero terminated; "" for a block
  */
  const char *routine_name;
  unsigned long long connection_id; /* CONNECTION_ID() of the session */

#ifdef __cplusplus
public:
  st_mysql_psmcontext() {}
  inline int store_null(int idx)
  { return cb->store_null(this, idx); }
  inline int store_string(int idx, const char *str, size_t length,
                          const struct charset_info_st *cs)
  { return cb->store_string(this, idx, str, length, cs); }
  inline int store_double(int idx, double nr, int precision)
  { return cb->store_double(this, idx, nr, precision); }
  inline int store_integer(int idx, long long nr, char unsigned_val)
  { return cb->store_integer(this, idx, nr, unsigned_val); }
  inline int store_time(int idx, const struct st_mysql_time *ltime)
  { return cb->store_time(this, idx, ltime); }
  inline int val_null(int idx)
  { return cb->val_null(this, idx); }
  inline const char *val_string(int idx, size_t *length,
                                const struct charset_info_st **cs)
  { return cb->val_string(this, idx, length, cs); }
  inline long long val_integer(int idx)
  { return cb->val_integer(this, idx); }
  inline double val_double(int idx)
  { return cb->val_double(this, idx); }

  inline int param_type(int idx)
  { return cb->param_type(this, idx); }
 
  inline int row_field(const char *title, int field_type,
                       unsigned int size, unsigned int precision)
  { return cb->row_field(this, title, field_type, size, precision); }
  inline int row_prepare()
  { return cb->row_prepare(this); }
  inline int row_send()
  { return cb->row_send(this); }
  inline int row_send_eof()
  { return cb->row_send_eof(this); }

  /*
  inline int field_metadata(int idx,
                        	int *max_length, char *maybe_null,
							char *const_item, char *arg_type,
							const char **attributes, int *attribute_length)
  { return cb->field_metadata(this, idx, max_length, maybe_null, const_item,
                              arg_type, attributes, attribute_length); }
  */

  inline int sql_open(unsigned long long client_flags, unsigned int collation,
                      MYSQL_PSM_SQL *sql)
  { return cb->sql_open(this, client_flags, collation, sql); }
  inline int sql_command(MYSQL_PSM_SQL sql,
                         const unsigned char *packet, size_t length,
                         const unsigned char **reply, size_t *reply_length)
  { return cb->sql_command(this, sql, packet, length, reply, reply_length); }
  inline void sql_close(MYSQL_PSM_SQL sql)
  { cb->sql_close(this, sql); }

  inline int set_error(unsigned int errnum, const char *sqlstate,
                       const char *message)
  { return cb->set_error(this, errnum, sqlstate, message); }
  inline int time_to_seconds(const struct st_mysql_time *ltime,
                             long long *seconds, unsigned long *microseconds)
  { return cb->time_to_seconds(this, ltime, seconds, microseconds); }
  inline int seconds_to_time(long long seconds, unsigned long microseconds,
                             struct st_mysql_time *ltime)
  { return cb->seconds_to_time(this, seconds, microseconds, ltime); }
  inline unsigned int session_status()
  { return cb->session_status(this); }
#endif
};


enum enum_mysql_psm_sql_event
{
  MYSQL_PSM_SQL_BEFORE, MYSQL_PSM_SQL_AFTER, MYSQL_PSM_SQL_IN_USE
};


enum enum_mysql_psm_param_mode
{
  MYSQL_PSM_PARAM_IN, MYSQL_PSM_PARAM_OUT, MYSQL_PSM_PARAM_INOUT,
  MYSQL_PSM_PARAM_RETURN
};

/*
  A parameter of a routine, for find() and compile(). The names are given
  only there:
  entry i is index i of the context in execute(), and the RETURN entry, last
  for a function, is index -1 there. name and type are utf8mb4, not zero
  terminated; type is the SQL type as SHOW CREATE writes it, but json for
  JSON, and the name of the RETURN entry is empty.
*/
struct st_mysql_psm_param
{
  const char *name;
  size_t name_length;
  int mode;                     /* enum enum_mysql_psm_param_mode */
  const char *type;
  size_t type_length;
};

/*
  A library a routine names with USING, for find() and compile(), in the
  order of USING: which wins where two libraries give the same name is the
  language's to decide from it. db and name are as stored, alias is the name
  after AS, or the name when there is none. All are utf8mb4, not zero
  terminated. version is that of the library, see st_mysql_psm_library; it
  is empty if the library doesn't exist.
*/
struct st_mysql_psm_using
{
  const char *db;
  size_t db_length;
  const char *name;
  size_t name_length;
  const char *alias;
  size_t alias_length;
  const char *version;
  size_t version_length;
};

/* What load_library() is called for */
enum enum_psm_library_op
{
  PSM_LIBRARY_CREATE, PSM_LIBRARY_OPTIMIZE, PSM_LIBRARY_DROP
};

/*
  A library, for load_library() and psm_library(): the code after AS, or with
  external set, the EXTERNAL NAME as the full path of a file which exists in
  psm_library_dir. db, name and body are utf8mb4, not zero terminated. For
  PSM_LIBRARY_DROP only db and name are set.
  version is of the definition, letters and digits: the same definition has
  the same version, in the server and in a fence process. A language which
  keeps what it makes of a library keeps the version with it, to see when it
  is of an older definition. It doesn't tell that a file has changed.
*/
struct st_mysql_psm_library
{
  const char *db;
  size_t db_length;
  const char *name;
  size_t name_length;
  char external;
  const char *body;
  size_t body_length;
  const char *version;
  size_t version_length;
};

/*
  Here we define only the descriptor structure, that is referred from
  st_mysql_plugin.

  find() looks up the text of EXTERNAL NAME, which is in utf8mb4 and not zero
  terminated.
  A routine is looked up at its first call in a statement and released when the
  statement of the client ends. In between it can be executed many times, for
  each row for example, also by different SQL routines with the same EXTERNAL
  NAME, and while another execute() of it is running.
  Each successful find() is followed by one release(). Functions return 0 for
  success.

  KILL does not stop a running execute(). If it can take long, it should check
  thd_killed() now and then and return non-zero.

  close_session() is called at the end of each session which has called a
  routine of this plugin, and before the session is used for another user. It
  is the place to free what the plugin keeps for a session. Until then the
  plugin can not be unloaded. The session can be killed already. It may be
  NULL.
*/

struct st_mysql_psmlanguage
{
  int interface_version;
  /*
    Can be NULL: the language is called by the name of the plugin. Otherwise
    LANGUAGE with this name, without regard to case, finds this plugin
    when no plugin has that name, so one language can have more than one
    implementation, a plugin of its own each. If more than one is
    installed, one of them is used.
  */
  const char *language;
  /*
    PSM_FLAGS_xxx. A routine says FENCED or NOT FENCED; without either it is
    fenced only if PSM_FLAGS_FENCE_REQUIRED is set.
  */
  unsigned long psm_flags;
  /*
    The routine of an EXTERNAL NAME, with the parameters of the routine
    which names it, as compile() gets them; release() follows. It is called
    at the first call of each routine in a statement, so two routines with
    the same EXTERNAL NAME each get a handle for their own parameters. On
    failure it should report the error; else the server reports one that
    names the routine.
  */
  int (*find)(MYSQL_THD, MYSQL_PSM_ROUTINE *handle,
              const char *name, size_t name_length,
              const struct st_mysql_psm_param *params, int param_count,
              const struct st_mysql_psm_using *libs, int lib_count);
  /*
    Can be NULL: the language has no code in CREATE, only EXTERNAL NAME.
    Otherwise it is find() for the code after AS, which is in utf8mb4 and not
    zero terminated, without the $$ or quotes around it. It is called at
    CREATE, to check the code, and at the first call of the routine in a
    statement; release() follows as after find(). On failure it reports the
    error, and the routine is not created or not run.
  */
  int (*compile)(MYSQL_THD, MYSQL_PSM_ROUTINE *handle,
                 const char *body, size_t body_length,
                 const struct st_mysql_psm_param *params, int param_count,
                 const struct st_mysql_psm_using *libs, int lib_count);
  /*
    Can be NULL: the language has no libraries, and CREATE LIBRARY and USING
    are refused for it. Otherwise it is called by CREATE LIBRARY, also with
    OR REPLACE, and OPTIMIZE LIBRARY, to load the library, and by DROP
    LIBRARY and DROP DATABASE, to forget it. It runs where the language's
    routines run by default, in the server or in a fence process. On failure
    it reports the error and CREATE fails; notes and warnings it reports
    become rows of OPTIMIZE LIBRARY. What the language keeps of a library,
    and whether that is out of date, is the language's own: libraries it
    doesn't know it asks the server about with psm_library().
  */
  int (*load_library)(MYSQL_THD, enum enum_psm_library_op op,
                      const struct st_mysql_psm_library *library);
  int (*release)(MYSQL_THD, MYSQL_PSM_ROUTINE handle);
  int (*execute)(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
  void (*close_session)(MYSQL_THD);
  /*
    Can be NULL. It is called before and after the server runs an SQL command
    for a routine of this language, also while find() runs. The command can
    call other routines of the same language.
    MYSQL_PSM_SQL_IN_USE tells that the routine closes the connection on which
    such a command still runs. That would destroy what a caller uses, so this
    call should not return. If the language has no means for that, it returns
    and the connection is closed nevertheless.
  */
  void (*sql_hook)(MYSQL_THD, enum enum_mysql_psm_sql_event);
};

#endif

