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
  Fenced routines: the routines of a language run in a fence process,
  mariadbfmp, which loads the plugin's library and runs it for the server.
  A session has one fence process for each language it uses fenced, taken
  from a pool, or started; at the session's end it goes back to the pool.

  A call is one EXECUTE with the arguments, which the server reads with the
  context's val_xxx() callbacks, and its REPLY with what the routine did:
  stores, rows and errors, which the server does again with the context's
  callbacks, in order. While it waits, the fence process can ask for what
  needs an answer, SQL above all, which runs here on the session's thread
  as for a routine in the server. A routine of the same language called by
  that SQL is a nested request to the same process. See
  psm_fence_protocol.h for the messages, and extra/mariadbfmp for the
  other side.
*/

#include "mariadb.h"
#include "sql_class.h"
#include "sql_plugin.h"
#include "sql_locale.h"
#include "mysqld.h"
#include "psm_fence.h"
#include "psm_client.h"
#include "sp_external.h"
#include <mysql/plugin_psm.h>
#include <string>
#include <vector>
#if defined(__FreeBSD__)
#include <sys/sysctl.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

READ_ONLY_SYSVAR my_bool psm_fence;
READ_ONLY_SYSVAR char *psm_fence_program;
READ_ONLY_SYSVAR char *psm_fence_socket;
ulong psm_fence_pool_size, psm_fence_max_processes;
ulong psm_fence_wait_timeout, psm_fence_kill_timeout;
uint psm_fence_processes;

#ifdef _WIN32

/* Fence processes are not on Windows yet */

Psm_language *psm_fence_language(THD *, plugin_ref)
{
  my_error(ER_NOT_SUPPORTED_YET, MYF(0), "FENCED on Windows");
  return NULL;
}

void psm_fence_close_sessions(THD *) {}
ulonglong psm_fence_serial(Psm_language *) { return 0; }
void psm_fence_release_kept(THD *, plugin_ref, ulonglong, MYSQL_PSM_ROUTINE) {}
void psm_fence_trim_pool() {}
bool psm_fence_init() { return false; }
void psm_fence_start() { psm_fence= false; }
bool psm_fence_available() { return false; }
bool psm_fence_refused(plugin_ref) { return false; }
void psm_fence_end() {}

#else

#include "psm_fence_protocol.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <list>
#include <map>
#include <mutex>
#include <set>
#include <spawn.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <poll.h>

extern char **environ;

/* Options "--name=value" by name, see plugin_vars_to_options() */
typedef std::map<std::string, std::string> Psm_options;

static std::string option_name(const std::string &option)
{
  size_t eq= option.find('=');
  return option.substr(2, eq == std::string::npos ? std::string::npos
                                                  : eq - 2);
}


struct Psm_leader;

/* One fence process */

class Psm_fence_process
{
public:
  /* The one which started it, and waits for it */
  Psm_leader *leader;
  ulonglong connection;         // of the leader, see Psm_leader
  pid_t pid;
  Vio *vio;
  Psm_fence_channel *channel;
  /* What it runs, by which it is found in the pool */
  std::string plugin_name, library;
  /* The variables of the plugin, as it has them */
  Psm_options globals, session;
  /* The statement its requests are for, and how many are waiting */
  uint64 call_id;
  uint depth;
  /* It gets no more requests: it ended, broke the protocol or was killed */
  bool dead;
  /* The statement whose request waits for it: a KILL of it stops the wait */
  THD *waiting;
  Psm_fence_process *next;      // in the pool
  /* No other process has it: a handle is good only in the one which gave it */
  ulonglong serial;

  explicit Psm_fence_process(Psm_leader *leader_arg)
   :leader(leader_arg), connection(0), pid(0), vio(NULL), channel(NULL), call_id(0),
    depth(0), dead(false), waiting(NULL), next(NULL), serial(++last_serial) {}
  static std::atomic<ulonglong> last_serial;
  int request(THD *thd, uint64 session_id, Psm_fence_msg type,
              const Psm_fence_writer &w, MYSQL_PSM_CONTEXT context,
              std::string *reply);
  bool serve(THD *thd, Psm_fence_msg type, const std::string &body,
             MYSQL_PSM_CONTEXT context);
  bool serve_library(THD *thd, const std::string &body);
  void failed(const char *why);
  void ended();
  void send_kill(THD *thd, uint64 session_id);
  void stop(THD *thd, uint64 session_id);
  bool alive();
};


static std::mutex pool_lock;
static std::condition_variable pool_cond;
static Psm_fence_process *pool;         // idle ones


/*
  The process has ended, or broke the protocol: it gets no more requests,
  and goes when its session lets it go.
*/
void Psm_fence_process::failed(const char *why)
{
  if (!dead)
    my_printf_error(ER_UNKNOWN_ERROR, "The fence process of %s %s", MYF(0),
                    plugin_name.c_str(), why);
  dead= true;
}


/*
  A fmp leader (mariadbfmp --leader, extra/mariadbfmp/fmp_leader.cc). It
  forks the fence processes and waits for them, so that the server starts
  and waits for no process but the leader. One request at a time.

  The server starts one of its own, unless psm_fence_socket is set: then it
  starts none, and connects to those which others started on its sockets,
  maybe as other users. Such a leader can refuse a language, and the next in
  the list is asked. Only then: if it isn't there, or fails, another could
  run the language as a user whom the DBA didn't choose for it.
*/
struct Psm_leader
{
  const std::string path;       // of the socket; empty: the server's own
  /*
    For the connection and all to do with it: held while the leader is
    waited for, so it is waited for in turn, see lock_for()
  */
  std::timed_mutex lock;
  pid_t pid= 0;
  Vio *vio= NULL;
  Psm_fence_channel *channel= NULL;
  bool started= false;          // a start after the first is logged
  /* For what follows up to asked: never held for long */
  std::mutex state;
  /*
    The plugins it refused, by psm_plugin_key(): kept when the connection
    ends, until another leader has answered on the socket
  */
  std::set<std::string> refused;
  /*
    Counts those who answered: a pid, or a refusal, is only of the leader
    which said it. In a container the next can have the same pids.
  */
  ulonglong connection= 0;
  bool same_user= false;        // logged for this connection
  /*
    When one didn't answer: it is not tried again for a while, in which what
    it refused is run by the next. silent is after the full time, and then
    the rest is an error at once; not_soon also when a KILL ended the wait.
  */
  std::chrono::steady_clock::time_point silent, not_soon;
  /* When the request which waits for it was sent, and for whom */
  std::chrono::steady_clock::time_point asked;
  THD *asker= NULL;

  explicit Psm_leader(const std::string &path_arg) :path(path_arg) {}
  bool own() const { return path.empty(); }
  bool gives_up() const;
  bool lock_for(THD *thd);
  void no_answer();
  static bool lately(const std::chrono::steady_clock::time_point &when);
  int spawn();
  int connect();
  int start();
  void stop();
  bool refuses(THD *thd, const std::string &plugin, bool *failed);
  void unavailable(int error) const;
  bool check_user(int fd);
};

/* In the order in which they are asked; made at the server's start */
static std::list<Psm_leader> leaders;
/*
  psm_fence is on, and the server's own leader answered at its start, or
  psm_fence_socket is set
*/
static bool fence_available;

/* How long a new leader has to answer HELLO, in milliseconds */
static const int leader_hello_timeout= 10000;

/* What start() returns but 0 and an errno */
static const int LEADER_SILENT= -1, LEADER_OTHER_VERSION= -2;

/*
  A leader which doesn't answer is let go, as one which ended: after
  leader_hello_timeout, or after a second if the statement which asks was
  killed (to let it go sooner would end every session's processes for one
  KILL, as they are its children).
*/
bool Psm_leader::gives_up() const
{
  auto waited= std::chrono::steady_clock::now() - asked;
  return waited > std::chrono::milliseconds(leader_hello_timeout) ||
         (asker && asker->killed && waited > std::chrono::seconds(1));
}


/*
  Its lock, for a statement: true, without it, if that was killed. NULL is
  for what has to be said to the leader in any case.
*/
bool Psm_leader::lock_for(THD *thd)
{
  while (!lock.try_lock_for(std::chrono::milliseconds(100)))
    if (thd && thd->killed)
      return true;
  return false;
}


/* It was waited for, as gives_up() says */
void Psm_leader::no_answer()
{
  auto now= std::chrono::steady_clock::now();
  std::lock_guard<std::mutex> guard(state);
  not_soon= now;
  if (now - asked > std::chrono::milliseconds(leader_hello_timeout))
    silent= now;
}


bool Psm_leader::lately(const std::chrono::steady_clock::time_point &when)
{
  return when.time_since_epoch().count() &&
         std::chrono::steady_clock::now() - when <
         std::chrono::milliseconds(leader_hello_timeout);
}


/*
  Starts the server's own leader: 0 or an errno. fd 0 is its socket. The
  server's threads block signals, which a child has as they were, so they
  are given back.
*/
int Psm_leader::spawn()
{
  Vio *parent;
  my_socket child;
  posix_spawn_file_actions_t actions;
  posix_spawnattr_t attr;
  sigset_t none, all;

  if (!psm_fence_program || !*psm_fence_program)
    return ENOENT;
  if (psm_fence_pair(&parent, &child))
    return errno ? errno : EMFILE;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_adddup2(&actions, child, 0);
#if defined(__GLIBC__) && (__GLIBC__ > 2 || __GLIBC_MINOR__ >= 34)
  posix_spawn_file_actions_addclosefrom_np(&actions, 4);
#endif
  posix_spawnattr_init(&attr);
  sigemptyset(&none);
  sigfillset(&all);
  posix_spawnattr_setsigmask(&attr, &none);
  posix_spawnattr_setsigdefault(&attr, &all);
  posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGMASK |
                                  POSIX_SPAWN_SETSIGDEF);
  /* It loads what the server says, which others don't */
  char *argv[]= { (char *) "mariadbfmp", (char *) "--leader",
                  (char *) "--trust-server", NULL };
  int error= posix_spawn(&pid, psm_fence_program, &actions, &attr,
                         argv, environ);
  posix_spawn_file_actions_destroy(&actions);
  posix_spawnattr_destroy(&attr);
  close(child);
  if (error)
  {
    pid= 0;
    vio_delete(parent);
    return error;
  }
  vio= parent;
  return 0;
}


/*
  Connects to the leader on the socket: 0, an errno, or LEADER_SILENT. It
  doesn't block, so that a KILL ends the wait for one which accepts nothing.
*/
int Psm_leader::connect()
{
  struct sockaddr_un address;
  int fd, error;
  memset(&address, 0, sizeof(address));
  address.sun_family= AF_UNIX;
  memcpy(address.sun_path, path.data(), path.size());   // see make_leaders()
  for (;;)
  {
    if ((fd= socket(AF_UNIX, SOCK_STREAM, 0)) < 0)
      return errno;
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    int flags= fcntl(fd, F_GETFL);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    error= ::connect(fd, (struct sockaddr *) &address, sizeof(address)) ?
           errno : 0;
    while (error == EINPROGRESS || error == EINTR)
    {
      struct pollfd ready= { fd, POLLOUT, 0 };
      socklen_t length= sizeof(error);
      if (poll(&ready, 1, 100) > 0)
      {
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &length))
          error= errno;
      }
      else if (gives_up())
        error= ETIMEDOUT;
    }
    if (!error)
    {
      fcntl(fd, F_SETFL, flags);
      break;
    }
    close(fd);
    /* On Linux: more wait to be accepted than may */
    if (error != EAGAIN)
      return error == ETIMEDOUT ? LEADER_SILENT : error;
    if (gives_up())
      return LEADER_SILENT;
    my_sleep(50000);
  }
  if (!(vio= vio_new(fd, VIO_TYPE_SOCKET, 0)))
  {
    close(fd);
    return ENOMEM;
  }
  return 0;
}


/*
  Starts the leader or connects to it, under its lock: 0, an errno, or
  LEADER_SILENT when it didn't answer HELLO, so it is not a working
  mariadbfmp, or LEADER_OTHER_VERSION when it is one of another server.
*/
int Psm_leader::start()
{
  asked= std::chrono::steady_clock::now();
  if (int error= own() ? spawn() : connect())
  {
    if (error == LEADER_SILENT)
      no_answer();
    return error;
  }
  channel= new Psm_fence_channel(vio);
  if (channel->set_stop([this]() { return gives_up(); }))
  {
    stop();
    return LEADER_SILENT;
  }

  Psm_fence_writer hello;
  Psm_fence_msg type;
  uint64 id;
  std::string reply;
  uint32 rc= 1;
  int received= -1;
  hello.u32(PSM_FENCE_PROTOCOL_VERSION);
  asked= std::chrono::steady_clock::now();
  if (!channel->send(PSM_FENCE_HELLO, 0, hello))
    while ((received= channel->receive(&type, &id, &reply, 100)) == 1 &&
           !gives_up())
    {}
  if (received || type != PSM_FENCE_REPLY ||
      Psm_fence_reader(reply).u32(&rc) || rc)
  {
    if (received == 1)
      no_answer();
    stop();
    return !received && type == PSM_FENCE_REPLY && rc == 1 ?
           LEADER_OTHER_VERSION : LEADER_SILENT;
  }
  {
    std::lock_guard<std::mutex> guard(state);
    refused.clear();
    connection++;
    same_user= false;
    silent= not_soon= std::chrono::steady_clock::time_point();
  }
  if (started && own())
    sql_print_information("The fmp leader %s is started again",
                          psm_fence_program);
  else if (started)
    sql_print_information("The fmp on %s has answered again", path.c_str());
  started= true;
  return 0;
}


/*
  The leader's end, under its lock: its socket closes, so it ends, after
  giving its children 2 seconds; the server's own is killed if it hasn't
  after 3
*/
void Psm_leader::stop()
{
  delete channel;
  channel= NULL;
  if (vio)
    vio_delete(vio);
  vio= NULL;
  if (pid)
  {
    int status;
    ulonglong deadline= my_interval_timer() + 3000000000ULL;
    while (waitpid(pid, &status, WNOHANG) == 0)
    {
      if (my_interval_timer() >= deadline)
      {
        kill(pid, SIGKILL);
        waitpid(pid, &status, 0);
        break;
      }
      my_sleep(10000);
    }
  }
  pid= 0;
}


/* Whom a plugin is for a leader: by its name and its library's */
static std::string psm_plugin_key(const std::string &name,
                                  const std::string &library)
{
  return name + '\0' + library;
}


/* The error for a leader which start() couldn't get */
void Psm_leader::unavailable(int error) const
{
  if (error > 0 && own())
    my_printf_error(ER_UNKNOWN_ERROR, "Can't start the fence program %s "
                    "(errno: %d)", MYF(0), psm_fence_program, error);
  else if (error > 0)
    my_printf_error(ER_UNKNOWN_ERROR, "Can't connect to the fmp on %s "
                    "(errno: %d)", MYF(0), path.c_str(), error);
  else if (own())
    my_printf_error(ER_UNKNOWN_ERROR, "The fmp leader can't start a fence "
                    "process", MYF(0));
  else
    my_printf_error(ER_UNKNOWN_ERROR, "The fmp on %s %s", MYF(0),
                    path.c_str(), error == LEADER_OTHER_VERSION ?
                    "is of another version" : "does not answer");
}


/*
  Whether a leader on a socket is passed over for a plugin, as it refused
  it. The connection is looked at, and made again if it ended: another
  leader may be there, which has other languages. If none is, what the last
  one refused goes on to the next, and it is an error for the rest: *failed.
  What it refused doesn't wait for it while others do.
*/
bool Psm_leader::refuses(THD *thd, const std::string &plugin, bool *failed)
{
  bool known, wait= true;
  {
    std::lock_guard<std::mutex> guard(state);
    known= refused.count(plugin);
    if (known ? lately(not_soon) : lately(silent))
      wait= false;
  }
  if (!wait || (known && !lock.try_lock()))
  {
    if (!known)
    {
      *failed= true;
      unavailable(LEADER_SILENT);
    }
    return known;
  }
  if (!known && lock_for(thd))
  {
    *failed= true;
    thd->send_kill_message();
    return false;
  }
  std::lock_guard<std::timed_mutex> guard(lock, std::adopt_lock);
  asker= thd;
  /* Between requests it has nothing to say: this is the connection's end */
  if (channel && vio_io_wait(vio, VIO_IO_EVENT_READ, 0) != 0)
    stop();
  {
    std::lock_guard<std::mutex> state_guard(state);
    known= refused.count(plugin);
    /* Found out by the one who was waited for */
    wait= !lately(silent);
  }
  if (channel)
    return known;
  int error= wait ? start() : LEADER_SILENT;
  if (!error)
    return false;               // what it refuses is not known yet
  if (known && !thd->killed)
    return true;
  *failed= true;
  if (thd->killed)
    thd->send_kill_message();
  else
    unavailable(error);
  return false;
}


/*
  The user of a process which a leader on a socket started, from the
  socket it passed: that of the connection can be who listened for it, as
  systemd. True after an error, as for root, whom a DBA who set
  psm_fence_socket can't have meant.
*/
bool Psm_leader::check_user(int fd)
{
  uid_t uid;
  if (psm_fence_peer_uid(fd, &uid))
  {
    my_printf_error(ER_UNKNOWN_ERROR, "The user of the fmp on %s is not "
                    "known (errno: %d)", MYF(0), path.c_str(), errno);
    return true;
  }
  if (uid == 0)
  {
    my_printf_error(ER_UNKNOWN_ERROR, "The fmp on %s runs as root", MYF(0),
                    path.c_str());
    return true;
  }
  std::lock_guard<std::mutex> guard(state);
  if (uid == geteuid() && !same_user)
  {
    same_user= true;
    sql_print_warning("The fmp on %s runs as the server's user, so fenced "
                      "routines can do what the server can", path.c_str());
  }
  return false;
}


/*
  A request of the leader, and its reply; for SPAWN, *fd is the socket the
  leader passes. A leader which has ended is waited for, and a SPAWN is
  tried again with a new one. Returns true when there was no answer; then
  *error is what its start returned, if it failed. *connection is the one it
  is for, or for SPAWN is set to the one which answered.
*/
static bool ask_leader(Psm_leader *leader, Psm_fence_msg type,
                       const Psm_fence_writer &w, ulonglong *connection,
                       std::string *reply, int *fd, int *error)
{
  /* An END is said also for a statement which was killed */
  if (leader->lock_for(type == PSM_FENCE_END ? NULL : current_thd))
    return true;
  std::lock_guard<std::timed_mutex> guard(leader->lock, std::adopt_lock);
  leader->asker= current_thd;
  /* Its processes ended with it, and the pid can be another's now */
  if (type != PSM_FENCE_SPAWN && *connection != leader->connection)
    return true;
  for (int tries= 0; tries < 2; tries++)
  {
    if (!leader->channel)
    {
      if (type != PSM_FENCE_SPAWN || !fence_available)
        return true;
      if (int e= !leader->own() && leader->lately(leader->silent) ?
                 LEADER_SILENT : leader->start())
      {
        if (error)
          *error= e;
        return true;
      }
    }
    Psm_fence_msg got;
    uint64 id;
    int received= -1;
    leader->asked= std::chrono::steady_clock::now();
    if (!leader->channel->send(type, 0, w))
      while ((received= leader->channel->receive(&got, &id, reply,
                                                   100)) == 1 &&
             !leader->gives_up())
      {}
    if (type == PSM_FENCE_SPAWN)
      *connection= leader->connection;
    if (!received && got == PSM_FENCE_REPLY)
    {
      Psm_fence_reader r(*reply);
      uint32 rc;
      if (type != PSM_FENCE_SPAWN || r.u32(&rc) || rc ||
          (*fd= psm_fence_receive_fd(vio_fd(leader->vio))) >= 0)
        return false;
    }
    if (received == 1)
      leader->no_answer();
    leader->stop();
    /* Not again for a statement which was killed */
    if (type != PSM_FENCE_SPAWN || (leader->asker && leader->asker->killed))
      return true;
  }
  return true;
}


/*
  Its end: the socket closes, so the process ends; the leader waits for it,
  and kills it if it doesn't. stop_process() is for one which was never
  counted as started, see acquire_process(); end_process() for the others,
  which are then no longer counted in psm_fence_processes.
*/
static void stop_process(Psm_fence_process *process)
{
  delete process->channel;
  if (process->vio)
    vio_delete(process->vio);
  if (process->pid)
  {
    Psm_fence_writer w;
    std::string reply;
    w.u64((uint64) process->pid);
    w.u32((uint32) psm_fence_kill_timeout);
    ask_leader(process->leader, PSM_FENCE_END, w, &process->connection,
               &reply, NULL, NULL);
  }
  delete process;
}


static void end_process(Psm_fence_process *process)
{
  stop_process(process);
  std::lock_guard<std::mutex> guard(pool_lock);
  psm_fence_processes--;
  pool_cond.notify_all();
}


/*
  Between requests: has it ended, or sent what nobody asked for? Its
  socket says. Then it gets no more requests.
*/
bool Psm_fence_process::alive()
{
  if (!dead && vio_io_wait(vio, VIO_IO_EVENT_READ, 0) != 0)
    dead= true;
  return !dead;
}


/*
  Its socket closed during a request: the process has ended, or is about to,
  and how is said, as far as the leader knows it at once.
*/
void Psm_fence_process::ended()
{
  uint32 known= 0, status= 0;
  if (!dead && pid)
  {
    Psm_fence_writer w;
    std::string reply;
    w.u64((uint64) pid);
    if (!ask_leader(leader, PSM_FENCE_STATUS, w, &connection, &reply, NULL,
                    NULL))
    {
      Psm_fence_reader r(reply);
      if (r.u32(&known) || r.u32(&status))
        known= 0;
    }
  }
  if (!dead)
  {
    char text[160];
    int how= (int) status;
    if (known && WIFSIGNALED(how))
      my_snprintf(text, sizeof(text), "the fence process of %s ended "
                  "(signal %d)", plugin_name.c_str(), WTERMSIG(how));
    else if (known)
      my_snprintf(text, sizeof(text), "the fence process of %s ended "
                  "(exit status %d)", plugin_name.c_str(), WEXITSTATUS(how));
    else
      my_snprintf(text, sizeof(text), "the fence process of %s ended",
                  plugin_name.c_str());
    my_error(ER_ERROR_WHEN_EXECUTING_COMMAND, MYF(0), plugin_name.c_str(),
             text);
  }
  dead= true;
}


/* The plugin in the process sees the statement killed */
void Psm_fence_process::send_kill(THD *thd, uint64 session_id)
{
  Psm_fence_writer k;
  k.u64(session_id);
  k.u32((uint32) thd_kill_level(thd));
  channel->send(PSM_FENCE_KILL, call_id, k);    // if it fails, it is gone
}


/*
  The statement is killed: the process is told, and gets nothing more; it
  is let go (end_process()) and killed if it doesn't end. The call fails as
  killed at once.
*/
void Psm_fence_process::stop(THD *thd, uint64 session_id)
{
  send_kill(thd, session_id);
  dead= true;
  if (!thd->is_error())
    thd->send_kill_message();
}


static void write_options(Psm_fence_writer *w,
                          const std::vector<const std::string *> &options)
{
  w->u32((uint32) options.size());
  for (const std::string *option : options)
    w->bytes(option->data(), option->size());
}


/*
  Those of the plugin's variables, global or of the session, whose values
  are not those the process has
*/
static void changed_options(THD *thd, st_plugin_int *plugin, bool session,
                            Psm_options *known, Psm_fence_writer *w)
{
  std::vector<std::string> now;
  std::vector<const std::string *> changed;
  plugin_vars_to_options(thd, plugin, session, &now);
  for (const std::string &option : now)
  {
    std::string &old= (*known)[option_name(option)];
    if (old != option)
    {
      old= option;
      changed.push_back(&old);
    }
  }
  write_options(w, changed);
}


/*
  What the routine did, done again with the context's callbacks. True if
  one of them failed; the rest is done nevertheless, as the routine went
  on. Messages are reported as the plugin reported them. *last_failed, if
  given, is whether the last one failed.
*/
static bool replay(Psm_fence_reader *r, MYSQL_PSM_CONTEXT context,
                   bool *bad, bool *last_failed= NULL)
{
  uint32 count;
  bool failed= false;
  if (r->u32(&count))
    return *bad= true;
  for (uint32 i= 0; i < count; i++)
  {
    uint8 op;
    bool op_failed= false;
    if (r->u8(&op))
      return *bad= true;
    if (op != PSM_FENCE_OP_MESSAGE && !context)
      return *bad= true;
    switch (op) {
    case PSM_FENCE_OP_STORE:
    {
      uint32 idx, precision;
      Psm_fence_value v;
      if (r->u32(&idx) || r->value(&v) || r->u32(&precision))
        return *bad= true;
      const st_mysql_psmcallbacks *cb= context->cb;
      int rc;
      switch (v.kind) {
      case PSM_FENCE_VALUE_NULL:
        rc= cb->store_null(context, (int) idx);
        break;
      case PSM_FENCE_VALUE_STRING:
      {
        CHARSET_INFO *cs= NULL;
        if (v.charset_number &&
            !(cs= get_charset(v.charset_number, MYF(0))))
          cs= &my_charset_bin;
        rc= cb->store_string(context, (int) idx, v.str, v.length, cs);
        break;
      }
      case PSM_FENCE_VALUE_REAL:
        rc= cb->store_double(context, (int) idx, v.real, (int) precision);
        break;
      case PSM_FENCE_VALUE_INTEGER:
        rc= cb->store_integer(context, (int) idx, v.integer, v.is_unsigned);
        break;
      default:
        rc= cb->store_time(context, (int) idx, &v.time);
        break;
      }
      op_failed= rc != 0;
      break;
    }
    case PSM_FENCE_OP_ROW_FIELD:
    {
      const char *title;
      size_t length;
      uint32 type, size, precision;
      if (r->bytes(&title, &length) || r->u32(&type) || r->u32(&size) ||
          r->u32(&precision))
        return *bad= true;
      std::string t(title, length);
      op_failed= context->cb->row_field(context, t.c_str(), (int) type, size,
                                      precision) != 0;
      break;
    }
    case PSM_FENCE_OP_ROW_PREPARE:
      op_failed= context->cb->row_prepare(context) != 0;
      break;
    case PSM_FENCE_OP_ROW_SEND:
      op_failed= context->cb->row_send(context) != 0;
      break;
    case PSM_FENCE_OP_ROW_EOF:
      op_failed= context->cb->row_send_eof(context) != 0;
      break;
    case PSM_FENCE_OP_SET_ERROR:
    {
      uint32 nr;
      const char *state, *message;
      size_t state_length, message_length;
      if (r->u32(&nr) || r->bytes(&state, &state_length) ||
          r->bytes(&message, &message_length))
        return *bad= true;
      std::string s(state, state_length), m(message, message_length);
      op_failed= context->cb->set_error(context, nr, s.c_str(), m.c_str()) != 0;
      break;
    }
    case PSM_FENCE_OP_MESSAGE:
    {
      uint32 nr;
      uint64 flags;
      const char *text;
      size_t length;
      if (r->u32(&nr) || r->u64(&flags) || r->bytes(&text, &length))
        return *bad= true;
      my_printf_error(nr, "%.*s", MYF(flags), (int) length, text);
      break;
    }
    default:
      return *bad= true;
    }
    failed|= op_failed;
    if (last_failed)
      *last_failed= op_failed;
  }
  return failed;
}


/*
  LIBRARY: psm_library() of the plugin, for the language whose request
  waits (psm_library_caller). It needs no call: CREATE LIBRARY has none.
*/
bool Psm_fence_process::serve_library(THD *thd, const std::string &body)
{
  Psm_fence_reader r(body);
  Psm_fence_writer w;
  const char *db, *name;
  size_t db_length, name_length;
  st_mysql_psm_library library;
  if (r.bytes(&db, &db_length) || r.bytes(&name, &name_length) ||
      !r.at_end())
    return true;
  int rc= psm_library(thd, db, db_length, name, name_length, &library);
  w.u32((uint32) rc);
  if (!rc)
  {
    w.u8(library.external);
    w.bytes(library.body, library.body_length);
    w.bytes(library.version, library.version_length);
  }
  if (!dead && channel->send(PSM_FENCE_REPLY, call_id, w))
    ended();
  return false;
}


/* A request of the process while a call waits, answered at once */
bool Psm_fence_process::serve(THD *thd, Psm_fence_msg type,
                              const std::string &body,
                              MYSQL_PSM_CONTEXT context)
{
  Psm_fence_reader r(body);
  Psm_fence_writer w;
  bool bad= false;
  const st_mysql_psmcallbacks *cb= context->cb;

  switch (type) {
  case PSM_FENCE_OPS:
    replay(&r, context, &bad);
    return bad || !r.at_end();
  case PSM_FENCE_SQL_OPEN:
  {
    uint8 client;
    uint64 flags;
    uint32 collation;
    MYSQL_PSM_SQL sql;
    if (r.u8(&client) || r.u64(&flags) || r.u32(&collation))
      return true;
    if (client)
    {
      unsigned long long id;
      Psm_client_info info;
      int rc= psm_client_open(flags, collation, &id, &info);
      w.u32((uint32) rc);
      if (!rc)
      {
        w.u64(id);
        w.bytes(info.server_version, strlen(info.server_version));
        w.u8(info.db ? 0 : 1);
        w.bytes(info.db ? info.db : "", info.db ? strlen(info.db) : 0);
        w.u64(info.thread_id);
        w.u32(info.server_status);
      }
    }
    else
    {
      int rc= cb->sql_open(context, flags, collation, &sql);
      w.u32((uint32) rc);
      if (!rc)
        w.u64((uint64) sql);
    }
    break;
  }
  case PSM_FENCE_SQL_COMMAND:
  {
    uint64 sql;
    const char *packet;
    size_t length;
    const uchar *reply= NULL;
    size_t reply_length= 0;
    if (r.u64(&sql) || r.bytes(&packet, &length))
      return true;
    int rc= cb->sql_command(context, (MYSQL_PSM_SQL) sql,
                            (const uchar *) packet, length, &reply,
                            &reply_length);
    w.u32((uint32) rc);
    if (!rc)
      w.bytes(reply, reply_length);
    w.u32(cb->session_status(context));
    break;
  }
  case PSM_FENCE_SQL_CLOSE:
  {
    uint64 sql;
    if (r.u64(&sql))
      return true;
    cb->sql_close(context, (MYSQL_PSM_SQL) sql);
    return false;                               // no reply
  }
  case PSM_FENCE_TIME_TO_SECONDS:
  {
    Psm_fence_value v;
    long long seconds= 0;
    unsigned long microseconds= 0;
    if (r.value(&v) || v.kind != PSM_FENCE_VALUE_TIME)
      return true;
    int rc= cb->time_to_seconds(context, &v.time, &seconds, &microseconds);
    w.u32((uint32) rc);
    if (!rc)
    {
      w.i64(seconds);
      w.u64(microseconds);
    }
    break;
  }
  case PSM_FENCE_SECONDS_TO_TIME:
  {
    int64 seconds;
    uint64 microseconds;
    Psm_fence_value v;
    if (r.i64(&seconds) || r.u64(&microseconds))
      return true;
    memset((void *) &v, 0, sizeof(v));
    v.kind= PSM_FENCE_VALUE_TIME;
    int rc= cb->seconds_to_time(context, seconds,
                                (unsigned long) microseconds, &v.time);
    w.u32((uint32) rc);
    if (!rc)
      w.value(v);
    break;
  }
  case PSM_FENCE_OPS_WAIT:
  {
    bool last_failed= false;
    replay(&r, context, &bad, &last_failed);
    if (bad || !r.at_end())
      return true;
    w.u32(last_failed ? 1 : 0);
    break;
  }
  case PSM_FENCE_VAL:
  {
    uint8 what;
    uint32 idx;
    Psm_fence_value v;
    if (r.u8(&what) || r.u32(&idx))
      return true;
    memset((void *) &v, 0, sizeof(v));
    if (what == PSM_FENCE_VAL_NULL)
      w.u32((uint32) cb->val_null(context, (int) (int32) idx));
    else if (what == PSM_FENCE_VAL_INTEGER)
    {
      v.kind= PSM_FENCE_VALUE_INTEGER;
      v.integer= cb->val_integer(context, (int) (int32) idx);
      w.u32(0);
      w.value(v);
    }
    else if (what == PSM_FENCE_VAL_REAL)
    {
      v.kind= PSM_FENCE_VALUE_REAL;
      v.real= cb->val_double(context, (int) (int32) idx);
      w.u32(0);
      w.value(v);
    }
    else
      return true;
    break;
  }
  default:
    return true;
  }
  /* The process may have been let go meanwhile, by a call in the SQL */
  if (!dead && channel->send(PSM_FENCE_REPLY, call_id, w))
    ended();
  return false;
}


/*
  Sends a request and waits for its reply, which is returned in *reply;
  the result is the reply's, or -1 when the process failed. Meanwhile the
  process's requests for the call (context) are served; for a request of no
  call, context is NULL and none may come. A KILL of the statement stops the
  process (stop()), except in a release or the session's end, which are let
  finish as when not fenced: the KILL is passed on, for the plugin to see.
*/
int Psm_fence_process::request(THD *thd, uint64 session_id,
                               Psm_fence_msg type, const Psm_fence_writer &w,
                               MYSQL_PSM_CONTEXT context, std::string *reply)
{
  bool killable= type != PSM_FENCE_RELEASE &&
                 type != PSM_FENCE_CLOSE_SESSION;
  bool kill_sent= false;
  if (dead)
  {
    failed("has ended");
    return -1;
  }
  /* A request of no other request is for a new statement */
  if (!depth)
    call_id++;
  depth++;
  THD *outer= waiting;
  waiting= thd;
  int rc= -1;
  /* One cut short by a KILL stops the process, as a KILL between messages */
  if (channel->send(type, call_id, w))
  {
    if (thd->killed)
      stop(thd, session_id);
    else
      ended();
  }
  while (!dead)
  {
    Psm_fence_msg got;
    uint64 id;
    std::string body;
    if (killable && thd->killed)
    {
      stop(thd, session_id);
      break;
    }
    if (thd->killed && !kill_sent)
    {
      send_kill(thd, session_id);
      kill_sent= true;
    }
    int wait= channel->receive(&got, &id, &body, 100);
    if (wait == 1)
      continue;
    if (wait < 0)
    {
      if (thd->killed && !dead)
        stop(thd, session_id);
      else
        ended();
      break;
    }
    if (got == PSM_FENCE_REPLY)
    {
      uint32 result;
      Psm_fence_reader r(body);
      if (r.u32(&result))
      {
        failed("broke the protocol");
        break;
      }
      rc= (int) result;
      *reply= std::move(body);
      break;
    }
    if (got == PSM_FENCE_LIBRARY ? serve_library(thd, body)
                                 : !context || serve(thd, got, body, context))
      failed("broke the protocol");
  }
  waiting= outer;
  depth--;
  return dead ? -1 : rc;
}


/*
  Starts a process for the plugin: then HELLO. NULL after an error, or with
  *refused, without one, when the leader refuses the plugin.
*/

static Psm_fence_process *start_process(THD *thd, plugin_ref plugin,
                                        Psm_leader *leader, bool *refused)
{
  st_plugin_int *p= plugin_ref_to_int(plugin);
  Psm_fence_process *process;

  if (!p->plugin_dl)
  {
    my_error(ER_WRONG_USAGE, MYF(0), "FENCED", "a language built into the server");
    return NULL;
  }
  if (!(process= new (std::nothrow) Psm_fence_process(leader)))
    return NULL;
  process->plugin_name.assign(p->name.str, p->name.length);
  process->library.assign(opt_plugin_dir);
  process->library+= FN_LIBCHAR;
  process->library.append(p->plugin_dl->dl.str, p->plugin_dl->dl.length);

  /* The leader forks it, and passes its socket */
  Psm_fence_writer spawn;
  std::string spawned;
  int fd= -1, error= 0;
  uint32 rc= PSM_FENCE_SPAWN_FAILED;
  uint64 pid;
  spawn.bytes(process->library.data(), process->library.size());
  spawn.bytes(process->plugin_name.data(), process->plugin_name.size());
  const char *of= ((const st_mysql_psmlanguage *)
                   plugin_decl(plugin)->info)->language;
  if (!of)
    of= process->plugin_name.c_str();
  spawn.bytes(of, strlen(of));
  bool no_answer= ask_leader(leader, PSM_FENCE_SPAWN, spawn,
                             &process->connection, &spawned, &fd, &error);
  Psm_fence_reader r(spawned);
  if (no_answer || r.u32(&rc) || rc || r.u64(&pid) || fd < 0 ||
      !(process->vio= vio_new(fd, VIO_TYPE_SOCKET, 0)))
  {
    if (fd >= 0)
      close(fd);
    std::string key= psm_plugin_key(process->plugin_name, process->library);
    std::string name= process->plugin_name;
    ulonglong connection= process->connection;
    delete process;
    /* The leader was let go for a statement which was killed */
    if (no_answer && thd->killed)
      thd->send_kill_message();
    else if (no_answer)
      leader->unavailable(error ? error : LEADER_SILENT);
    else if (rc == PSM_FENCE_SPAWN_REFUSED && !leader->own())
    {
      std::lock_guard<std::mutex> guard(leader->state);
      /* Another may be there since, which has it: asked the next time */
      if (leader->connection == connection &&
          leader->refused.insert(key).second)
        sql_print_information("The fmp on %s doesn't run LANGUAGE %s",
                              leader->path.c_str(), name.c_str());
      *refused= true;
    }
    else if (leader->own())
      leader->unavailable(LEADER_SILENT);
    else
      my_printf_error(ER_UNKNOWN_ERROR, "The fmp on %s can't start a fence "
                      "process", MYF(0), leader->path.c_str());
    return NULL;
  }
  process->pid= (pid_t) pid;
  process->channel= new Psm_fence_channel(process->vio);
  if (!leader->own() && leader->check_user(fd))
  {
    stop_process(process);
    return NULL;
  }
  if (process->channel->set_stop([process]() {
        return process->waiting && process->waiting->killed; }))
  {
    process->failed("did not start");
    stop_process(process);
    return NULL;
  }

  Psm_fence_writer w;
  std::vector<std::string> globals;
  std::vector<const std::string *> all_globals;
  const char *language= my_default_lc_messages->errmsgs->language;
  w.u32(PSM_FENCE_PROTOCOL_VERSION);
  w.bytes(lc_messages_dir, strlen(lc_messages_dir));
  w.bytes(language, strlen(language));
  w.bytes(charsets_dir ? charsets_dir : "",
          charsets_dir ? strlen(charsets_dir) : 0);
  const char *cache_dir= psm_fence_cache_dir();
  w.bytes(cache_dir, strlen(cache_dir));
  w.bytes(psm_library_dir(), strlen(psm_library_dir()));
  plugin_vars_to_options(thd, p, false, &globals);
  for (const std::string &option : globals)
  {
    process->globals[option_name(option)]= option;
    all_globals.push_back(&option);
  }
  write_options(&w, all_globals);
  std::string reply;
  if (process->request(thd, 0, PSM_FENCE_HELLO, w, NULL, &reply))
  {
    /* Its messages say why */
    Psm_fence_reader r(reply);
    uint32 rc;
    bool bad= false;
    if (!process->dead && !r.u32(&rc))
      replay(&r, NULL, &bad);
    if (!thd->is_error())
      process->failed("did not start");
    /* The caller counts it no longer */
    stop_process(process);
    return NULL;
  }
  return process;
}


/*
  A process of the leader for the plugin: an idle one from the pool, else a
  new one, if there may be one more; else wait for one, at most
  psm_fence_wait_timeout. NULL as start_process().
*/
static Psm_fence_process *acquire_process(THD *thd, plugin_ref plugin,
                                          Psm_leader *leader,
                                          const std::string &name,
                                          const std::string &library,
                                          bool *refused)
{
  auto deadline= std::chrono::steady_clock::now() +
                 std::chrono::seconds(psm_fence_wait_timeout);

  std::unique_lock<std::mutex> guard(pool_lock);
  for (;;)
  {
    for (Psm_fence_process **at= &pool; *at; )
    {
      Psm_fence_process *process= *at;
      if (process->leader != leader || process->plugin_name != name ||
          process->library != library)
      {
        at= &process->next;
        continue;
      }
      *at= process->next;
      process->next= NULL;
      guard.unlock();
      /* One which ended while idle is let go, and the next is tried */
      if (process->alive())
        return process;
      end_process(process);
      guard.lock();
      at= &pool;
    }
    if (psm_fence_processes < psm_fence_max_processes)
    {
      psm_fence_processes++;
      guard.unlock();
      if (Psm_fence_process *process= start_process(thd, plugin, leader,
                                                     refused))
        return process;
      guard.lock();
      psm_fence_processes--;
      pool_cond.notify_all();
      return NULL;
    }
    /* An idle one of another language makes room */
    if (Psm_fence_process *idle= pool)
    {
      pool= idle->next;
      guard.unlock();
      end_process(idle);
      guard.lock();
      continue;
    }
    /* Woken when one ends; the wait is in steps, to see a KILL */
    if (!thd->killed && std::chrono::steady_clock::now() < deadline)
    {
      pool_cond.wait_for(guard, std::chrono::milliseconds(100));
      continue;
    }
    guard.unlock();
    if (thd->killed)
      thd->send_kill_message();
    else
      my_printf_error(ER_TOO_MANY_CONCURRENT_TRXS,
                      "Too many fence processes "
                      "(psm_fence_max_processes)", MYF(0));
    return NULL;
  }
}


/* A process for the plugin, of the first leader which doesn't refuse it */
static Psm_fence_process *acquire_process(THD *thd, plugin_ref plugin)
{
  st_plugin_int *p= plugin_ref_to_int(plugin);
  std::string name(p->name.str, p->name.length), library(opt_plugin_dir);
  library+= FN_LIBCHAR;
  if (p->plugin_dl)
    library.append(p->plugin_dl->dl.str, p->plugin_dl->dl.length);
  for (Psm_leader &leader : leaders)
  {
    bool refused= false, failed= false;
    if (!leader.own() &&
        leader.refuses(thd, psm_plugin_key(name, library), &failed))
      continue;
    if (failed)
      return NULL;
    Psm_fence_process *process= acquire_process(thd, plugin, &leader, name,
                                                library, &refused);
    if (process || !refused)
      return process;
  }
  my_printf_error(ER_UNKNOWN_ERROR, "No fmp of psm_fence_socket runs "
                  "LANGUAGE %s", MYF(0), name.c_str());
  return NULL;
}


/* Whether each leader refused the plugin when it was asked last */
bool psm_fence_refused(plugin_ref plugin)
{
  st_plugin_int *p= plugin_ref_to_int(plugin);
  if (!p->plugin_dl)
    return false;
  std::string library(opt_plugin_dir);
  library+= FN_LIBCHAR;
  library.append(p->plugin_dl->dl.str, p->plugin_dl->dl.length);
  std::string key= psm_plugin_key(std::string(p->name.str, p->name.length),
                                  library);
  for (Psm_leader &leader : leaders)
  {
    std::lock_guard<std::mutex> guard(leader.state);
    if (!leader.refused.count(key))
      return false;
  }
  return true;
}


/* Keeps at most psm_fence_pool_size idle processes of each language */
static void return_process(Psm_fence_process *process)
{
  {
    std::lock_guard<std::mutex> guard(pool_lock);
    ulong same= 0;
    for (Psm_fence_process *idle= pool; idle; idle= idle->next)
      if (idle->leader == process->leader &&
          idle->plugin_name == process->plugin_name &&
          idle->library == process->library)
        same++;
    if (!process->dead && same < psm_fence_pool_size)
    {
      process->session.clear();
      process->next= pool;
      pool= process;
      pool_cond.notify_all();
      return;
    }
  }
  end_process(process);
}


void psm_fence_trim_pool()
{
  std::vector<Psm_fence_process *> excess;
  {
    std::lock_guard<std::mutex> guard(pool_lock);
    std::map<std::pair<Psm_leader *, std::string>, ulong> kept;
    for (Psm_fence_process **at= &pool; *at; )
    {
      Psm_fence_process *process= *at;
      if (++kept[{ process->leader,
                   psm_plugin_key(process->plugin_name, process->library) }] >
          psm_fence_pool_size)
      {
        *at= process->next;
        excess.push_back(process);
      }
      else
        at= &process->next;
    }
  }
  for (Psm_fence_process *process : excess)
    end_process(process);
}


/* The language of a session, fenced */

class Psm_language_fenced : public Psm_language
{
public:
  Psm_language_fenced *next;    // the session's, thd->psm_fences
  /*
    Not locked: the statement's routines have it locked, and it is set at
    their first call, as it is a new one after the plugin is installed again.
    The process does not need it, so the session doesn't keep it. Not a
    plugin_ref, which is a lock of one routine.
  */
  st_plugin_int *plugin;
  std::string name;
  Psm_fence_process *process;   // NULL after it failed: another one then
  bool has_compile;
  /* For psm_library(), see Psm_library_caller */
  const st_mysql_psmlanguage *descriptor;
  /* The handles which the process gave, not released yet */
  std::set<uint64> handles;

  Psm_language_fenced(plugin_ref plugin_arg)
   :next(NULL), plugin(plugin_ref_to_int(plugin_arg)),
    name(plugin_name(plugin_arg)->str, plugin_name(plugin_arg)->length),
    process(NULL),
    has_compile(((const st_mysql_psmlanguage *)
                 plugin_decl(plugin_arg)->info)->compile != NULL),
    descriptor((const st_mysql_psmlanguage *) plugin_decl(plugin_arg)->info)
  {}

  bool start(THD *thd, plugin_ref locked);
  int session_request(THD *thd, Psm_fence_msg type, Psm_fence_writer &w,
                      MYSQL_PSM_CONTEXT context, std::string *reply,
                      Psm_fence_reader **r);
  int found(THD *thd, Psm_fence_msg type, MYSQL_PSM_ROUTINE *handle,
            const char *text, size_t length,
            const st_mysql_psm_param *params, int count,
            const st_mysql_psm_using *libs, int lib_count);

  int find(THD *thd, MYSQL_PSM_ROUTINE *handle, const char *name,
           size_t name_length, const st_mysql_psm_param *params,
           int count, const st_mysql_psm_using *libs, int lib_count) override
  {
    return found(thd, PSM_FENCE_FIND, handle, name, name_length, params,
                 count, libs, lib_count);
  }
  int compile(THD *thd, MYSQL_PSM_ROUTINE *handle, const char *body,
              size_t body_length, const st_mysql_psm_param *params,
              int count, const st_mysql_psm_using *libs,
              int lib_count) override
  {
    return found(thd, PSM_FENCE_COMPILE, handle, body, body_length, params,
                 count, libs, lib_count);
  }
  bool can_compile() const override { return has_compile; }
  bool can_load_library() const override
  { return descriptor->load_library != NULL; }
  int load_library(THD *thd, enum_psm_library_op op,
                   const st_mysql_psm_library *library) override;
  int release(THD *thd, MYSQL_PSM_ROUTINE handle) override;
  int execute(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context) override;
  bool has_sessions() const override { return true; }
  void close_session(THD *thd) override;
  /* A fenced plugin's sql_hook runs in its process */
  const st_mysql_psmlanguage *sql_hook_descriptor() const override
  { return NULL; }
};


/*
  The session has a process: one is acquired, and is told of the session.
  locked is the plugin, of the routine which calls.
*/
bool Psm_language_fenced::start(THD *thd, plugin_ref locked)
{
  /*
    One which ended between calls is let go, and another is taken, so that
    the call meets no failure of it. A process which waits for a request
    of its own is not idle: that request finds out.
  */
  if (process && !process->depth && !process->alive())
  {
    end_process(process);
    process= NULL;
  }
  if (process)
    return false;
  if (!(process= acquire_process(thd, locked)))
    return true;
  handles.clear();
  Psm_fence_writer w;
  std::vector<std::string> options;
  std::vector<const std::string *> all;
  w.u64(thd->thread_id);
  plugin_vars_to_options(thd, plugin, true, &options);
  for (const std::string &option : options)
  {
    process->session[option_name(option)]= option;
    all.push_back(&option);
  }
  write_options(&w, all);
  std::string reply;
  if (process->request(thd, thd->thread_id, PSM_FENCE_SESSION, w, NULL,
                       &reply))
  {
    if (!thd->is_error())
      process->failed("refused the session");
    end_process(process);
    process= NULL;
    return true;
  }
  return false;
}


/*
  A request of the session: the reply after its result and what the request
  has in it, the session variables the plugin changed, and its messages
  and the rest of what the routine did. *r is where the request's own part
  of the reply begins.
*/
int Psm_language_fenced::session_request(THD *thd, Psm_fence_msg type,
                                         Psm_fence_writer &body,
                                         MYSQL_PSM_CONTEXT context,
                                         std::string *reply,
                                         Psm_fence_reader **r)
{
  uint32 rc;
  Psm_fence_writer w;
  *r= NULL;
  if (!process)
  {
    my_printf_error(ER_UNKNOWN_ERROR, "The fence process of %s has ended",
                    MYF(0), name.c_str());
    return -1;
  }
  w.u64(thd->thread_id);
  changed_options(thd, plugin, false, &process->globals, &w);
  changed_options(thd, plugin, true, &process->session, &w);
  w.raw(body.buffer());
  int result= process->request(thd, thd->thread_id, type, w, context, reply);
  if (process->dead)
  {
    /* Not while an outer request waits for it: that one ends it */
    if (!process->depth)
    {
      end_process(process);
      process= NULL;
    }
    return -1;
  }
  *r= new Psm_fence_reader(*reply);
  (*r)->u32(&rc);
  return result;
}


/* After the request's own part: the session variables, then the rest */
static bool finish_reply(THD *thd, Psm_language_fenced *language,
                         Psm_fence_reader *r, MYSQL_PSM_CONTEXT context)
{
  uint32 count;
  bool bad= false, failed= false;
  if (r->u32(&count))
    bad= true;
  for (uint32 i= 0; !bad && i < count; i++)
  {
    const char *option;
    size_t length;
    if (r->bytes(&option, &length))
      bad= true;
    else
    {
      std::string o(option, length);
      language->process->session[option_name(o)]= o;
      failed|= plugin_var_set_option(thd, language->plugin, option, length);
    }
  }
  if (!bad)
    failed|= replay(r, context, &bad);
  if (bad || !r->at_end())
  {
    language->process->failed("broke the protocol");
    return true;
  }
  return failed;
}


int Psm_language_fenced::found(THD *thd, Psm_fence_msg type,
                               MYSQL_PSM_ROUTINE *handle, const char *text,
                               size_t length,
                               const st_mysql_psm_param *params, int count,
                               const st_mysql_psm_using *libs, int lib_count)
{
  Psm_fence_writer w;
  Psm_fence_reader *r;
  std::string reply;
  uint64 id= 0;
  Psm_library_caller caller(descriptor);

  w.bytes(text, length);
  w.u32((uint32) count);
  for (int i= 0; i < count; i++)
  {
    w.bytes(params[i].name, params[i].name_length);
    w.u32((uint32) params[i].mode);
    w.bytes(params[i].type, params[i].type_length);
  }
  w.u32((uint32) lib_count);
  for (int i= 0; i < lib_count; i++)
  {
    w.bytes(libs[i].db, libs[i].db_length);
    w.bytes(libs[i].name, libs[i].name_length);
    w.bytes(libs[i].alias, libs[i].alias_length);
    w.bytes(libs[i].version, libs[i].version_length);
  }
  /* The SQL of the lookup is served for the call which needs the routine */
  MYSQL_PSM_CONTEXT call= psm_current_context(thd);
  int rc= session_request(thd, type, w, call, &reply, &r);
  if (r)
  {
    if ((!rc && r->u64(&id)) || finish_reply(thd, this, r, NULL))
      rc= -1;
    delete r;
  }
  if (!rc)
  {
    handles.insert(id);
    *handle= (MYSQL_PSM_ROUTINE) (intptr) id;
  }
  return rc;
}


/* load_library() in the process, which may ask for libraries meanwhile */
int Psm_language_fenced::load_library(THD *thd, enum_psm_library_op op,
                                      const st_mysql_psm_library *library)
{
  Psm_fence_writer w;
  Psm_fence_reader *r;
  std::string reply;
  Psm_library_caller caller(descriptor);
  w.u8((uint8) op);
  w.bytes(library->db, library->db_length);
  w.bytes(library->name, library->name_length);
  w.u8(library->external ? 1 : 0);
  w.bytes(library->body ? library->body : "", library->body_length);
  w.bytes(library->version, library->version_length);
  int rc= session_request(thd, PSM_FENCE_LOAD_LIBRARY, w, NULL, &reply, &r);
  if (r)
  {
    if (finish_reply(thd, this, r, NULL))
      rc= -1;
    delete r;
  }
  return rc;
}


int Psm_language_fenced::release(THD *thd, MYSQL_PSM_ROUTINE handle)
{
  uint64 id= (uint64) (intptr) handle;
  /* One of another process, which has ended */
  if (!process || !handles.erase(id))
    return 0;
  Psm_fence_writer w;
  Psm_fence_reader *r;
  std::string reply;
  w.u64(id);
  int rc= session_request(thd, PSM_FENCE_RELEASE, w, NULL, &reply, &r);
  if (r)
  {
    if (finish_reply(thd, this, r, NULL))
      rc= -1;
    delete r;
  }
  return rc;
}


/*
  The numbers of an argument which are read without a warning: an integer
  is a real too, a real is not always an integer
*/
static Psm_fence_numbers numbers_of(int type)
{
  switch (type) {
  case MYSQL_TYPE_TINY: case MYSQL_TYPE_SHORT: case MYSQL_TYPE_LONG:
  case MYSQL_TYPE_INT24: case MYSQL_TYPE_LONGLONG: case MYSQL_TYPE_YEAR:
  case MYSQL_TYPE_BIT:
    return PSM_FENCE_NUMBERS_BOTH;
  case MYSQL_TYPE_FLOAT: case MYSQL_TYPE_DOUBLE: case MYSQL_TYPE_DECIMAL:
  case MYSQL_TYPE_NEWDECIMAL:
    return PSM_FENCE_NUMBERS_REAL;
  default:
    return PSM_FENCE_NUMBERS_NONE;
  }
}


int Psm_language_fenced::execute(MYSQL_PSM_ROUTINE handle,
                                 MYSQL_PSM_CONTEXT context)
{
  THD *thd= context->thd;
  const st_mysql_psmcallbacks *cb= context->cb;
  uint64 id= (uint64) (intptr) handle;
  Psm_fence_writer w;
  Psm_fence_reader *r;
  std::string reply;

  if (!process || !handles.count(id))
  {
    my_printf_error(ER_UNKNOWN_ERROR, "The fence process of %s has ended",
                    MYF(0), name.c_str());
    return -1;
  }
  w.u64(id);
  w.u8((uint8) context->is_function);
  w.u8((uint8) context->no_sql);
  w.bytes(context->routine_name, strlen(context->routine_name));
  w.u64(context->connection_id);
  w.u32(cb->session_status(context));
  w.u32(context->arg_count);
  for (uint i= 0; i < context->arg_count; i++)
  {
    Psm_fence_value v;
    int type= cb->param_type(context, (int) i);
    int is_null= cb->val_null(context, (int) i);
    if (type < 0 || is_null < 0)
      return -1;
    memset((void *) &v, 0, sizeof(v));
    w.u32((uint32) type);
    if (is_null)
    {
      v.kind= PSM_FENCE_VALUE_NULL;
      v.is_null= true;
      w.value(v);
      w.u8(PSM_FENCE_NUMBERS_NONE);
      continue;
    }
    const CHARSET_INFO *cs;
    if (!(v.str= cb->val_string(context, (int) i, &v.length, &cs)))
      return -1;
    v.kind= PSM_FENCE_VALUE_STRING;
    v.charset_number= cs->number;
    w.value(v);
    Psm_fence_numbers numbers= numbers_of(type);
    w.u8(numbers);
    if (numbers == PSM_FENCE_NUMBERS_NONE)
      continue;
    memset((void *) &v, 0, sizeof(v));
    if (numbers == PSM_FENCE_NUMBERS_BOTH)
    {
      v.kind= PSM_FENCE_VALUE_INTEGER;
      v.integer= cb->val_integer(context, (int) i);
      w.value(v);
    }
    v.kind= PSM_FENCE_VALUE_REAL;
    v.real= cb->val_double(context, (int) i);
    w.value(v);
  }
  int rc= session_request(thd, PSM_FENCE_EXECUTE, w, context, &reply, &r);
  if (r)
  {
    if (finish_reply(thd, this, r, context) && !rc)
      rc= -1;
    delete r;
  }
  return rc;
}


/* The session ends: the process is told, and goes back to the pool */
void Psm_language_fenced::close_session(THD *thd)
{
  if (!process)
    return;
  Psm_fence_writer w;
  std::string reply;
  w.u64(thd->thread_id);
  if (!process->dead &&
      process->request(thd, thd->thread_id, PSM_FENCE_CLOSE_SESSION, w, NULL,
                       &reply))
    process->dead= true;
  return_process(process);
  process= NULL;
  handles.clear();
}


bool psm_fence_available()
{
  return fence_available;
}


Psm_language *psm_fence_language(THD *thd, plugin_ref plugin)
{
  Psm_language_fenced *language;
  const LEX_CSTRING *name= plugin_name(plugin);
  if (!fence_available)
  {
    my_error(ER_OPTION_PREVENTS_STATEMENT, MYF(0), "--skip-psm-fence");
    return NULL;
  }
  for (language= thd->psm_fences; language; language= language->next)
    if (language->name.size() == name->length &&
        !my_strnncoll(system_charset_info,
                      (const uchar *) language->name.data(), name->length,
                      (const uchar *) name->str, name->length))
      break;
  if (!language)
  {
    if (!(language= new (std::nothrow) Psm_language_fenced(plugin)))
      return NULL;
    language->next= thd->psm_fences;
    thd->psm_fences= language;
  }
  language->plugin= plugin_ref_to_int(plugin);
  return language->start(thd, plugin) ? NULL : language;
}


std::atomic<ulonglong> Psm_fence_process::last_serial;


ulonglong psm_fence_serial(Psm_language *language)
{
  Psm_fence_process *process=
    static_cast<Psm_language_fenced *>(language)->process;
  return process ? process->serial : 0;
}


void psm_fence_release_kept(THD *thd, plugin_ref plugin, ulonglong serial,
                            MYSQL_PSM_ROUTINE handle)
{
  const LEX_CSTRING *name= plugin_name(plugin);
  for (Psm_language_fenced *language= thd->psm_fences; language;
       language= language->next)
  {
    if (language->name.size() == name->length &&
        !my_strnncoll(system_charset_info,
                      (const uchar *) language->name.data(), name->length,
                      (const uchar *) name->str, name->length))
    {
      /* Else it went with the process which gave it */
      if (language->process && language->process->serial == serial)
        language->release(thd, handle);
      return;
    }
  }
}


void psm_fence_close_sessions(THD *thd)
{
  while (Psm_language_fenced *language= thd->psm_fences)
  {
    thd->psm_fences= language->next;
    language->close_session(thd);
    delete language;
  }
}


/* psm_fence_socket, or the server's own leader; true for a wrong value */
static bool make_leaders()
{
  if (!psm_fence_socket || !*psm_fence_socket)
  {
    leaders.emplace_back("");
    return false;
  }
  std::string list(psm_fence_socket);
  for (size_t at= 0; at <= list.size(); )
  {
    size_t end= MY_MIN(list.find(',', at), list.size());
    std::string path= list.substr(at, end - at);
    path.erase(0, path.find_first_not_of(' '));
    path.erase(path.find_last_not_of(' ') + 1);
    const char *wrong= NULL;
    if (path.empty())
      wrong= "a path is missing";
    else if (path.size() >= sizeof(sockaddr_un::sun_path))
      wrong= "the path of a socket can't be so long";
    for (const Psm_leader &leader : leaders)
      if (leader.path == path)
        wrong= "is there twice";
    if (wrong)
    {
      sql_print_error("psm_fence_socket: '%s': %s", path.c_str(), wrong);
      return true;
    }
    leaders.emplace_back(path);
    at= end + 1;
  }
  return false;
}


/*
  psm_fence_socket, and the default of psm_fence_program: mariadbfmp beside
  mariadbd. True if the server can't start with them.
*/
bool psm_fence_init()
{
  static char path[FN_REFLEN];
  if (make_leaders())
    return true;
  if (psm_fence_program && *psm_fence_program)
    return false;
  ssize_t length= -1;
#if defined(__linux__)
  length= readlink("/proc/self/exe", path, sizeof(path) - 1);
#elif defined(__FreeBSD__)
  int name[4]= { CTL_KERN, KERN_PROC, KERN_PROC_PATHNAME, -1 };
  size_t size= sizeof(path) - 1;
  if (!sysctl(name, 4, path, &size, NULL, 0) && size > 1)
    length= (ssize_t) strlen(path);
#elif defined(__APPLE__)
  uint32_t size= sizeof(path) - 1;
  if (!_NSGetExecutablePath(path, &size))
    length= (ssize_t) strlen(path);
#endif
  /* Else as it was started, which is only right with a directory */
  if (length <= 0)
    length= (ssize_t) (strmake(path, my_progname, sizeof(path) - 1) - path);
  path[length]= 0;
  char *slash= strrchr(path, FN_LIBCHAR);
  size_t dir= slash ? (size_t) (slash - path + 1) : 0;
  strmake(path + dir, "mariadbfmp", sizeof(path) - 1 - dir);
  psm_fence_program= path;
  return false;
}


/*
  At the server's start, after its error log: with psm_fence, the leader.
  Its start is the check that the fence program is there and works: if it
  isn't, fenced routines are not available, and psm_fence is OFF, until the
  server starts again. Leaders which the server doesn't start may come
  later, so for these it is only a warning.
*/
void psm_fence_start()
{
  if (!psm_fence)
  {
    if (!leaders.front().own())
      sql_print_warning("psm_fence_socket is set, but psm_fence is OFF: no "
                        "routine is fenced, and those which don't say FENCED "
                        "run in the server");
    return;
  }
  for (Psm_leader &leader : leaders)
  {
    std::lock_guard<std::timed_mutex> guard(leader.lock);
    /* mariadbfmp refuses, which its status alone doesn't say */
    bool root= leader.own() && psm_fence_is_root(getuid(), geteuid());
    int error= root ? EPERM : leader.start();
    if (!error)
      continue;
    if (!leader.own())
    {
      const char *path= leader.path.c_str();
      if (error > 0)
        sql_print_warning("psm_fence_socket: the fmp on %s can't be connected "
                          "to (errno: %d); it is tried again when it is "
                          "needed", path, error);
      else
        sql_print_warning("psm_fence_socket: the fmp on %s %s; it is tried "
                          "again when it is needed", path,
                          error == LEADER_OTHER_VERSION ?
                          "is of another version" : "did not answer");
      continue;
    }
    if (root)
      sql_print_warning("Fenced routines are not available: the server runs "
                        "as root, and the fmp leader does not");
    else if (error < 0)
      sql_print_warning("Fenced routines are not available: the fmp leader "
                        "%s did not answer", psm_fence_program);
    else
      sql_print_warning("Fenced routines are not available: the fmp leader "
                        "%s can't be started (errno: %d)",
                        psm_fence_program ? psm_fence_program : "", error);
    psm_fence= false;
    return;
  }
  fence_available= true;
}


/*
  The sessions have ended. The idle processes are let go, and then the
  leaders, which kill those left after 2 seconds.
*/
void psm_fence_end()
{
  Psm_fence_process *idle;
  {
    std::lock_guard<std::mutex> guard(pool_lock);
    idle= pool;
    pool= NULL;
  }
  while (idle)
  {
    Psm_fence_process *next= idle->next;
    end_process(idle);
    idle= next;
  }
  for (Psm_leader &leader : leaders)
    leader.stop();
  leaders.clear();
}

#endif /* _WIN32 */
