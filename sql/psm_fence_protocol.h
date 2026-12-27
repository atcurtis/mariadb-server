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

#ifndef PSM_FENCE_PROTOCOL_INCLUDED
#define PSM_FENCE_PROTOCOL_INCLUDED

/*
  The protocol between the server and a fence process (mariadbfmp), which
  runs the fenced routines of one language for one session at a time.

  A message on the channel is a little endian uint32, the length of what
  follows, then a uint8, the type, a uint64, the call id, and the body. The
  body is made by Psm_fence_writer and read by Psm_fence_reader. There is no
  framing beyond the length: a message goes on the Vio as it is.

  The call id tells which call a message belongs to. Calls nest on one
  thread (SQL of a routine calls another routine of the language), so the
  innermost call is always the one which reads; the id is there for a
  language whose own threads call back into the server.
*/

#include <my_global.h>
#include <mysql_time.h>
#include <violite.h>
#include <functional>
#include <string>
#include <mutex>

#define PSM_FENCE_PROTOCOL_VERSION 7

/*
  The messages, and their bodies. A variable is bytes, an option as on a
  command line, "--name=value": the name as the plugin declares it, without
  the plugin's prefix, and the value as SHOW VARIABLES gives it. The fence
  process parses them with my_getopt, as the server parses its command line,
  so a variable is set the way the server sets it. They are not on the
  fence process's own command line, which anyone can see with ps. An
  operation list is a uint32 count and that many operations, see
  Psm_fence_op.

  From the server; each gets a REPLY, except KILL:
  HELLO          uint32 protocol version, bytes lc_messages_dir, bytes the
                 language of the server's messages, bytes character_sets_dir,
                 bytes psm_fenced_cache_dir or for the server's own leader
                 psm_cache_dir, empty if the fmp has to have one, bytes
                 psm_library_dir, uint32 count,
                 variables (the plugin's global ones)
                 reply: uint64 psm_flags, bytes the language's name, uint8
                 has compile(), uint8 has close_session()
  SESSION        uint64 session, uint32 count, variables (its session ones)
  The other requests of a session start with uint64 session, uint32 count,
  the global variables changed since its last request, uint32 count, the
  session ones changed since then; after that:
  FIND, COMPILE  bytes the name or code, uint32 count, then for each
                 parameter bytes name, uint32 mode, bytes type, then uint32
                 count, and for each library of USING bytes db, bytes name,
                 bytes alias, bytes version
                 reply: uint64 handle
  LOAD_LIBRARY   uint8 op (enum_psm_library_op), bytes db, bytes name,
                 uint8 external, bytes body (the code, or the full path of
                 the file), bytes version
  EXECUTE        uint64 handle, uint8
                 is_function, uint8 no_sql, bytes routine_name, uint64
                 connection_id, uint32 session_status(), uint32 count, then
                 for each argument uint32
                 param_type(), a value (string or NULL: what val_string()
                 gives), then uint8 which numbers follow (Psm_fence_numbers)
                 and those: what val_integer() gives, as an integer value,
                 then what val_double() gives, as a real one. Only those
                 which can't warn are sent; the process asks VAL for the
                 others.
  RELEASE        uint64 handle
  CLOSE_SESSION  uint64 session, and no variables
  KILL           uint64 session, uint32 kill level

  From the fence process while a call runs; each gets a REPLY, except OPS
  and SQL_CLOSE:
  OPS_WAIT       an operation list, as OPS, whose last operation the routine
                 waits for, as it can fail where the process can't tell
                 (ROW_FIELD)
                 reply: uint32 1 if the last operation failed
  OPS            an operation list: what the routine did since the last
  SQL_OPEN       uint8 1 for the client library, uint64 client flags, uint32
                 collation
                 reply: uint64 the connection, and for the client library,
                 bytes server_version, uint8 1 if no database, bytes db,
                 uint64 thread_id, uint32 server_status
  SQL_COMMAND    uint64 the connection, bytes packet
                 reply: bytes the reply packets (when the result is 0), then
                 uint32 session_status() after the command: the routine's
                 own SQL is how the status changes while it runs
  SQL_CLOSE      uint64 the connection
  TIME_TO_SECONDS  a value (time)
                 reply: int64 seconds, uint64 microseconds
  SECONDS_TO_TIME  int64 seconds, uint64 microseconds
                 reply: a value (time)
  LIBRARY        bytes db, bytes name: psm_library() of the plugin, while
                 FIND, COMPILE or LOAD_LIBRARY waits (LOAD_LIBRARY has no
                 call)
                 reply: result 0, uint8 external, bytes body, bytes version;
                 or result 1 for a library which doesn't exist; or -1 after
                 an error, which the server keeps
  The fmp leader (mariadbfmp --leader), on its own channel, forks the fence
  processes and waits for them; the server asks it, one request at a time,
  and each gets a REPLY:
  HELLO          uint32 protocol version: the first request, which shows the
                 leader works
                 reply: uint32 0 if it is the leader's version, else 1
  SPAWN          bytes library, bytes plugin name, bytes the language's name
                 reply: uint32 0 (PSM_FENCE_SPAWNED), uint64 pid, and then
                 the server's end of
                 the new process's socket, passed apart from the message
                 (psm_fence_receive_fd()); or another Psm_fence_spawned and
                 no socket
  END            uint64 pid, uint32 psm_fence_kill_timeout: the server has
                 let the process go; the leader waits for it, and kills it
                 after the timeout
                 reply: uint32 0
  STATUS         uint64 pid: how a process ended, waited for at most 100 ms
                 reply: uint32 1 if it is known, uint32 its wait status

  VAL            uint8 what (Psm_fence_val), int32 the argument's index: the
                 routine reads it as EXECUTE didn't send it, or it isn't
                 there; the server reads it, with its warnings and errors
                 reply: for PSM_FENCE_VAL_NULL the result of val_null(), else
                 0 and the value

  REPLY          int32 result, what the request's reply has above, for a
                 request of a session (SESSION, FIND, COMPILE, EXECUTE,
                 RELEASE, LOAD_LIBRARY) a uint32 count and the session
                 variables whose values the plugin changed, except opaque
                 and read-only ones, then an operation list: messages, and
                 for EXECUTE the rest of what the routine did. A variable
                 set to NULL is "--name" with no value.
*/
enum Psm_fence_msg : uint8
{
  PSM_FENCE_HELLO= 1,
  PSM_FENCE_SESSION,
  PSM_FENCE_FIND,
  PSM_FENCE_COMPILE,
  PSM_FENCE_EXECUTE,
  PSM_FENCE_RELEASE,
  PSM_FENCE_CLOSE_SESSION,
  PSM_FENCE_KILL,
  PSM_FENCE_REPLY,
  PSM_FENCE_OPS,
  PSM_FENCE_SQL_OPEN,
  PSM_FENCE_SQL_COMMAND,
  PSM_FENCE_SQL_CLOSE,
  PSM_FENCE_TIME_TO_SECONDS,
  PSM_FENCE_SECONDS_TO_TIME,
  PSM_FENCE_VAL,
  PSM_FENCE_OPS_WAIT,
  PSM_FENCE_SPAWN,
  PSM_FENCE_END,
  PSM_FENCE_STATUS,
  PSM_FENCE_LOAD_LIBRARY,
  PSM_FENCE_LIBRARY
};

/* What SPAWN did */
enum Psm_fence_spawned : uint32
{
  PSM_FENCE_SPAWNED= 0,
  PSM_FENCE_SPAWN_FAILED,
  PSM_FENCE_SPAWN_REFUSED       // not a language of this leader
};

/* The numbers of an argument in EXECUTE */
enum Psm_fence_numbers : uint8
{
  PSM_FENCE_NUMBERS_NONE= 0,
  PSM_FENCE_NUMBERS_BOTH,       // an integer type: integer, then real
  PSM_FENCE_NUMBERS_REAL        // a real or decimal one: real
};

/* What VAL reads */
enum Psm_fence_val : uint8
{
  PSM_FENCE_VAL_NULL= 0,
  PSM_FENCE_VAL_INTEGER,
  PSM_FENCE_VAL_REAL
};

/*
  What a routine did, in order, which the server does again with the
  callbacks of the call's context. The callbacks which need no answer are
  not sent one by one, so a call with no SQL is one message each way.
*/
enum Psm_fence_op : uint8
{
  PSM_FENCE_OP_STORE= 1,        /* int32 idx, a value, uint32 precision */
  PSM_FENCE_OP_ROW_FIELD,       /* bytes title, uint32 type, size, precision */
  PSM_FENCE_OP_ROW_PREPARE,
  PSM_FENCE_OP_ROW_SEND,
  PSM_FENCE_OP_ROW_EOF,
  PSM_FENCE_OP_SET_ERROR,       /* uint32 nr, bytes sqlstate, bytes message */
  PSM_FENCE_OP_MESSAGE          /* uint32 nr, uint64 my_error() flags, bytes */
};

/* Which member of a Psm_fence_value holds the value */
enum Psm_fence_value_kind : uint8
{
  PSM_FENCE_VALUE_NULL= 0,
  PSM_FENCE_VALUE_INTEGER,
  PSM_FENCE_VALUE_REAL,
  PSM_FENCE_VALUE_TIME,
  PSM_FENCE_VALUE_STRING
};

/*
  An argument of a call, or a value the routine stores. type is the
  enum_field_types of the value, as param_type() gives it; kind says which
  member holds it, as the routine stored it (a DECIMAL can come as a string).
  A string read by Psm_fence_reader points into the message's body.
*/
struct Psm_fence_value
{
  Psm_fence_value_kind kind;
  int type;
  bool is_null;
  bool is_unsigned;
  long long integer;
  double real;
  MYSQL_TIME time;
  const char *str;
  size_t length;
  uint charset_number;
};

class Psm_fence_writer
{
  std::string m_buffer;
public:
  void u8(uint8 nr) { m_buffer.push_back((char) nr); }
  void u32(uint32 nr);
  void u64(uint64 nr);
  void i64(int64 nr) { u64((uint64) nr); }
  void f64(double nr);
  void bytes(const void *str, size_t length);
  void value(const Psm_fence_value &value);
  /* What another writer wrote, as it is */
  void raw(const std::string &data) { m_buffer.append(data); }
  const std::string &buffer() const { return m_buffer; }
};

/* Each read returns true if the body is too short or the field is bad */
class Psm_fence_reader
{
  const uchar *m_pos, *m_end;
  bool need(size_t length) const { return (size_t) (m_end - m_pos) < length; }
public:
  explicit Psm_fence_reader(const std::string &body)
   :m_pos((const uchar *) body.data()), m_end(m_pos + body.size()) {}
  bool u8(uint8 *nr);
  bool u32(uint32 *nr);
  bool u64(uint64 *nr);
  bool i64(int64 *nr) { return u64((uint64 *) nr); }
  bool f64(double *nr);
  bool bytes(const char **str, size_t *length);
  bool value(Psm_fence_value *value);
  bool at_end() const { return m_pos == m_end; }
};

/* One end of the channel */
class Psm_fence_channel
{
  Vio *m_vio;
  /* Not a mysql_mutex_t: mariadbfmp has no performance schema */
  std::mutex m_send_lock;
  std::function<bool()> m_stop;
public:
  explicit Psm_fence_channel(Vio *vio) :m_vio(vio) {}
  /*
    For the server's end, whose other end may stop answering in the middle
    of a message: a read or write waits in steps of a second, and gives up
    when stop() returns true. Without it, as in mariadbfmp, they wait as
    long as it takes. Returns true for an error.
  */
  bool set_stop(std::function<bool()> stop);
  /* Returns true if the message could not be written; several threads can */
  bool send(Psm_fence_msg type, uint64 call_id, const Psm_fence_writer &body);
  /*
    Waits at most timeout_ms (-1: no limit) for a message, then reads it
    whole. 0 ok, 1 timeout, -1 closed or error.
  */
  int receive(Psm_fence_msg *type, uint64 *call_id, std::string *body,
              int timeout_ms);
  Vio *vio() const { return m_vio; }
};

/*
  A socket pair for a fence process: parent is the server's end, child the
  socket for fd 3 of the child. Both are close-on-exec; dup2() to fd 3 gives
  the child one which is not. Returns true after an error (and on Windows,
  which has no fence processes yet).
*/
bool psm_fence_pair(Vio **parent, my_socket *child);

#ifndef _WIN32
/* socketpair(AF_UNIX, SOCK_STREAM) of sockets which are close-on-exec */
int psm_fence_socketpair(int fd[2]);

/*
  A file descriptor passed on a Unix socket, with one byte, as the leader
  gives the server a new process's socket. send returns true after an
  error; receive returns the descriptor, close-on-exec, or -1.
*/
bool psm_fence_send_fd(my_socket socket, int fd);
int psm_fence_receive_fd(my_socket socket);

/*
  The uid of the process at the other end of a Unix socket, as it was when
  the two were connected, or made as a pair. Returns true after an error.
*/
bool psm_fence_peer_uid(my_socket socket, uid_t *uid);

/* mariadbfmp doesn't run as root: is this it, by the real or effective uid */
inline bool psm_fence_is_root(uid_t real, uid_t effective)
{
  return real == 0 || effective == 0;
}
#endif

#endif
