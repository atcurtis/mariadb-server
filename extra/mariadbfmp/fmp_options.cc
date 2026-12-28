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
  The options of a leader which the server didn't start: whom it serves,
  which languages, and with which directories. See fmp.h.
*/

#include "fmp.h"
#include <my_getopt.h>
#include <m_ctype.h>
#include <mysql_version.h>
#include <pwd.h>

static my_bool opt_leader, opt_help, opt_trust_server;
static char *opt_languages, *opt_plugin_dir, *opt_cache_dir, *opt_allow_user;
static char *opt_listen, *opt_user;

static struct my_option options[]=
{
  {"help", '?', "Display this help and exit.", &opt_help, &opt_help, 0,
   GET_BOOL, NO_ARG, 0, 0, 0, 0, 0, 0},
  {"leader", 0, "Be the fmp leader of the server at the other end of stdin, "
   "a Unix socket.", &opt_leader, &opt_leader, 0, GET_BOOL, NO_ARG,
   0, 0, 0, 0, 0, 0},
  {"trust-server", 0, "With --leader and no other option: the server starts "
   "its own leader so, which loads any library the server names and doesn't "
   "look at who is connected.", &opt_trust_server, &opt_trust_server, 0,
   GET_BOOL, NO_ARG, 0, 0, 0, 0, 0, 0},
  {"listen", 0, "Listen on a Unix socket of this path, and be a leader for "
   "each connection.", &opt_listen, &opt_listen, 0, GET_STR, REQUIRED_ARG,
   0, 0, 0, 0, 0, 0},
  {"user", 0, "With --listen, when root starts it: the user it becomes "
   "before it takes a connection.", &opt_user, &opt_user, 0, GET_STR,
   REQUIRED_ARG, 0, 0, 0, 0, 0, 0},
  {"languages", 0, "The languages it runs, separated by commas; each is the "
   "name of a language or of its plugin. It refuses the others, and the "
   "server asks the next leader. The default is all.",
   &opt_languages, &opt_languages, 0, GET_STR, REQUIRED_ARG,
   0, 0, 0, 0, 0, 0},
  {"plugin-dir", 0, "The directory of the language plugins. The server's is "
   "never used.", &opt_plugin_dir, &opt_plugin_dir, 0, GET_STR, REQUIRED_ARG,
   0, 0, 0, 0, 0, 0},
  {"cache-dir", 0, "The directory in which each language plugin keeps what "
   "it makes of its libraries, in place of the server's "
   "psm_fenced_cache_dir.", &opt_cache_dir, &opt_cache_dir, 0, GET_STR,
   REQUIRED_ARG, 0, 0, 0, 0, 0, 0},
  {"allow-user", 0, "The user whose server may connect. The default is the "
   "user of the leader.", &opt_allow_user, &opt_allow_user, 0, GET_STR,
   REQUIRED_ARG, 0, 0, 0, 0, 0, 0},
  {0, 0, 0, 0, 0, 0, GET_NO_ARG, NO_ARG, 0, 0, 0, 0, 0, 0}
};

static my_bool get_one_option(const struct my_option *, const char *,
                              const char *)
{
  return 0;
}


static void usage()
{
  printf("mariadbfmp, of MariaDB %s: runs fenced routines for the server\n"
         "usage: mariadbfmp --leader [options], with a socket on fd 0\n"
         "       mariadbfmp --listen=PATH [options]\n"
         "       mariadbfmp LIBRARY PLUGIN, with one on fd 3\n",
         MYSQL_SERVER_VERSION);
  my_print_help(options);
}


/* A directory which must be there: the leader goes to / */
static bool real_dir(const char *option, const char *dir, std::string *to)
{
  char path[FN_REFLEN];
  MY_STAT stat;
  if (!*dir || my_realpath(path, dir, MYF(0)) ||
      !my_stat(path, &stat, MYF(0)) || !MY_S_ISDIR(stat.st_mode))
  {
    fprintf(stderr, "mariadbfmp: --%s: '%s' is not a directory\n", option,
            dir);
    return true;
  }
  to->assign(path);
  return false;
}


static bool user_id(const char *option, const char *name, uid_t *uid)
{
  struct passwd *user= getpwnam(name);
  char *end;
  unsigned long number;
  if (user)
    *uid= user->pw_uid;
  else if (my_isdigit(&my_charset_latin1, *name) &&
           (number= strtoul(name, &end, 10), !*end))
    *uid= (uid_t) number;
  else
  {
    fprintf(stderr, "mariadbfmp: --%s: there is no user '%s'\n", option, name);
    return true;
  }
  return false;
}


/* The names in --languages, without the spaces around them */
static bool read_languages(std::vector<std::string> *names)
{
  std::string list(opt_languages);
  for (size_t at= 0; at <= list.size(); )
  {
    size_t end= MY_MIN(list.find(',', at), list.size());
    size_t first= list.find_first_not_of(" \t", at);
    if (first >= end)           // npos too
    {
      fprintf(stderr, "mariadbfmp: --languages: a name is missing\n");
      return true;
    }
    size_t last= list.find_last_not_of(" \t", end - 1);
    names->push_back(list.substr(first, last - first + 1));
    at= end + 1;
  }
  return false;
}


int fmp_read_options(int argc, char **argv, Fmp_leader_options *leader)
{
  int count= argc;
  /* A copy, as my_getopt takes out what it has read */
  std::vector<char *> copy(argv, argv + argc + 1);
  argv= copy.data();
  if (handle_options(&argc, &argv, options, get_one_option))
    return 2;
  if (opt_help)
  {
    usage();
    return 0;
  }
  if (argc)
  {
    fprintf(stderr, "mariadbfmp: '%s' is not an option\n", *argv);
    return 2;
  }
  if (opt_leader ? opt_listen || opt_user : !opt_listen)
  {
    fprintf(stderr, "mariadbfmp: either --leader, or --listen, which can "
            "have --user\n");
    return 2;
  }
  if (opt_trust_server && (!opt_leader || count != 3))
  {
    fprintf(stderr, "mariadbfmp: --trust-server is only for the server's own "
            "leader\n");
    return 2;
  }
  if (opt_listen)
    leader->listen= opt_listen;
  if (opt_user)
    leader->user= opt_user;
  leader->external= !opt_trust_server;
  leader->plugin_dir= PLUGINDIR;
  if ((opt_languages && read_languages(&leader->languages)) ||
      (opt_plugin_dir &&
       real_dir("plugin-dir", opt_plugin_dir, &leader->plugin_dir)) ||
      (opt_allow_user &&
       user_id("allow-user", opt_allow_user, &leader->allow_uid)))
    return 2;
  if (opt_cache_dir)
  {
    /* The plugins make it when they need it */
    char path[FN_REFLEN];
    my_load_path(path, opt_cache_dir, NULL);
    leader->cache_dir= path;
  }
  return -1;
}


/* The names are compared as the server does (psm_same_name()) */
bool Fmp_leader_options::runs(const std::string &plugin,
                              const std::string &language) const
{
  CHARSET_INFO *cs= &my_charset_utf8mb3_general_ci;
  if (languages.empty())
    return true;
  for (const std::string &name : languages)
    for (const std::string *is : { &plugin, &language })
      if (is->size() == name.size() &&
          !my_strnncoll(cs, (const uchar *) is->data(), is->size(),
                        (const uchar *) name.data(), name.size()))
        return true;
  return false;
}
