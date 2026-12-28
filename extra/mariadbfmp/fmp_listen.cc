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
  mariadbfmp --listen=PATH: it listens on a Unix socket, and forks a leader
  for each connection, as systemd or inetd would start one. It loads no
  plugin, and reads nothing from a connection. The leaders end with their
  connections, not with it.

  When root starts it, for a socket in a directory where the user of the
  fence processes can't put another, it becomes --user before it takes a
  connection.
*/

#include "fmp.h"
#include <grp.h>
#include <pwd.h>
#include <signal.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

static volatile sig_atomic_t stopped;

static void stop(int)
{
  stopped= 1;
}


/* Does a listener answer on the socket: 1 if so, 0 if not, -1 not known */
static int answers(const struct sockaddr_un *address)
{
  int fd= socket(AF_UNIX, SOCK_STREAM, 0);
  if (fd < 0)
    return -1;
  int result= !connect(fd, (const struct sockaddr *) address,
                       sizeof(*address)) ? 1 : errno == ECONNREFUSED ? 0 : -1;
  close(fd);
  return result;
}


/*
  The socket which listens, or -1. What is at the path already is removed
  only if it is a socket which its listener left. Anyone can connect:
  --allow-user says who is served, as the modes of a socket don't mean the
  same on every system.
*/
static int listen_on(const std::string &path)
{
  struct sockaddr_un address;
  struct stat st;
  memset(&address, 0, sizeof(address));
  address.sun_family= AF_UNIX;
  memcpy(address.sun_path, path.data(), path.size());
  if (!lstat(path.c_str(), &st))
  {
    const char *why= !S_ISSOCK(st.st_mode) ? "is there, and is not a socket" :
                     answers(&address) ? "is in use" : NULL;
    if (why)
    {
      fprintf(stderr, "mariadbfmp: --listen: %s %s\n", path.c_str(), why);
      return -1;
    }
    unlink(path.c_str());
  }
  int fd= socket(AF_UNIX, SOCK_STREAM, 0);
  mode_t mask= umask(0111);
  bool failed= fd < 0 ||
               bind(fd, (struct sockaddr *) &address, sizeof(address)) ||
               listen(fd, 128);
  int error= errno;
  umask(mask);
  if (!failed)
    return fd;
  fprintf(stderr, "mariadbfmp: --listen: can't listen on %s (errno: %d)\n",
          path.c_str(), error);
  if (fd >= 0)
    close(fd);
  return -1;
}


/* From root to the user, for good */
static bool become(const char *name)
{
  struct passwd *user= getpwnam(name);
  if (!user || !user->pw_uid)
  {
    fprintf(stderr, "mariadbfmp: --user: '%s' is %s\n", name,
            user ? "root" : "no user");
    return true;
  }
  uid_t uid= user->pw_uid;
  gid_t gid= user->pw_gid;
  if (initgroups(name, gid) || setgid(gid) || setuid(uid) ||
      psm_fence_is_root(getuid(), geteuid()) || getegid() != gid ||
      !setuid(0))
  {
    fprintf(stderr, "mariadbfmp: --user: can't become '%s' (errno: %d)\n",
            name, errno);
    return true;
  }
  return false;
}


int fmp_listen(const Fmp_leader_options &options)
{
  struct sockaddr_un address;
  char path[FN_REFLEN];
  bool root= psm_fence_is_root(getuid(), geteuid());
  if (root != !options.user.empty())
  {
    fprintf(stderr, root ? "mariadbfmp: does not run as root: --listen needs "
            "--user\n" : "mariadbfmp: --user: only root can\n");
    return 2;
  }
  if (options.listen.empty() ||
      options.listen.size() >= sizeof(address.sun_path))
  {
    fprintf(stderr, "mariadbfmp: --listen: the path of a socket has at most "
            "%u bytes\n", (uint) sizeof(address.sun_path) - 1);
    return 2;
  }
  int listener= listen_on(options.listen);
  if (listener < 0)
    return 1;
  /* It is removed at the end only if it is still this one */
  struct stat own, now;
  my_load_path(path, options.listen.c_str(), NULL);
  if (stat(path, &own))
    memset(&own, 0, sizeof(own));
  if ((root && become(options.user.c_str())) || chdir("/"))
  {
    unlink(path);
    return 2;
  }
  fmp_set_title("(fmp listener)", NULL);
  fmp_no_trace();

  struct sigaction action, old_term, old_int, old_child;
  sigset_t stops, old_mask;
  memset(&action, 0, sizeof(action));
  sigemptyset(&action.sa_mask);
  action.sa_handler= stop;
  sigaction(SIGTERM, &action, &old_term);
  sigaction(SIGINT, &action, &old_int);
  action.sa_handler= SIG_IGN;           // the leaders are not waited for
  sigaction(SIGCHLD, &action, &old_child);
  /* These come only while it waits, so none is missed */
  sigemptyset(&stops);
  sigaddset(&stops, SIGTERM);
  sigaddset(&stops, SIGINT);
  sigprocmask(SIG_BLOCK, &stops, &old_mask);
  /* accept() must not wait for a connection which has gone meanwhile */
  fcntl(listener, F_SETFL, fcntl(listener, F_GETFL) | O_NONBLOCK);
  fmp_log_note("fmp listener: ready on %s", path);

  while (!stopped)
  {
    fd_set ready;
    FD_ZERO(&ready);
    FD_SET(listener, &ready);
    if (pselect(listener + 1, &ready, NULL, NULL, NULL, &old_mask) < 0)
      continue;                 // a signal
    int fd= accept(listener, NULL, NULL);
    if (fd < 0)
    {
      if (errno == EMFILE || errno == ENFILE || errno == ENOMEM ||
          errno == ENOBUFS)
        my_sleep(100000);
      continue;
    }
    /* Before the fork, so that others can't have it make processes */
    if (!fmp_may_connect(fd, options))
    {
      pid_t pid= fork();
      if (pid == 0)
      {
        close(listener);
        fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) & ~O_NONBLOCK);
        sigaction(SIGTERM, &old_term, NULL);
        sigaction(SIGINT, &old_int, NULL);
        sigaction(SIGCHLD, &old_child, NULL);
        sigprocmask(SIG_SETMASK, &old_mask, NULL);
        /* As main() has it for a leader */
        if (dup2(fd, 3) < 0 || dup2(fd, 0) < 0)
          _exit(1);
        if (fd != 3 && fd != 0)
          close(fd);
        return fmp_leader(options);
      }
      if (pid < 0)
        fmp_log_warning("fmp listener: can't start a leader (errno: %d)",
                        errno);
    }
    close(fd);
  }

  close(listener);
  if (!lstat(path, &now) && now.st_dev == own.st_dev &&
      now.st_ino == own.st_ino)
    unlink(path);               // if the directory lets this user
  my_end(0);
  return 0;
}
