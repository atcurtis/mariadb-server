/* Copyright (c) 2007, 2013, Oracle and/or its affiliates. All rights reserved.

   This program is free software; you can redistribute it and/or
   modify it under the terms of the GNU General Public License
   as published by the Free Software Foundation; version 2 of
   the License.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with this program; if not, write to the Free Software
   Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1335  USA */

#ifndef _my_audit_h
#define _my_audit_h

/*************************************************************************
  API for Audit plugin. (MYSQL_AUDIT_PLUGIN)
*/

#include "plugin.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MYSQL_AUDIT_CLASS_MASK_SIZE 1

#define MYSQL_AUDIT_INTERFACE_VERSION 0x0304


/*************************************************************************
  AUDIT CLASS : GENERAL
  
  LOG events occurs before emitting to the general query log.
  ERROR events occur before transmitting errors to the user. 
  RESULT events occur after transmitting a resultset to the user.
  STATUS events occur after transmitting a resultset or errors
  to the user.
*/

#define MYSQL_AUDIT_GENERAL_CLASS 0
#define MYSQL_AUDIT_GENERAL_CLASSMASK (1 << MYSQL_AUDIT_GENERAL_CLASS)
#define MYSQL_AUDIT_GENERAL_LOG 0
#define MYSQL_AUDIT_GENERAL_ERROR 1
#define MYSQL_AUDIT_GENERAL_RESULT 2
#define MYSQL_AUDIT_GENERAL_STATUS 3
#define MYSQL_AUDIT_GENERAL_WARNING 4

struct mysql_event_general
{
  unsigned int event_subclass;
  int general_error_code;
  unsigned long general_thread_id;
  const char *general_user;
  unsigned int general_user_length;
  const char *general_command;
  unsigned int general_command_length;
  const char *general_query;
  unsigned int general_query_length;
  const struct charset_info_st *general_charset;
  unsigned long long general_time;
  unsigned long long general_rows;
  /* Added in version 0x302 */
  unsigned long long query_id;
  /* Added in version 0x303 */
  unsigned int port;
  MYSQL_CONST_LEX_STRING database;
};


/*
  AUDIT CLASS : CONNECTION
  
  CONNECT occurs after authentication phase is completed.
  DISCONNECT occurs after connection is terminated.
  CHANGE_USER occurs after COM_CHANGE_USER RPC is completed.
*/

#define MYSQL_AUDIT_CONNECTION_CLASS 1
#define MYSQL_AUDIT_CONNECTION_CLASSMASK (1 << MYSQL_AUDIT_CONNECTION_CLASS)
#define MYSQL_AUDIT_CONNECTION_CONNECT 0
#define MYSQL_AUDIT_CONNECTION_DISCONNECT 1
#define MYSQL_AUDIT_CONNECTION_CHANGE_USER 2

struct mysql_event_connection
{
  unsigned int event_subclass;
  int status;
  unsigned long thread_id;
  const char *user;
  unsigned int user_length;
  const char *priv_user;
  unsigned int priv_user_length;
  const char *external_user;
  unsigned int external_user_length;
  const char *proxy_user;
  unsigned int proxy_user_length;
  const char *host;
  unsigned int host_length;
  const char *ip;
  unsigned int ip_length;
  unsigned int port;
  MYSQL_CONST_LEX_STRING database;
  /* Added in version 0x303 */
  const char *tls_version;
  unsigned int tls_version_length;
};

/*
  AUDIT CLASS : TABLE
  
  LOCK occurs when a connection "locks" (this does not necessarily mean a table
  lock and also happens for row-locking engines) the table at the beginning of
  a statement. This event is generated at the beginning of every statement for
  every affected table, unless there's a LOCK TABLES statement in effect (in
  which case it is generated once for LOCK TABLES and then is suppressed until
  the tables are unlocked).

  CREATE/DROP/RENAME occur when a table is created, dropped, or renamed.
*/

#define MYSQL_AUDIT_TABLE_CLASS 15
#define MYSQL_AUDIT_TABLE_CLASSMASK (1 << MYSQL_AUDIT_TABLE_CLASS)
#define MYSQL_AUDIT_TABLE_LOCK   0
#define MYSQL_AUDIT_TABLE_CREATE 1
#define MYSQL_AUDIT_TABLE_DROP   2
#define MYSQL_AUDIT_TABLE_RENAME 3
#define MYSQL_AUDIT_TABLE_ALTER  4

struct mysql_event_table
{
  unsigned int event_subclass;
  unsigned long thread_id;
  const char *user;
  const char *priv_user;
  const char *priv_host;
  const char *external_user;
  const char *proxy_user;
  const char *host;
  const char *ip;
  unsigned int port;
  MYSQL_CONST_LEX_STRING database;
  MYSQL_CONST_LEX_STRING table;
  /* for MYSQL_AUDIT_TABLE_RENAME */
  MYSQL_CONST_LEX_STRING new_database;
  MYSQL_CONST_LEX_STRING new_table;
  /* for MYSQL_AUDIT_TABLE_LOCK, true if read-only, false if read/write */
  int read_only;
  /* Added in version 0x302 */
  unsigned long long query_id;
};

/*
  AUDIT CLASS : DEBUG

  What a session does inside stored routines, for debuggers, profilers and the
  like.

  ATTACH asks if the plugin wants to debug a session. It occurs when a command
  of a session begins whose user has set debug_dap_cookie. The plugin sets
  *attach.wanted to 1 if so, and should only do that if check_cookie() says
  that the user has agreed. Then it gets the other events, until the command
  has ended. If it does not, it gets none of them.

  ENTER and LEAVE occur when the execution of a routine begins and ends, also
  when it ends in an error. An aggregate function is entered and left for each
  row and for its result.

  STATEMENT occurs before a statement of a routine is executed. The condition
  of an IF, ELSEIF, WHEN, WHILE or UNTIL, and a DECLARE with a DEFAULT, are
  statements here. line is the line where it starts, in the text that SHOW
  CREATE gives.

  RETURN occurs when a routine has executed a RETURN: its value is known and
  the routine has not ended yet. There is none for a RETURN which fails, for a
  procedure which reaches its end, nor for a routine in another language.

  RAISE occurs when an error or a warning is raised, in a routine or not.

  CONDITION occurs when a statement of a routine has failed, or has a warning
  which the routine handles, before the handler begins. An error which nothing
  handles occurs in each of the routines it goes through.

  VARIABLE occurs when a variable has been given a value, which may be the one
  it had: a variable, a field ("r.a") or an element ("a('k')") of a routine or
  its package, a user variable, or a system variable. It has the name only, and
  that also of a routine whose source the user may not see. Arguments which are
  passed to a routine are not told of: they are there at ENTER.

  RESET occurs when a client has reset its connection. The session variables,
  those of plugins too, have their defaults again.

  LOG occurs when the session has written a line to the error log. The server
  may hold any of its locks then, and also for RAISE: a plugin must only take
  note of these two, and call nothing. THDVAR() of the session can take a lock
  as well, so whatever decides if a session is of interest has to be known to
  the plugin already.

  The names in an event, and the text of its message, are those of a routine
  whose source the user of the session may not see, too. See source_visible: a
  message can have data in it, and the routine may have kept it from the user.

  A session has one plugin, the first which wants it, and holds that until the
  command has ended. So a plugin gets nothing of a routine which began before
  it was installed or before it wanted the session, and UNINSTALL PLUGIN takes
  effect when no session holds it any more: until then it gets its events as
  before. Sessions without a cookie have nothing to do with it, and neither
  have scheduled events and replication.

  The event is only valid during the call. A session has one event at a time:
  what a plugin does during an event raises no other.
*/

#define MARIADB_AUDIT_DEBUG_CLASS 16
#define MARIADB_AUDIT_DEBUG_CLASSMASK (1UL << MARIADB_AUDIT_DEBUG_CLASS)
#define MARIADB_AUDIT_DEBUG_ENTER     0
#define MARIADB_AUDIT_DEBUG_LEAVE     1
#define MARIADB_AUDIT_DEBUG_STATEMENT 2
#define MARIADB_AUDIT_DEBUG_CONDITION 3
#define MARIADB_AUDIT_DEBUG_RAISE     4
#define MARIADB_AUDIT_DEBUG_VARIABLE  5
#define MARIADB_AUDIT_DEBUG_LOG       6
#define MARIADB_AUDIT_DEBUG_RESET     7
#define MARIADB_AUDIT_DEBUG_RETURN    8
#define MARIADB_AUDIT_DEBUG_ATTACH    9

enum mariadb_audit_debug_level
{
  MARIADB_AUDIT_DEBUG_NOTE,
  MARIADB_AUDIT_DEBUG_WARNING,
  MARIADB_AUDIT_DEBUG_ERROR
};

enum mariadb_audit_debug_variable
{
  MARIADB_AUDIT_DEBUG_LOCAL,
  MARIADB_AUDIT_DEBUG_USER,
  MARIADB_AUDIT_DEBUG_SESSION,
  MARIADB_AUDIT_DEBUG_GLOBAL
};

struct mariadb_audit_debug_frame
{
  const char *routine_type;
  MYSQL_CONST_LEX_STRING database;
  MYSQL_CONST_LEX_STRING routine;
  MYSQL_CONST_LEX_STRING package;
  MYSQL_CONST_LEX_STRING language;
  unsigned int line;
  /* The user of the session may see its source, as with SHOW CREATE */
  int source_visible;
  /* It is executed with that user's own rights, and so are its callers */
  int own_rights;
  /* Those which can be seen at its line. 0 if the source is not visible */
  unsigned int variables;
};

struct mariadb_audit_debug_value
{
  MYSQL_CONST_LEX_STRING name;            /* these are all utf8mb4 */
  MYSQL_CONST_LEX_STRING type;
  MYSQL_CONST_LEX_STRING value;           /* empty for a ROW or an array */
  int is_null;
  unsigned int children;                  /* fields or elements it has */
};

enum mariadb_audit_debug_wait
{
  MARIADB_AUDIT_DEBUG_WOKEN,
  MARIADB_AUDIT_DEBUG_TIMEOUT,
  MARIADB_AUDIT_DEBUG_KILLED
};

#define MARIADB_AUDIT_DEBUG_SERVICES_VERSION 0x0101

/*
  What a plugin can do during an event which has may_block, in the thread
  which it is called in. Only wake() and check_cookie() are for other threads,
  at any time. The init() of a plugin of this class gets a pointer to these as
  its argument.

  Frame 0 is the routine which the event is about, 1 its caller, and so on. A
  path is the number of a variable, then the number of a field or an element
  in it, and so on; variables are in order from the innermost block. Functions
  which return an int return 0 for success, unless it says something else.
*/
struct mariadb_audit_debug_services
{
  /*
    MARIADB_AUDIT_DEBUG_SERVICES_VERSION of the server. Its low byte is raised
    when there are more functions, at the end, or more members in the union of
    the event, and the rest when anything else has changed. A plugin can be
    used if the rest is what it was built with, and the low byte not lower.
  */
  unsigned int version;
  int (*frame)(MYSQL_THD thd, unsigned int frame,
               struct mariadb_audit_debug_frame *to);
  /* What it gives is valid until the next call, or the end of the event */
  int (*variable)(MYSQL_THD thd, unsigned int frame,
                  const unsigned int *path, unsigned int path_length,
                  struct mariadb_audit_debug_value *to);
  /*
    The value is a text in utf8mb4. If it does not fit, the variable keeps the
    one it has. Only for a frame with source_visible and own_rights.
  */
  int (*set_variable)(MYSQL_THD thd, unsigned int frame,
                      const unsigned int *path, unsigned int path_length,
                      const char *value, size_t length, int is_null);
  /*
    The lines where a statement starts, ascending. Returns how many there are,
    which can be more than size.
  */
  unsigned int (*lines)(MYSQL_THD thd, unsigned int frame,
                        unsigned int *to, unsigned int size);
  /*
    The text which has these lines, as SHOW CREATE gives it: for a routine of
    a package, that of the package body. It is utf8mb4, and valid as long as
    what variable() gives. Only for a frame with source_visible.
  */
  int (*source)(MYSQL_THD thd, unsigned int frame,
                MYSQL_CONST_LEX_STRING *to);
  /*
    Let the session wait. Returns a mariadb_audit_debug_wait. It can be woken
    by a wake() which came before it. When it is KILLED the plugin must let
    the session go on, which ends the statement. The plugin must not hold a
    lock which it needs to call wake().
  */
  int (*wait)(MYSQL_THD thd, unsigned int milliseconds);
  /* Returns 1 if there is no such session */
  int (*wake)(unsigned long long thread_id);
  /*
    What the function which the event is about returns, at RETURN and at LEAVE.
    It has no name, and is valid as long as that of variable()
  */
  int (*return_value)(MYSQL_THD thd, struct mariadb_audit_debug_value *to);
  /*
    Has the user of a session agreed to be watched by whoever knows this? That
    is so when the session has set debug_dap_cookie to it, whether or not the
    plugin was there then. Returns 0 if it has, and 1 if it has another or
    none, or if there is no such session. For any thread at any time. VARIABLE
    tells when a session sets it again, and RESET when it has none any more.
  */
  int (*check_cookie)(unsigned long long thread_id, const char *cookie,
                      size_t length);
  /*
    A variable which is not a routine's, by its name without @; kind is a
    mariadb_audit_debug_variable. The value of a system variable is the text
    which SHOW VARIABLES gives, and it has no type. Returns 1 if there is
    none.
  */
  int (*other_variable)(MYSQL_THD thd, int kind, const char *name,
                        size_t length, struct mariadb_audit_debug_value *to);
  /*
    The names of all of them, in order. Returns how many there are, which can
    be more than size. They are valid as long as what variable() gives.
  */
  unsigned int (*variable_names)(MYSQL_THD thd, int kind,
                                 MYSQL_CONST_LEX_STRING *to,
                                 unsigned int size);
};

/*
  What does not apply to an event is NULL or 0. But the members of the union
  share their place: look at event_subclass first, and only use the one which
  is for that event. The others have none of them.
*/
struct mariadb_event_debug
{
  unsigned int event_subclass;
  /*
    The plugin may use the services, and let the session wait. Otherwise it
    must return at once
  */
  int may_block;
  unsigned long long thread_id;
  unsigned long long query_id;
  /* The routine */
  const char *routine_type;               /* "PROCEDURE", "TRIGGER", ... */
  MYSQL_CONST_LEX_STRING database;
  MYSQL_CONST_LEX_STRING routine;         /* empty for an anonymous block */
  /*
    If it is a routine of a package: the package, whose body has its source.
    The name of the routine is "package.routine" then
  */
  MYSQL_CONST_LEX_STRING package;
  MYSQL_CONST_LEX_STRING language;        /* "SQL", or its LANGUAGE */
  unsigned int line;
  unsigned int depth;                     /* 0 if no routine called it */
  /* As in mariadb_audit_debug_frame, and 0 when it is not known yet */
  int source_visible;
  int own_rights;
  /* This stays the last member, for new events can make it longer */
  union
  {
    /* CONDITION, RAISE */
    struct
    {
      unsigned int error_code;
      const char *sqlstate;
      int level;                          /* enum mariadb_audit_debug_level */
      MYSQL_CONST_LEX_STRING message;
      /* CONDITION: the routine has a handler for it */
      int handled;
    } condition;
    /* VARIABLE */
    struct
    {
      int kind;                           /* enum mariadb_audit_debug_variable */
      MYSQL_CONST_LEX_STRING name;
    } variable;
    /* LOG */
    struct
    {
      int level;                          /* enum mariadb_audit_debug_level */
      MYSQL_CONST_LEX_STRING message;
    } log;
    /* ATTACH */
    struct
    {
      int *wanted;                        /* set it to 1 to get the others */
    } attach;
  };
};

/*************************************************************************
  Here we define the descriptor structure, that is referred from
  st_mysql_plugin.

  release_thd() event occurs when the event class consumer is to be
  disassociated from the specified THD. This would typically occur
  before some operation which may require sleeping - such as when
  waiting for the next query from the client.
  
  event_notify() is invoked whenever an event occurs which is of any
  class for which the plugin has interest. The second argument
  indicates the specific event class and the third argument is data
  as required for that class.
  
  class_mask is an array of bits used to indicate what event classes
  that this plugin wants to receive.
*/

struct st_mysql_audit
{
  int interface_version;
  void (*release_thd)(MYSQL_THD);
  void (*event_notify)(MYSQL_THD, unsigned int, const void *);
  unsigned long class_mask[MYSQL_AUDIT_CLASS_MASK_SIZE];
};


#ifdef __cplusplus
}
#endif

#endif
