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
  mariadbfmp --leader: the fmp leader

  The server starts it once, with a socket on fd 0, and asks it for fence
  processes (SPAWN, END and STATUS in psm_fence_protocol.h). The leader
  forks each one, passes the server its end of the new process's socket,
  and waits for its children: one the server has let go (END) is killed if
  it hasn't ended after psm_fence_kill_timeout. So the server starts no
  process but the leader, and waits for none but it.

  The leader stays single threaded, and loads no plugin: a fork copies one
  thread, and a language's init may start threads (Java's JVM). A child
  loads its plugin after the fork, as a fence process does. A child's stdin
  is a pipe whose other end the leader holds, and on which nothing is
  written: it ends when the child is to shut down. When the
  server's socket closes, the children have 2 seconds to end; then those
  left are killed, and the leader ends.

  One which the server didn't start (Fmp_leader_options::external) can be
  another user, and then keeps the two apart: it serves one user's server
  only, loads only what is in its own plugin directory, and its processes
  can't be read or traced by another of its user. It can refuse a language,
  which the server then asks the next leader for.
*/

#include "fmp.h"
#include <mysql_com.h>
#include <violite.h>
#include <signal.h>
#include <stdarg.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/prctl.h>
#elif defined(__FreeBSD__)
#include <sys/procctl.h>
#endif
#ifdef HAVE_BSD_SETPROCTITLE
#include <bsd/unistd.h>
#endif
#include <map>
#include <string>

/* A child, until it has ended and the server has let it go */
struct Fmp_child
{
  std::string plugin;
  bool ending= false;           // END came: the server let it go
  bool exited= false;           // waited for: status is how it ended
  bool killed= false;
  int status= 0;
  ulonglong deadline= 0;        // my_interval_timer(), when ending
  int stdin_end= -1;            // the writing end of its stdin

  /* Tells it to shut down */
  void close_stdin()
  {
    if (stdin_end >= 0)
      close(stdin_end);
    stdin_end= -1;
  }
};

static std::map<pid_t, Fmp_child> children;


/*
  What ps and top show: the process's name, and with setproctitle() (of
  libbsd, or of the C library on the BSDs) its command line too, which a child would otherwise have as the leader's: the name and
  the plugin, if it has one. A title shorter than the program's argv[0] is
  padded with spaces, as libbsd would otherwise end it with a '.'.
*/
void fmp_set_title(const char *name, const char *plugin)
{
  my_thread_set_name(name);
#if defined(HAVE_BSD_SETPROCTITLE) || defined(HAVE_SETPROCTITLE)
  std::string title(name);
  if (plugin)
    title.append(" ").append(plugin);
  if (title.size() < fmp_argv0_length)
    title.resize(fmp_argv0_length, ' ');
  setproctitle("-%s", title.c_str());
#else
  (void) plugin;
#endif
}


/*
  A line on stderr: the error log of the server which started the leader, or
  where the system or the DBA put it
*/
static void log_line(const char *level, const char *format, va_list args)
{
  char text[256], when[32];
  time_t now= time(NULL);
  struct tm tm;
  localtime_r(&now, &tm);
  strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", &tm);
  vsnprintf(text, sizeof(text), format, args);
  fprintf(stderr, "%s 0 [%s] %s\n", when, level, text);
  fflush(stderr);
}


void fmp_log_warning(const char *format, ...)
{
  va_list args;
  va_start(args, format);
  log_line("Warning", format, args);
  va_end(args);
}


void fmp_log_note(const char *format, ...)
{
  va_list args;
  va_start(args, format);
  log_line("Note", format, args);
  va_end(args);
}


/* The children which ended are waited for; those past their time killed */
static void reap()
{
  int status;
  pid_t pid;
  while ((pid= waitpid(-1, &status, WNOHANG)) > 0)
  {
    auto it= children.find(pid);
    if (it == children.end())
      continue;
    it->second.close_stdin();
    if (it->second.ending)
      children.erase(it);
    else
    {
      it->second.exited= true;
      it->second.status= status;
    }
  }
  ulonglong now= my_interval_timer();
  for (auto &c : children)
  {
    Fmp_child &child= c.second;
    if (child.ending && !child.exited && !child.killed &&
        now >= child.deadline)
    {
      fmp_log_warning("The fence process %d of %s did not end in "
                      "psm_fence_kill_timeout, and is killed", (int) c.first,
                      child.plugin.c_str());
      kill(c.first, SIGKILL);
      child.killed= true;
    }
  }
}


/*
  What an external leader loads for the server's library: the file of that
  name in its own directory. The rest of the path is not used, so that a
  server which was taken over can't have it load another file.
*/
static Psm_fence_spawned own_library(const Fmp_leader_options &options,
                                     const std::string &plugin,
                                     const std::string &language,
                                     std::string *library)
{
  struct stat st;
  std::string name= library->substr(library->rfind(FN_LIBCHAR) + 1);
  if (name.empty() || name == ".." || name.find('\0') != std::string::npos ||
      library->find("../") != std::string::npos)
    return PSM_FENCE_SPAWN_FAILED;
  *library= options.plugin_dir + FN_LIBCHAR + name;
  if (!options.runs(plugin, language) ||
      (stat(library->c_str(), &st) && errno == ENOENT))
    return PSM_FENCE_SPAWN_REFUSED;
  return PSM_FENCE_SPAWNED;
}


/*
  A new fence process: a socket pair, and a fork whose fd 3 is its end;
  and a pipe, whose reading end is its fd 0.
  The reply, then the server's end, apart from the message.
*/
static void spawn(Psm_fence_channel *control, my_socket control_socket,
                  uint64 id, Psm_fence_reader *r,
                  const Fmp_leader_options &options)
{
  const char *library, *plugin, *language;
  size_t library_length, plugin_length, language_length;
  std::string library_name, plugin_name;
  Psm_fence_spawned result= PSM_FENCE_SPAWN_FAILED;
  Psm_fence_writer w;
  int fd[2], in[2]= { -1, -1 };
  if (!r->bytes(&library, &library_length) &&
      !r->bytes(&plugin, &plugin_length) &&
      !r->bytes(&language, &language_length))
  {
    library_name.assign(library, library_length);
    plugin_name.assign(plugin, plugin_length);
    result= !options.external ? PSM_FENCE_SPAWNED :
            own_library(options, plugin_name,
                        std::string(language, language_length),
                        &library_name);
    if (!result && (pipe(in) || psm_fence_socketpair(fd)))
      result= PSM_FENCE_SPAWN_FAILED;
  }
  if (result)
  {
    if (in[0] >= 0)
    {
      close(in[0]);
      close(in[1]);
    }
    w.u32(result);
    control->send(PSM_FENCE_REPLY, id, w);
    return;
  }
  pid_t leader= getpid();
  pid_t pid= fork();
  if (pid == 0)
  {
    /* Not to be taken for the leader, from the start */
    fmp_set_title("(fmp)", plugin_name.c_str());
    /* fd 3, the leader's socket, becomes the process's own */
    if (dup2(fd[1], 3) < 0 || dup2(in[0], 0) < 0)
      _exit(1);
    close(fd[0]);
    close(fd[1]);
    close(in[0]);
    close(in[1]);
    /* While this one had it, the stdin of another would never end */
    for (auto &c : children)
      c.second.close_stdin();
    /*
      It ends with the leader, as the leader ends with the server. Where
      there is no such call, as on macOS, it ends when the server's end of
      its socket closes, at its next read.
    */
#if defined(__linux__)
    prctl(PR_SET_PDEATHSIG, SIGKILL);
#elif defined(__FreeBSD__)
    int death= SIGKILL;
    procctl(P_PID, 0, PROC_PDEATHSIG_CTL, &death);
#endif
    if (getppid() != leader)
      _exit(1);
    exit(fmp_run(library_name.c_str(), plugin_name.c_str(),
                 options.cache_dir));
  }
  close(fd[1]);
  close(in[0]);
  if (pid < 0)
  {
    close(fd[0]);
    close(in[1]);
    w.u32(PSM_FENCE_SPAWN_FAILED);
    control->send(PSM_FENCE_REPLY, id, w);
    return;
  }
  children[pid].plugin= plugin_name;
  children[pid].stdin_end= in[1];
  w.u32(PSM_FENCE_SPAWNED);
  w.u64((uint64) pid);
  if (!control->send(PSM_FENCE_REPLY, id, w))
    psm_fence_send_fd(control_socket, fd[0]);
  close(fd[0]);
}


/* The server has let it go: it is waited for, and killed if it doesn't end */
static void end(Psm_fence_channel *control, uint64 id, Psm_fence_reader *r)
{
  uint64 pid;
  uint32 timeout;
  Psm_fence_writer w;
  if (!r->u64(&pid) && !r->u32(&timeout))
  {
    auto it= children.find((pid_t) pid);
    if (it != children.end())
    {
      if (it->second.exited)
        children.erase(it);
      else
      {
        it->second.close_stdin();
        it->second.ending= true;
        it->second.deadline= my_interval_timer() + timeout * 1000000000ULL;
      }
    }
  }
  w.u32(0);
  control->send(PSM_FENCE_REPLY, id, w);
}


/* How a process ended, which the server tells the caller */
static void status(Psm_fence_channel *control, uint64 id,
                   Psm_fence_reader *r)
{
  uint64 pid;
  Psm_fence_writer w;
  bool known= false;
  int how= 0;
  if (!r->u64(&pid))
  {
    for (int waited= 0; waited < 100; waited++)
    {
      reap();
      auto it= children.find((pid_t) pid);
      if (it == children.end())
        break;
      if (it->second.exited)
      {
        known= true;
        how= it->second.status;
        break;
      }
      my_sleep(1000);
    }
  }
  w.u32(known ? 1 : 0);
  w.u32((uint32) how);
  control->send(PSM_FENCE_REPLY, id, w);
}


/*
  No other process of the user can read or trace it, nor those it forks, but
  one which can do so to all. Not with LeakSanitizer, which does it from a
  process of its own.
*/
void fmp_no_trace()
{
#if defined(__linux__) && !defined(__SANITIZE_ADDRESS__)
  prctl(PR_SET_DUMPABLE, 0);
#elif defined(__FreeBSD__)
  int trace= PROC_TRACE_CTL_DISABLE;
  procctl(P_PID, 0, PROC_TRACE_CTL, &trace);
#endif
}


bool fmp_may_connect(int fd, const Fmp_leader_options &options)
{
  uid_t peer, allow= options.allow_uid;
  if (allow == (uid_t) -1)
    allow= geteuid();
  if (psm_fence_peer_uid(fd, &peer))
  {
    fmp_log_warning("fmp leader: the user of a connection is not known, and "
                    "it is closed (errno: %d)", errno);
    return true;
  }
  if (peer != allow)
  {
    fmp_log_warning("fmp leader: a connection of uid %lu, not that of "
                    "--allow-user, is closed", (ulong) peer);
    return true;
  }
  return false;
}


int fmp_leader(const Fmp_leader_options &options)
{
  fmp_set_title("(fmp leader)", NULL);
  if (options.external)
  {
    umask(077);
    fmp_no_trace();
    /* Before anything is read */
    if (chdir("/") || fmp_may_connect(3, options))
      return 1;
  }
  signal(SIGPIPE, SIG_IGN);
  signal(SIGCHLD, SIG_DFL);     // ignored, its children wouldn't be told of
  Vio *vio= vio_new(3, VIO_TYPE_SOCKET, 0);
  if (!vio)
    return 1;
  Psm_fence_channel *control= new Psm_fence_channel(vio);
  for (;;)
  {
    Psm_fence_msg type;
    uint64 id;
    std::string body;
    reap();
    int wait= control->receive(&type, &id, &body, 100);
    if (wait == 1)
      continue;
    if (wait < 0)
      break;                    // the server has ended, or let the leader go
    Psm_fence_reader r(body);
    switch (type) {
    case PSM_FENCE_HELLO:
    {
      uint32 version;
      Psm_fence_writer w;
      w.u32(r.u32(&version) || version != PSM_FENCE_PROTOCOL_VERSION);
      control->send(PSM_FENCE_REPLY, id, w);
      break;
    }
    case PSM_FENCE_SPAWN:
      spawn(control, 3, id, &r, options);
      break;
    case PSM_FENCE_END:
      end(control, id, &r);
      break;
    case PSM_FENCE_STATUS:
      status(control, id, &r);
      break;
    default:
    {
      Psm_fence_writer w;
      w.u32(1);
      control->send(PSM_FENCE_REPLY, id, w);
    }
    }
  }

  /* The children left have 2 seconds, then they are killed */
  ulonglong deadline= my_interval_timer() + 2000000000ULL;
  for (auto &c : children)
  {
    c.second.close_stdin();
    if (!c.second.ending || c.second.deadline > deadline)
      c.second.deadline= deadline;
    c.second.ending= true;
  }
  for (auto it= children.begin(); it != children.end(); )
    it= it->second.exited ? children.erase(it) : std::next(it);
  while (!children.empty())
  {
    reap();
    if (!children.empty())
      my_sleep(50000);
  }
  delete control;
  vio_delete(vio);
  my_end(0);
  return 0;
}
