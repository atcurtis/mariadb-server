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
  mariadbfmp, driven as the server drives it: over a socket pair which is
  its fd 3, with the messages of psm_fence_protocol.h. The language is
  Deep_Thought, from the example plugin. The fmp leader has it on fd 0.
*/

#include <my_global.h>
#include <my_sys.h>
#include <mysql_com.h>
#include <mysqld_error.h>
#include <mysql/plugin_psm.h>
#include <tap.h>
#include <fcntl.h>
#include <pwd.h>
#include <spawn.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <string.h>
#include <string>
#include <vector>
#include "psm_fence_protocol.h"

extern char **environ;

/* What a reply said */
struct Reply
{
  int rc;
  std::string body;             /* all of it, from the start */
  std::vector<std::string> vars;        /* session variables changed */
  uint64 handle;                /* FIND, COMPILE */
  uint64 psm_flags;             /* HELLO */
  std::string language;         /* HELLO */
  /* From the operations */
  bool stored;
  Psm_fence_value value;        /* the last one stored */
  std::string value_text;       /* a copy of its string */
  uint message_nr;
  std::string message;
  int messages;
  int extra_messages;           /* OPS before the reply */
};

struct Fence
{
  pid_t pid;
  Vio *vio;
  Psm_fence_channel *channel;
};

/* The arguments after the program's name; the socket is its fd, and 3 is free
   for a leader, which has it on 0 */
static bool start_program(Fence *f, int fd,
                          const std::vector<std::string> &args,
                          bool inetd= false)
{
  Vio *parent;
  my_socket child;
  if (psm_fence_pair(&parent, &child))
    return true;
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_adddup2(&actions, child, fd);
  if (fd != 3)
    posix_spawn_file_actions_addclose(&actions, 3);
  if (inetd)                    // which has it as stdout and stderr too
  {
    posix_spawn_file_actions_adddup2(&actions, child, 1);
    posix_spawn_file_actions_adddup2(&actions, child, 2);
  }
  std::vector<char *> argv= { (char *) "mariadbfmp" };
  for (const std::string &arg : args)
    argv.push_back((char *) arg.c_str());
  argv.push_back(NULL);
  int error= posix_spawn(&f->pid, FMP_PROGRAM, &actions, NULL, argv.data(),
                         environ);
  posix_spawn_file_actions_destroy(&actions);
  close(child);
  if (error)
    return true;
  f->vio= parent;
  f->channel= new Psm_fence_channel(parent);
  return false;
}

static bool start(Fence *f, const char *plugin)
{
  return start_program(f, 3, { FMP_PLUGIN_LIBRARY, plugin });
}

/* The exit status, or -1 if it has not ended within the time */
static int wait_end(Fence *f, int ms)
{
  for (int waited= 0; waited < ms; waited+= 10)
  {
    int status;
    if (waitpid(f->pid, &status, WNOHANG) == f->pid)
      return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    my_sleep(10000);
  }
  return -1;
}

static void stop(Fence *f)
{
  delete f->channel;
  vio_delete(f->vio);
  if (wait_end(f, 2000) < 0)
  {
    kill(f->pid, SIGKILL);
    waitpid(f->pid, NULL, 0);
  }
}

static bool read_ops(Psm_fence_reader *r, Reply *reply)
{
  uint32 count;
  if (r->u32(&count))
    return true;
  for (uint32 i= 0; i < count; i++)
  {
    uint8 op;
    if (r->u8(&op))
      return true;
    switch (op) {
    case PSM_FENCE_OP_STORE:
    {
      uint32 idx, precision;
      if (r->u32(&idx) || r->value(&reply->value) || r->u32(&precision))
        return true;
      reply->stored= true;
      if (reply->value.kind == PSM_FENCE_VALUE_STRING)
        reply->value_text.assign(reply->value.str, reply->value.length);
      break;
    }
    case PSM_FENCE_OP_MESSAGE:
    {
      uint32 nr;
      uint64 flags;
      const char *text;
      size_t length;
      if (r->u32(&nr) || r->u64(&flags) || r->bytes(&text, &length))
        return true;
      reply->message_nr= nr;
      reply->message.assign(text, length);
      reply->messages++;
      break;
    }
    default:
      return true;                /* not in these tests */
    }
  }
  return false;
}

/*
  What the "server" answers when the process asks for a library (LIBRARY):
  its code, or NULL for a library which doesn't exist
*/
static const char *library_answer;

static bool answer_library(Fence *f, uint64 call_id, Psm_fence_reader *r)
{
  const char *db, *name;
  size_t db_length, name_length;
  Psm_fence_writer w;
  if (r->bytes(&db, &db_length) || r->bytes(&name, &name_length))
    return true;
  w.u32(library_answer ? 0 : 1);
  if (library_answer)
  {
    w.u8(0);
    w.bytes(library_answer, strlen(library_answer));
    w.bytes("v1", 2);
  }
  return f->channel->send(PSM_FENCE_REPLY, call_id, w);
}

/*
  Sends a request and reads its reply; the routine does no SQL here, but
  may ask for a library
*/
static bool request(Fence *f, Psm_fence_msg type, const Psm_fence_writer &w,
                    Reply *reply, int timeout_ms= 5000)
{
  *reply= Reply();
  reply->rc= -999;
  if (f->channel->send(type, 1, w))
    return true;
  for (;;)
  {
    Psm_fence_msg got;
    uint64 call_id;
    std::string body;
    if (f->channel->receive(&got, &call_id, &body, timeout_ms))
      return true;
    Psm_fence_reader r(body);
    if (got == PSM_FENCE_OPS)
    {
      reply->extra_messages++;
      if (read_ops(&r, reply))
        return true;
      continue;
    }
    if (got == PSM_FENCE_LIBRARY)
    {
      if (answer_library(f, call_id, &r))
        return true;
      continue;
    }
    if (got != PSM_FENCE_REPLY)
      return true;
    uint32 rc;
    if (r.u32(&rc))
      return true;
    reply->rc= (int) rc;
    reply->body= body;
    if (type == PSM_FENCE_HELLO && !rc)
    {
      const char *s;
      size_t length;
      uint8 a, b;
      if (r.u64(&reply->psm_flags) || r.bytes(&s, &length) || r.u8(&a) ||
          r.u8(&b))
        return true;
      reply->language.assign(s, length);
    }
    if ((type == PSM_FENCE_FIND || type == PSM_FENCE_COMPILE) && !rc &&
        r.u64(&reply->handle))
      return true;
    if (type == PSM_FENCE_SESSION || type == PSM_FENCE_FIND ||
        type == PSM_FENCE_COMPILE || type == PSM_FENCE_EXECUTE ||
        type == PSM_FENCE_RELEASE || type == PSM_FENCE_LOAD_LIBRARY)
    {
      uint32 count;
      if (r.u32(&count))
        return true;
      for (uint32 i= 0; i < count; i++)
      {
        const char *s;
        size_t length;
        if (r.bytes(&s, &length))
          return true;
        reply->vars.push_back(std::string(s, length));
      }
    }
    return read_ops(&r, reply) || !r.at_end();
  }
}

static bool hello(Fence *f, const char *option, Reply *reply)
{
  Psm_fence_writer w;
  w.u32(PSM_FENCE_PROTOCOL_VERSION);
  w.bytes(FMP_MESSAGES, strlen(FMP_MESSAGES));
  w.bytes("english", 7);
  w.bytes("", 0);
  w.bytes("/psm_cache", 10);
  w.bytes("/psm_lib", 8);
  w.u32(option ? 1 : 0);
  if (option)
    w.bytes(option, strlen(option));
  return request(f, PSM_FENCE_HELLO, w, reply);
}

static bool session(Fence *f, uint64 id, Psm_fence_msg type= PSM_FENCE_SESSION)
{
  Psm_fence_writer w;
  Reply reply;
  w.u64(id);
  if (type == PSM_FENCE_SESSION)
    w.u32(0);
  return request(f, type, w, &reply) || reply.rc != 0;
}

/*
  FIND or COMPILE, with no parameters, or one TEXT parameter; and with
  USING (test.lib), when lib is given
*/
static uint64 find(Fence *f, uint64 id, const char *name,
                   Psm_fence_msg type= PSM_FENCE_FIND, bool param= false,
                   Reply *out= NULL, const char *lib= NULL)
{
  Psm_fence_writer w;
  Reply reply;
  w.u64(id);
  w.u32(0);                     /* global variables */
  w.u32(0);                     /* session variables */
  w.bytes(name, strlen(name));
  w.u32(param ? 2 : 1);
  if (param)
  {
    w.bytes("a", 1);
    w.u32(MYSQL_PSM_PARAM_IN);
    w.bytes("text", 4);
  }
  w.bytes("", 0);
  w.u32(MYSQL_PSM_PARAM_RETURN);
  w.bytes("text", 4);
  w.u32(lib ? 1 : 0);
  if (lib)
  {
    w.bytes("test", 4);
    w.bytes(lib, strlen(lib));
    w.bytes(lib, strlen(lib));
    w.bytes("v1", 2);
  }
  if (request(f, type, w, &reply))
    reply.rc= -998;
  if (out)
    *out= reply;
  return reply.rc ? 0 : reply.handle;
}

static bool execute(Fence *f, uint64 id, uint64 handle, Reply *reply,
                    const char *arg= NULL)
{
  Psm_fence_writer w;
  w.u64(id);
  w.u32(0);                     /* global variables */
  w.u32(0);                     /* session variables */
  w.u64(handle);
  w.u8(1);                      /* is_function */
  w.u8(1);                      /* no_sql */
  w.bytes("test.f", 6);
  w.u64(42);
  w.u32(SERVER_STATUS_AUTOCOMMIT);  /* session_status() */
  w.u32(arg ? 1 : 0);
  if (arg)
  {
    Psm_fence_value v;
    memset((void *) &v, 0, sizeof(v));
    v.kind= PSM_FENCE_VALUE_STRING;
    v.type= MYSQL_TYPE_STRING;
    v.str= arg;
    v.length= strlen(arg);
    v.charset_number= 45;       /* utf8mb4_general_ci */
    w.u32(MYSQL_TYPE_VARCHAR);
    w.value(v);
    w.u8(0);
  }
  return request(f, PSM_FENCE_EXECUTE, w, reply);
}

/* LOAD_LIBRARY of test.name, with its code */
static bool load_library(Fence *f, uint64 id, enum_psm_library_op op,
                         const char *name, const char *code, Reply *reply)
{
  Psm_fence_writer w;
  w.u64(id);
  w.u32(0);                     /* global variables */
  w.u32(0);                     /* session variables */
  w.u8((uint8) op);
  w.bytes("test", 4);
  w.bytes(name, strlen(name));
  w.u8(0);                      /* not external */
  w.bytes(code, strlen(code));
  w.bytes("v1", 2);
  return request(f, PSM_FENCE_LOAD_LIBRARY, w, reply);
}

static bool has_var(const Reply &reply, const char *option)
{
  for (const std::string &v : reply.vars)
    if (v == option)
      return true;
  return false;
}

/* The leader's HELLO: true if it answers that it is of this version */
static bool leader_hello(Fence *f)
{
  Psm_fence_writer w;
  Psm_fence_msg type;
  uint64 call_id;
  std::string body;
  uint32 rc= 1;
  w.u32(PSM_FENCE_PROTOCOL_VERSION);
  return !f->channel->send(PSM_FENCE_HELLO, 0, w) &&
         !f->channel->receive(&type, &call_id, &body, 5000) &&
         type == PSM_FENCE_REPLY && !Psm_fence_reader(body).u32(&rc) &&
         rc == 0;
}

/*
  SPAWN of a leader: what it replies, or -1 for no reply. A process which
  it started is in *process, if that is given, else it is let go.
*/
static int spawn(Fence *f, const char *library, const char *plugin,
                 const char *language, Fence *process= NULL)
{
  Psm_fence_writer w;
  Psm_fence_msg type;
  uint64 call_id, pid;
  std::string body;
  uint32 rc;
  int fd;
  w.bytes(library, strlen(library));
  w.bytes(plugin, strlen(plugin));
  w.bytes(language, strlen(language));
  if (f->channel->send(PSM_FENCE_SPAWN, 0, w) ||
      f->channel->receive(&type, &call_id, &body, 5000) ||
      type != PSM_FENCE_REPLY)
    return -1;
  Psm_fence_reader r(body);
  if (r.u32(&rc))
    return -1;
  if (rc)
    return (int) rc;
  if (r.u64(&pid) || (fd= psm_fence_receive_fd(vio_fd(f->vio))) < 0)
    return -1;
  if (!process)
    close(fd);
  else
  {
    process->pid= (pid_t) pid;
    process->vio= vio_new(fd, VIO_TYPE_SOCKET, 0);
    process->channel= new Psm_fence_channel(process->vio);
  }
  return 0;
}

/* A process of a leader: its socket closes, and the leader waits for it */
static void let_go(Fence *process)
{
  delete process->channel;
  vio_delete(process->vio);
}

static bool start_leader(Fence *f, std::vector<std::string> options)
{
  options.insert(options.begin(), "--leader");
  return start_program(f, 0, options);
}

/* What a leader with one option replies to a SPAWN of Deep_Thought */
static int spawn_with(const std::string &option,
                      const char *library= FMP_PLUGIN_LIBRARY)
{
  Fence f;
  if (start_leader(&f, { option }))
    BAIL_OUT("can't start " FMP_PROGRAM);
  int rc= leader_hello(&f) ? spawn(&f, library, "Deep_Thought",
                                   "Deep_Thought") : -2;
  stop(&f);
  return rc;
}

/* A connection to mariadbfmp --listen, tried for at most ms; pid is not set */
static bool connect_to(Fence *f, const char *path, int ms)
{
  struct sockaddr_un address;
  memset(&address, 0, sizeof(address));
  address.sun_family= AF_UNIX;
  strmake_buf(address.sun_path, path);
  for (int waited= 0;; waited+= 10)
  {
    int fd= socket(AF_UNIX, SOCK_STREAM, 0);
    if (!connect(fd, (struct sockaddr *) &address, sizeof(address)))
    {
      f->vio= vio_new(fd, VIO_TYPE_SOCKET, 0);
      f->channel= new Psm_fence_channel(f->vio);
      return false;
    }
    close(fd);
    if (waited >= ms)
      return true;
    my_sleep(10000);
  }
}

/* It is started, and its stdin is let go, which it doesn't need */
static bool start_listener(Fence *f, const std::string &path,
                           std::vector<std::string> options)
{
  options.insert(options.begin(), "--listen=" + path);
  if (start_program(f, 0, options))
    return true;
  let_go(f);
  return false;
}

static void test_listen(const std::string &plugins)
{
  Fence listener, other, f, g, process;
  Reply reply;
  uint64 answer;
  /* In the current directory, as the path of a socket is short */
  std::string path= "fmp-" + std::to_string(getpid()) + ".sock";
  std::string file= path + ".file";

  if (start_listener(&listener, path, { plugins }))
    BAIL_OUT("can't start " FMP_PROGRAM);
  if (connect_to(&f, path.c_str(), 5000))
    BAIL_OUT("mariadbfmp --listen doesn't answer");
  ok(leader_hello(&f) &&
     !spawn(&f, FMP_PLUGIN_LIBRARY, "Deep_Thought", "Deep_Thought",
            &process) && !hello(&process, NULL, &reply) &&
     !session(&process, 1) && (answer= find(&process, 1, "answer")) &&
     !execute(&process, 1, answer, &reply) &&
     reply.value_text == "Forty-Two",
     "--listen: a connection has a leader, whose process runs a routine");
  let_go(&process);
  ok(!connect_to(&g, path.c_str(), 0) && leader_hello(&g) && leader_hello(&f),
     "another connection has another, at the same time");
  let_go(&g);

  if (start_listener(&other, path, {}))
    BAIL_OUT("can't start " FMP_PROGRAM);
  int status= wait_end(&other, 5000);
  ok(status > 0 && status < 128 && !connect_to(&g, path.c_str(), 0) &&
     leader_hello(&g), "a second listener ends, and the first goes on");
  let_go(&g);

  kill(listener.pid, SIGTERM);
  ok(wait_end(&listener, 5000) == 0 && access(path.c_str(), F_OK) &&
     connect_to(&g, path.c_str(), 0),
     "SIGTERM: the listener ends, and its socket is gone");
  ok(leader_hello(&f) &&
     !spawn(&f, FMP_PLUGIN_LIBRARY, "Deep_Thought", "Deep_Thought"),
     "a connection which was open goes on");
  let_go(&f);

  /* One which was killed leaves its socket */
  if (start_listener(&listener, path, {}) ||
      connect_to(&f, path.c_str(), 5000))
    BAIL_OUT("can't start " FMP_PROGRAM);
  let_go(&f);
  kill(listener.pid, SIGKILL);
  waitpid(listener.pid, NULL, 0);
  bool left= !access(path.c_str(), F_OK);
  if (start_listener(&listener, path, {}))
    BAIL_OUT("can't start " FMP_PROGRAM);
  ok(left && !connect_to(&f, path.c_str(), 5000) && leader_hello(&f),
     "a socket on which nobody answers is replaced");
  let_go(&f);
  kill(listener.pid, SIGTERM);
  wait_end(&listener, 5000);

  FILE *out= fopen(file.c_str(), "w");
  fputs("kept", out);
  fclose(out);
  if (start_listener(&other, file, {}))
    BAIL_OUT("can't start " FMP_PROGRAM);
  status= wait_end(&other, 5000);
  char text[8]= "";
  FILE *in= fopen(file.c_str(), "r");
  ok(status > 0 && status < 128 && in && fgets(text, sizeof(text), in) &&
     !strcmp(text, "kept"), "a file which isn't a socket is left as it is");
  if (in)
    fclose(in);
  unlink(file.c_str());

  bool wrong= true;
  for (std::vector<std::string> options :
       { std::vector<std::string>{ "--user=nobody" },
         std::vector<std::string>{ "--leader" },
         std::vector<std::string>{ "--listen=" + std::string(200, 'x') } })
  {
    if (start_listener(&other, path, options))
      BAIL_OUT("can't start " FMP_PROGRAM);
    status= wait_end(&other, 5000);
    if (status != 2)
    {
      diag("%s: exit status %d", options[0].c_str(), status);
      wrong= false;
    }
  }
  ok(wrong, "--user when it isn't root, --leader, or a long path: exit 2");
}

#ifdef __linux__
/* Another process of the user can read its memory */
static bool can_be_read(pid_t pid)
{
  std::string path= "/proc/" + std::to_string(pid) + "/mem";
  int fd= open(path.c_str(), O_RDONLY);
  if (fd >= 0)
    close(fd);
  return fd >= 0;
}
#endif

int main(int argc __attribute__((unused)), char **argv)
{
  MY_INIT(argv[0]);
  plan(54);
  Fence f;
  Reply reply;

  if (start(&f, "Deep_Thought"))
    BAIL_OUT("can't start " FMP_PROGRAM);

  ok(!hello(&f, NULL, &reply) && reply.rc == 0 &&
     reply.psm_flags == PSM_FLAGS_FENCE_SUPPORTED &&
     reply.language == "Deep_Thought",
     "HELLO: Deep_Thought can be fenced");
  ok(!session(&f, 1), "SESSION 1");

  uint64 answer= find(&f, 1, "answer");
  ok(answer != 0, "FIND answer gives a handle");
  ok(!execute(&f, 1, answer, &reply) && reply.rc == 0 && reply.stored &&
     reply.value_text == "Forty-Two",
     "EXECUTE answer: the default of its variable response (got '%s')",
     reply.value_text.c_str());
  ok(reply.extra_messages == 0, "the result comes in the reply alone");
  ok(has_var(reply, "--call_count=1"),
     "the reply has the session variable which the call changed");

  uint64 raise= find(&f, 1, "raise");
  bool raised= raise && !execute(&f, 1, raise, &reply) && reply.rc != 0 &&
               reply.message_nr == ER_NO_SUCH_TABLE &&
               reply.message == "Table 'db.t' doesn't exist";
  ok(raised, "my_error() is formatted with the server's messages (got '%s')",
     reply.message.c_str());

  uint64 echo= find(&f, 1, "echo", PSM_FENCE_FIND, true);
  ok(echo && !execute(&f, 1, echo, &reply, "gr\xC3\xBC") && reply.rc == 0 &&
     reply.value_text == "gr\xC3\xBC" && reply.value.charset_number == 45,
     "EXECUTE echo: the argument comes back as it went");

  uint64 in_fence= find(&f, 1, "in_fence");
  ok(in_fence && !execute(&f, 1, in_fence, &reply) && reply.rc == 0 &&
     reply.value.kind == PSM_FENCE_VALUE_INTEGER && reply.value.integer == 1,
     "psm_in_fence() is 1 in a fence process");

  Reply not_found;
  ok(!find(&f, 1, "no_such_routine", PSM_FENCE_FIND, false, &not_found) &&
     not_found.rc != 0 && not_found.rc != -998 && not_found.messages == 0,
     "FIND of an unknown name fails, without a message, as in the server");

  Reply compiled;
  uint64 code= find(&f, 1, "some code", PSM_FENCE_COMPILE, false, &compiled);
  bool compiled_ok= code && !execute(&f, 1, code, &reply) &&
                    reply.value_text == "some code -> text";
  ok(compiled_ok, "COMPILE, and EXECUTE of compiled code (got '%s')",
     reply.value_text.c_str());

  /* USING, and the libraries the plugin asks about meanwhile */
  library_answer= "A";
  uint64 libs= find(&f, 1, "libraries", PSM_FENCE_FIND, false, NULL, "a");
  ok(libs && !execute(&f, 1, libs, &reply) &&
     reply.value_text == "a=test.a:AS:A",
     "FIND gets USING, and the plugin's LIBRARY is answered (got '%s')",
     reply.value_text.c_str());
  library_answer= NULL;
  libs= find(&f, 1, "libraries", PSM_FENCE_FIND, false, NULL, "b");
  ok(libs && !execute(&f, 1, libs, &reply) &&
     reply.value_text == "b=test.b:missing",
     "a library which doesn't exist is missing for the plugin (got '%s')",
     reply.value_text.c_str());

  /* LOAD_LIBRARY reaches load_library() */
  uint64 log= find(&f, 1, "library_log");
  bool loaded= !load_library(&f, 1, PSM_LIBRARY_CREATE, "l", "x", &reply) &&
               reply.rc == 0 && log && !execute(&f, 1, log, &reply) &&
               reply.value_text == "create test.l AS x";
  ok(loaded, "LOAD_LIBRARY: the plugin loads it (got '%s')",
     reply.value_text.c_str());
  bool refused= !load_library(&f, 1, PSM_LIBRARY_CREATE, "l", "fail",
                              &reply) && reply.rc != 0 &&
                reply.message == "Deep_Thought: library l fails to load";
  ok(refused, "LOAD_LIBRARY which fails: its error (got '%s')",
     reply.message.c_str());

  ok(!session(&f, 1, PSM_FENCE_CLOSE_SESSION) && !session(&f, 2) &&
     (answer= find(&f, 2, "answer")) &&
     !execute(&f, 2, answer, &reply) && has_var(reply, "--call_count=1"),
     "a new session has its own session variables, at their defaults");

  /* KILL reaches a routine while it runs */
  {
    Psm_fence_writer w;
    w.u64(2);
    w.u32(0);
    w.u32(0);
    w.bytes("wait for KILL", 13);
    w.u32(0);                   /* parameters */
    w.u32(0);                   /* libraries */
    ulonglong start_time= my_interval_timer();
    bool sent= !f.channel->send(PSM_FENCE_COMPILE, 9, w);
    my_sleep(200000);
    Psm_fence_writer k;
    k.u64(2);
    k.u32(100);                 /* THD_ABORT_ASAP */
    sent= sent && !f.channel->send(PSM_FENCE_KILL, 0, k);
    Psm_fence_msg type;
    uint64 call_id;
    std::string body;
    int rc= f.channel->receive(&type, &call_id, &body, 10000);
    ulonglong took= (my_interval_timer() - start_time) / 1000000;
    ok(sent && rc == 0 && type == PSM_FENCE_REPLY && took < 5000,
       "KILL stops a routine which waits for it (took %llu ms)", took);
  }

  /* The channel closes: the program ends */
  delete f.channel;
  vio_delete(f.vio);
  ok(wait_end(&f, 1000) == 0, "the program exits 0 when fd 3 closes");

  /* Global variables come with HELLO */
  if (start(&f, "Deep_Thought"))
    BAIL_OUT("can't start " FMP_PROGRAM);
  ok(!hello(&f, "--response=Six by nine", &reply) && reply.rc == 0,
     "HELLO with a global variable");
  ok(!session(&f, 1) && (answer= find(&f, 1, "answer")) &&
     !execute(&f, 1, answer, &reply) && reply.value_text == "Six by nine",
     "the plugin sees the server's value of its variable");
  ok(!hello(&f, NULL, &reply) && reply.rc != 0,
     "a second HELLO is refused");
  stop(&f);

  /* A plugin which isn't there */
  if (start(&f, "No_Such_Plugin"))
    BAIL_OUT("can't start " FMP_PROGRAM);
  delete f.channel;
  vio_delete(f.vio);
  ok(wait_end(&f, 2000) == 2, "a plugin which isn't in the library: exit 2");

  /* An unknown variable */
  if (start(&f, "Deep_Thought"))
    BAIL_OUT("can't start " FMP_PROGRAM);
  bool unknown= !hello(&f, "--no_such_variable=1", &reply) && reply.rc != 0 &&
                reply.messages == 1;
  ok(unknown, "HELLO with an unknown variable fails with a message (got '%s')",
     reply.message.c_str());
  stop(&f);

  /* The leader, with its socket on fd 0 */
  if (start_leader(&f, { "--trust-server" }))
    BAIL_OUT("can't start " FMP_PROGRAM);
  ok(leader_hello(&f), "the leader answers HELLO on its fd 0");
  Fence process;
  ok(!spawn(&f, FMP_PLUGIN_LIBRARY, "Deep_Thought", "Deep_Thought",
            &process) && !hello(&process, NULL, &reply) && reply.rc == 0,
     "the server's own leader loads the library it is given");
#ifdef __linux__
  ok(can_be_read(process.pid), "its process is as the server is");
#else
  skip(1, "needs /proc");
#endif
  let_go(&process);
  ok(!spawn(&f, "/nonexistent/psm_example.so", "Deep_Thought",
            "Deep_Thought", &process) && hello(&process, NULL, &reply),
     "a missing library: its process starts, and ends");
  let_go(&process);
  delete f.channel;
  vio_delete(f.vio);
  ok(wait_end(&f, 3000) == 0, "the leader exits 0 when its fd 0 closes");

  /* A leader which the server didn't start, with options */
  std::string plugins(FMP_PLUGIN_LIBRARY), empty(FMP_MESSAGES);
  std::string library= plugins.substr(plugins.rfind('/') + 1);
  plugins= "--plugin-dir=" + plugins.substr(0, plugins.rfind('/'));
  if (start_leader(&f, { plugins, "--languages=Other, deep_thought",
                         "--cache-dir=/fmp_cache" }))
    BAIL_OUT("can't start " FMP_PROGRAM);
  ok(leader_hello(&f), "a leader with options answers HELLO");
  std::string elsewhere= "/nonexistent/" + library;
  ok(!spawn(&f, elsewhere.c_str(), "Deep_Thought", "Deep_Thought",
            &process) && !hello(&process, NULL, &reply) && reply.rc == 0,
     "it takes only the file's name, and has its own directory");
  uid_t uid= (uid_t) -1;
  ok(!psm_fence_peer_uid(vio_fd(process.vio), &uid) && uid == geteuid(),
     "the socket of its process says whose it is");
#if defined(__linux__) && !defined(__SANITIZE_ADDRESS__)
  ok(!can_be_read(process.pid), "no other process can read its process");
#else
  skip(1, "needs /proc, and no AddressSanitizer");
#endif
  let_go(&process);
  ok(spawn(&f, elsewhere.c_str(), "Deep_Session", "Deep_Session") == 2,
     "a language which isn't in --languages is refused");
  ok(spawn(&f, elsewhere.c_str(), "Plugin", "DEEP_THOUGHT") == 0,
     "the name can be that of the language, in any case");
  ok(spawn(&f, elsewhere.c_str(), "deep_thought", "Language") == 0,
     "or that of the plugin");
  ok(spawn(&f, "/nonexistent/other.so", "Deep_Thought", "Deep_Thought") == 2,
     "a library which isn't in --plugin-dir is refused");
  ok(spawn(&f, ("../" + library).c_str(), "Deep_Thought",
           "Deep_Thought") == 1 &&
     spawn(&f, "", "Deep_Thought", "Deep_Thought") == 1 &&
     spawn(&f, "/nonexistent/", "Deep_Thought", "Deep_Thought") == 1,
     "a path upwards or without a file's name fails, and isn't refused");
  stop(&f);
  ok(spawn_with("--languages=Other") == 2, "--languages alone");
  if (start_leader(&f, {}))
    BAIL_OUT("can't start " FMP_PROGRAM);
  ok(leader_hello(&f) && spawn(&f, "/nonexistent/no_such.so", "Deep_Thought",
                               "Deep_Thought") == 2,
     "with no option it doesn't trust the server either");
  stop(&f);
  ok(spawn_with("--plugin-dir=" + empty) == 2,
     "--plugin-dir without the library");
  ok(spawn_with("--cache-dir=/fmp_cache", "/nonexistent/no_such.so") == 2,
     "with any option, the plugin directory is never the server's");

  /* Who may connect: the peer of this test's socket is its own user */
  struct passwd *user= getpwuid(0);
  std::string root(user ? user->pw_name : "");
  user= getpwuid(geteuid());
  std::string self(user ? user->pw_name : "");
  if (!root.empty() && !self.empty() && geteuid())
  {
    if (start_leader(&f, { "--allow-user=" + root }))
      BAIL_OUT("can't start " FMP_PROGRAM);
    ok(!leader_hello(&f), "--allow-user: another user gets no answer");
    stop(&f);
    if (start_leader(&f, { "--allow-user=" + self }))
      BAIL_OUT("can't start " FMP_PROGRAM);
    ok(leader_hello(&f), "--allow-user: the user does");
    stop(&f);
  }
  else
    skip(2, "needs a user who isn't root");

  /* As inetd starts one: what it says must not go to the server */
  if (start_program(&f, 0, { "--leader", plugins }, true))
    BAIL_OUT("can't start " FMP_PROGRAM);
  ok(leader_hello(&f) &&
     !spawn(&f, elsewhere.c_str(), "No_Such_Plugin", "None", &process) &&
     hello(&process, NULL, &reply) && leader_hello(&f),
     "a socket which is stdout and stderr too gets only the protocol");
  let_go(&process);
  stop(&f);

  bool wrong= true;
  for (const char *option : { "--no-such-option", "--plugin-dir=/nonexistent",
                              "--allow-user=no such user", "--languages=" })
  {
    if (start_leader(&f, { option }))
      BAIL_OUT("can't start " FMP_PROGRAM);
    int status= wait_end(&f, 5000);
    if (status != 2)
    {
      diag("%s: exit status %d", option, status);
      wrong= false;
    }
    let_go(&f);
  }
  ok(wrong, "a wrong option: exit 2");

  if (geteuid())
    test_listen(plugins);
  else
    skip(8, "mariadbfmp doesn't run as root");

  ok(psm_fence_is_root(0, 0) && psm_fence_is_root(1000, 0) &&
     psm_fence_is_root(0, 1000) && !psm_fence_is_root(1000, 1001),
     "root is refused, by its real or effective uid");

  my_end(0);
  return exit_status();
}
