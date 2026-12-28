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
  mariadbfmp LIBRARY PLUGIN, or a fork of mariadbfmp --leader

  A fence process has the plugin's library and the plugin's name, and a
  socket on fd 3: the fmp leader forks it for the server (fmp_leader.cc),
  or it is started with them as its arguments. Its exit status: 0 when the
  socket closes, 1 for an error of the channel, 2 if the plugin can't be
  loaded.

  A reader thread reads the socket: it sets a session's kill flag at once
  when KILL comes, and queues the other messages for the main thread, which
  runs the plugin. One session's routines run on the main thread, so a
  request which comes while a call waits for the server (a routine of the
  same language called from the call's SQL) is served there, nested.
*/

#include "fmp.h"
#include <mysql_com.h>
#include <mysqld_error.h>
#include <violite.h>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#ifdef HAVE_BSD_SETPROCTITLE
#include <bsd/unistd.h>
extern char **environ;
#endif
#include <signal.h>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

struct Fmp_message
{
  Psm_fence_msg type;
  uint64 call_id;
  std::string body;
  Fmp_session *session;         /* the session it is for, if any */
  bool closed;                  /* the socket closed */
};

Psm_fence_channel *fmp_channel;
Fmp_ops *fmp_current_ops;

static std::mutex queue_lock;
static std::condition_variable queue_cond;
static std::deque<Fmp_message> queue;
static bool closed;
/* The sessions by id, as the reader has seen them: under queue_lock */
static std::map<uint64, Fmp_session *> sessions;


void Fmp_ops::write(Psm_fence_writer *to) const
{
  to->u32(m_count);
  to->raw(m_ops.buffer());
}


void fmp_message(uint nr, ulonglong flags, const char *text)
{
  if (!fmp_current_ops)
    return;
  Psm_fence_writer &w= fmp_current_ops->add(PSM_FENCE_OP_MESSAGE);
  w.u32(nr);
  w.u64(flags);
  w.bytes(text, strlen(text));
}


bool fmp_send(Psm_fence_msg type, uint64 call_id, const Psm_fence_writer &w)
{
  return fmp_channel->send(type, call_id, w);
}


void fmp_sql_hook(Fmp_session *session, enum enum_mysql_psm_sql_event event)
{
  if (fmp_language->sql_hook)
    fmp_language->sql_hook((MYSQL_THD) session, event);
}


/* Does a request of the server start with the session's id */
static bool for_session(Psm_fence_msg type)
{
  switch (type) {
  case PSM_FENCE_SESSION: case PSM_FENCE_FIND: case PSM_FENCE_COMPILE:
  case PSM_FENCE_EXECUTE: case PSM_FENCE_RELEASE:
  case PSM_FENCE_CLOSE_SESSION: case PSM_FENCE_KILL:
  case PSM_FENCE_LOAD_LIBRARY:
    return true;
  default:
    return false;
  }
}


static void reader()
{
  for (;;)
  {
    Fmp_message m;
    m.session= NULL;
    m.closed= false;
    if (fmp_channel->receive(&m.type, &m.call_id, &m.body, -1))
      m.closed= true;
    std::unique_lock<std::mutex> guard(queue_lock);
    if (!m.closed && for_session(m.type))
    {
      Psm_fence_reader r(m.body);
      uint64 id;
      if (!r.u64(&id))
      {
        auto it= sessions.find(id);
        Fmp_session *session= it == sessions.end() ? NULL : it->second;
        if (m.type == PSM_FENCE_SESSION && !session)
          session= sessions[id]= new Fmp_session(id);
        else if (m.type == PSM_FENCE_CLOSE_SESSION && session)
          sessions.erase(id);
        if (m.type == PSM_FENCE_KILL)
        {
          uint32 level;
          if (session && !r.u32(&level))
            session->killed= (int) level;
          continue;
        }
        /* A new statement: the KILL of the last one is over */
        if (session && session->call_id != m.call_id)
        {
          session->call_id= m.call_id;
          session->killed= 0;
        }
        m.session= session;
      }
    }
    queue.push_back(std::move(m));
    queue_cond.notify_one();
    if (queue.back().closed)
      return;
  }
}


static Fmp_message next_message()
{
  std::unique_lock<std::mutex> guard(queue_lock);
  queue_cond.wait(guard, [] { return !queue.empty(); });
  Fmp_message m= std::move(queue.front());
  if (m.closed)
    closed= true;               /* left in the queue, for every waiter */
  else
    queue.pop_front();
  return m;
}


/* The session variables which changed since the server last knew them */
static void changed_vars(Fmp_session *session, Psm_fence_writer *w)
{
  std::vector<std::string> now;
  std::vector<const std::string *> changed;
  fmp_session_options(session, &now);
  for (size_t i= 0; i < now.size(); i++)
    if (i >= session->known.size() || session->known[i] != now[i])
      changed.push_back(&now[i]);
  w->u32((uint32) changed.size());
  for (const std::string *s : changed)
    w->bytes(s->data(), s->size());
  session->known= now;
}

static bool read_options(Psm_fence_reader *r, std::vector<std::string> *out)
{
  uint32 count;
  if (r->u32(&count))
    return true;
  for (uint32 i= 0; i < count; i++)
  {
    const char *s;
    size_t length;
    if (r->bytes(&s, &length))
      return true;
    out->push_back(std::string(s, length));
  }
  return false;
}

static bool read_params(Psm_fence_reader *r,
                        std::vector<st_mysql_psm_param> *params)
{
  uint32 count;
  if (r->u32(&count))
    return true;
  params->resize(count);
  for (st_mysql_psm_param &p : *params)
  {
    uint32 mode;
    if (r->bytes(&p.name, &p.name_length) || r->u32(&mode) ||
        r->bytes(&p.type, &p.type_length))
      return true;
    p.mode= (int) mode;
  }
  return false;
}


/* The libraries of USING, after the parameters of FIND and COMPILE */
static bool read_using(Psm_fence_reader *r,
                       std::vector<st_mysql_psm_using> *libs)
{
  uint32 count;
  if (r->u32(&count))
    return true;
  libs->resize(count);
  for (st_mysql_psm_using &l : *libs)
  {
    if (r->bytes(&l.db, &l.db_length) || r->bytes(&l.name, &l.name_length) ||
        r->bytes(&l.alias, &l.alias_length) ||
        r->bytes(&l.version, &l.version_length))
      return true;
  }
  return false;
}


/* The requests of a session which start with the changed variables */
static bool has_variables(Psm_fence_msg type)
{
  return type == PSM_FENCE_FIND || type == PSM_FENCE_COMPILE ||
         type == PSM_FENCE_EXECUTE || type == PSM_FENCE_RELEASE ||
         type == PSM_FENCE_LOAD_LIBRARY;
}

/* The global variables, then those of the session, which the server set */
static bool set_variables(Fmp_session *session, Psm_fence_reader *r)
{
  std::vector<std::string> globals, locals;
  if (read_options(r, &globals) || read_options(r, &locals) ||
      fmp_set_options(NULL, globals) || fmp_set_options(session, locals))
    return true;
  if (!locals.empty())
    fmp_session_options(session, &session->known);
  return false;
}


/* A handle which the server sends must be one this process gave */
static bool known_handle(Fmp_session *session, uint64 handle)
{
  if (session->handles.count((MYSQL_PSM_ROUTINE) (intptr) handle))
    return true;
  fmp_message(ER_UNKNOWN_ERROR, 0, "no such routine handle");
  return false;
}


/*
  The end of a session: what the server didn't release, then the plugin's
  close_session(), then its variables
*/
static void end_session(Fmp_session *session)
{
  for (MYSQL_PSM_ROUTINE handle : session->handles)
    fmp_language->release((MYSQL_THD) session, handle);
  session->handles.clear();
  if (session->vars)
  {
    if (fmp_language->close_session)
      fmp_language->close_session((MYSQL_THD) session);
    fmp_session_end(session);
  }
  delete session;
}


/* A request of the server, and its reply */
static void serve(Fmp_message &m)
{
  Fmp_ops ops;
  Fmp_ops *outer_ops= fmp_current_ops;
  Psm_fence_reader r(m.body);
  Psm_fence_writer reply;       /* what follows the result */
  Fmp_session *session= m.session;
  uint64 id= 0;
  int rc= -1;

  fmp_current_ops= &ops;
  if (for_session(m.type) && (r.u64(&id) || !session))
  {
    fmp_message(ER_UNKNOWN_ERROR, 0, "no such session");
    session= NULL;
  }
  else if (has_variables(m.type) && set_variables(session, &r))
    ;                                           /* rc is -1 */
  else switch (m.type) {
  case PSM_FENCE_HELLO:
    if (!(rc= fmp_hello(&r) ? -1 : 0))
    {
      const char *language= fmp_language->language ? fmp_language->language :
                            fmp_plugin_name;
      reply.u64(fmp_language->psm_flags);
      reply.bytes(language, strlen(language));
      reply.u8(fmp_language->compile ? 1 : 0);
      reply.u8(fmp_language->close_session ? 1 : 0);
    }
    break;
  case PSM_FENCE_SESSION:
  {
    std::vector<std::string> options;
    if (!session->vars && fmp_session_start(session))
      break;
    if (read_options(&r, &options) || fmp_set_options(session, options))
      break;
    /* What the server sent is what it knows */
    fmp_session_options(session, &session->known);
    rc= 0;
    break;
  }
  case PSM_FENCE_FIND:
  case PSM_FENCE_COMPILE:
  {
    const char *text;
    size_t length;
    std::vector<st_mysql_psm_param> params;
    std::vector<st_mysql_psm_using> libs;
    MYSQL_PSM_ROUTINE handle= NULL;
    if (r.bytes(&text, &length) || read_params(&r, &params) ||
        read_using(&r, &libs))
      break;
    if (m.type == PSM_FENCE_FIND || fmp_language->compile)
      rc= fmp_find(session, m.call_id, &ops, m.type == PSM_FENCE_COMPILE,
                   &handle, text, length, params.data(), (int) params.size(),
                   libs.data(), (int) libs.size());
    if (!rc)
    {
      session->handles.insert(handle);
      reply.u64((uint64) (intptr) handle);
    }
    break;
  }
  case PSM_FENCE_LOAD_LIBRARY:
  {
    uint8 op, external;
    st_mysql_psm_library library;
    if (r.u8(&op) || op > PSM_LIBRARY_DROP ||
        r.bytes(&library.db, &library.db_length) ||
        r.bytes(&library.name, &library.name_length) || r.u8(&external) ||
        r.bytes(&library.body, &library.body_length) ||
        r.bytes(&library.version, &library.version_length))
      break;
    library.external= (char) external;
    if (!fmp_language->load_library)
      fmp_message(ER_UNKNOWN_ERROR, 0, "the language has no libraries");
    else
      rc= fmp_load_library(session, m.call_id, &ops,
                           (enum_psm_library_op) op, &library);
    break;
  }
  case PSM_FENCE_EXECUTE:
  {
    uint64 handle;
    if (r.u64(&handle) || !known_handle(session, handle))
      break;
    rc= fmp_execute(session, (MYSQL_PSM_ROUTINE) (intptr) handle, m.call_id,
                    &r, &ops);
    break;
  }
  case PSM_FENCE_RELEASE:
  {
    uint64 handle;
    if (!r.u64(&handle) && known_handle(session, handle))
    {
      session->handles.erase((MYSQL_PSM_ROUTINE) (intptr) handle);
      rc= fmp_language->release((MYSQL_THD) session,
                                (MYSQL_PSM_ROUTINE) (intptr) handle);
    }
    break;
  }
  case PSM_FENCE_CLOSE_SESSION:
    end_session(session);
    session= NULL;
    rc= 0;
    break;
  default:
    fmp_message(ER_UNKNOWN_ERROR, 0, "not a request");
    break;
  }

  Psm_fence_writer w;
  w.u32((uint32) rc);
  w.raw(reply.buffer());
  if (session && m.type != PSM_FENCE_HELLO)
  {
    if (session->vars)
      changed_vars(session, &w);
    else
      w.u32(0);
  }
  ops.write(&w);
  fmp_current_ops= outer_ops;
  if (!closed)
    fmp_send(PSM_FENCE_REPLY, m.call_id, w);
}


int fmp_wait_reply(std::string *body)
{
  for (;;)
  {
    Fmp_message m= next_message();
    if (m.closed)
      return -1;
    if (m.type == PSM_FENCE_REPLY)
    {
      *body= std::move(m.body);
      return 0;
    }
    serve(m);
  }
}


/*
  The descriptors which the server had open, other than the socket, are not
  for this process. The server closes them at the start where the C library
  can, else they are closed here: with closefrom() where there is one, else
  those the system lists.
*/
static void close_inherited()
{
#ifdef HAVE_CLOSEFROM
  closefrom(4);
#else
  DIR *dir= opendir("/proc/self/fd");
  if (!dir)
    dir= opendir("/dev/fd");
  if (!dir)
    return;
  std::vector<int> fds;
  while (struct dirent *entry= readdir(dir))
  {
    int fd= atoi(entry->d_name);
    if (fd > 3 && fd != dirfd(dir))
      fds.push_back(fd);
  }
  closedir(dir);
  for (int fd : fds)
    close(fd);
#endif
}


/*
  inetd gives a program its socket as stdout and stderr too: what is said
  there must not go to the server as if it were of the protocol.
*/
static void keep_socket_apart()
{
  struct stat in, out;
  int null= -1;
  if (fstat(0, &in))
    return;
  for (int fd= 1; fd <= 2; fd++)
    if (!fstat(fd, &out) && in.st_dev == out.st_dev &&
        in.st_ino == out.st_ino &&
        (null >= 0 || (null= open("/dev/null", O_RDWR)) >= 0))
      dup2(null, fd);
  if (null > 2)
    close(null);
}


size_t fmp_argv0_length;


/* A fence process, on the socket on fd 3: its exit status */
int fmp_run(const char *library, const char *plugin,
            const std::string &cache_dir)
{
  /* The socket's end is seen by its read, not by a signal */
  signal(SIGPIPE, SIG_IGN);
  Vio *vio= vio_new(3, VIO_TYPE_SOCKET, 0);
  if (!vio)
    return 1;
  fmp_channel= new Psm_fence_channel(vio);
  int status= fmp_load(library, plugin, cache_dir) ? 2 : 0;
  std::thread reading(reader);
  while (!status)
  {
    Fmp_message m= next_message();
    if (m.closed)
      break;
    serve(m);
  }
  if (status)
    vio_shutdown(vio, SHUT_RDWR);
  reading.join();

  /* The sessions end before the plugin does, as in the server */
  for (auto &s : sessions)
    end_session(s.second);
  for (Fmp_message &m : queue)
    if (m.type == PSM_FENCE_CLOSE_SESSION && m.session)
      end_session(m.session);
  fmp_unload();
  delete fmp_channel;
  vio_delete(vio);
  my_end(0);
  return status;
}


/*
  mariadbfmp --leader: the fmp leader, which the server starts, or with
  options the system or the DBA, and which forks the fence processes
  (fmp_leader.cc). mariadbfmp LIBRARY PLUGIN: a fence process started on its
  own, as the unit test does.
*/
int main(int argc, char **argv)
{
#ifdef HAVE_BSD_SETPROCTITLE
  /* The space of argv and environ is where a title goes (fmp_set_title()) */
  setproctitle_init(argc, argv, environ);
#endif
  fmp_argv0_length= strlen(argv[0]);
  bool leader= false, listen= false,
       options= argc > 1 && argv[1][0] == '-';
  for (int i= 1; options && i < argc; i++)
  {
    leader|= !strcmp(argv[i], "--leader");
    listen|= !strncmp(argv[i], "--listen", 8);
  }
  if (leader)
    keep_socket_apart();
  /*
    Code which a user of SQL can write is not to run as root. A listener can
    start so, if it becomes another user: it sees to that.
  */
  if ((leader || !listen) && psm_fence_is_root(getuid(), geteuid()))
  {
    fprintf(stderr, "mariadbfmp: does not run as root\n");
    return 2;
  }
  /*
    The leader's socket is its stdin, which even a program that starts it for
    the server, as sudo, leaves open. It uses it as fd 3, and keeps fd 0 too:
    neither number is free then for a socket or pipe made for a child, whose
    own these two become (spawn() in fmp_leader.cc).
  */
  if (leader && dup2(0, 3) < 0)
    return 1;
  close_inherited();
  MY_INIT(argv[0]);
  if (options)
  {
    Fmp_leader_options leader_options;
    int status= fmp_read_options(argc, argv, &leader_options);
    if (status >= 0)
      return status;
    return leader ? fmp_leader(leader_options) : fmp_listen(leader_options);
  }
  if (argc != 3)
  {
    fprintf(stderr, "usage: mariadbfmp --leader [options], with a socket on "
            "fd 0 | --listen=PATH [options] | LIBRARY PLUGIN, with a socket "
            "on fd 3; see mariadbfmp --help\n");
    return 2;
  }
  return fmp_run(argv[1], argv[2], "");
}
