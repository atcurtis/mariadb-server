/* Copyright (c) 2026 Antony T Curtis

   This program is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation; version 2 of the License.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with this program; if not, write to the Free Software
   Foundation, Inc., 31 Milk Street, # 960789, Boston, MA 02196 USA */

/*
  An example of a plugin for the audit debug class, and its test: it writes
  the events of the sessions which ask for it to audit_debug_test.log in the
  data directory. They need the cookie 'test' for that.
*/

#include <my_global.h>
#include <stdio.h>
#include <string.h>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <mysql/plugin.h>
#include <mysql/plugin_audit.h>

#define LOG_NAME "audit_debug_test.log"
#define OWN_PREFIX "audit_debug_test_"

static FILE *trace_file;
static std::mutex LOCK_trace;
/* The sessions which wait, under LOCK_trace */
static std::set<unsigned long long> paused;
/*
  What each session had the trace set to at its last event, under LOCK_trace:
  the variable can't be read during RAISE and LOG. To set it is an event too
*/
static std::map<unsigned long long, bool> traced;
static const struct mariadb_audit_debug_services *services;

/* Turning the trace on empties the log */
static void trace_update(MYSQL_THD, struct st_mysql_sys_var *, void *var,
                         const void *save)
{
  my_bool on= *static_cast<const my_bool *>(save);
  LOCK_trace.lock();
  if (on && trace_file)
    trace_file= freopen(LOG_NAME, "w", trace_file);
  LOCK_trace.unlock();
  *static_cast<my_bool *>(var)= on;
}

static MYSQL_THDVAR_BOOL(trace, PLUGIN_VAR_OPCMDARG,
                         "Write the debug events of this session to "
                         LOG_NAME, NULL, trace_update, FALSE);

static MYSQL_THDVAR_BOOL(variables, PLUGIN_VAR_OPCMDARG,
                         "Write the variables of the routine and its callers "
                         "too, and the lines of each routine it enters",
                         NULL, NULL, FALSE);

static MYSQL_THDVAR_BOOL(source, PLUGIN_VAR_OPCMDARG,
                         "Write the source of a routine when it begins",
                         NULL, NULL, FALSE);

static MYSQL_THDVAR_STR(set, PLUGIN_VAR_RQCMDARG | PLUGIN_VAR_MEMALLOC,
                        "line:frame:name=value, for each time that a "
                        "statement at that line begins. The name can have "
                        "parts, as r.a, and NULL is a value",
                        NULL, NULL, NULL);

static MYSQL_THDVAR_STR(show, PLUGIN_VAR_RQCMDARG | PLUGIN_VAR_MEMALLOC,
                        "Variables to write at each statement, which are not "
                        "the routine's: user:x, session:x or global:x, with a "
                        "space between them. Without a name, how many there "
                        "are, and if they are in order",
                        NULL, NULL, NULL);

static MYSQL_THDVAR_UINT(pause, PLUGIN_VAR_RQCMDARG,
                         "A line to wait at", NULL, NULL, 0, 0, UINT_MAX, 1);

/* Lines for the error log, of each level */
static int log_check(MYSQL_THD thd, struct st_mysql_sys_var *, void *save,
                     struct st_mysql_value *value)
{
  char buff[80];
  int length= sizeof(buff);
  const char *text= value->val_str(value, buff, &length);
  if (text)
    text= thd_strmake(thd, text, length);
  *static_cast<const char **>(save)= text;
  if (!text)
    return 0;
  my_printf_error(1105, "%s, a note", ME_ERROR_LOG_ONLY | ME_NOTE, text);
  my_printf_error(1105, "%s, a warning", ME_ERROR_LOG_ONLY | ME_WARNING, text);
  my_printf_error(1105, "%s, an error", ME_ERROR_LOG_ONLY, text);
  return 0;
}

static MYSQL_THDVAR_STR(log, PLUGIN_VAR_RQCMDARG | PLUGIN_VAR_MEMALLOC,
                        "A text for the error log, now and, as a note, in the "
                        "event of each statement", log_check, NULL, NULL);

/* A note says if the session with this number has this cookie */
static int check_cookie(MYSQL_THD, struct st_mysql_sys_var *, void *save,
                        struct st_mysql_value *value)
{
  char buff[80];
  int length= sizeof(buff);
  const char *text= value->val_str(value, buff, &length);
  const char *cookie= text ? strchr(text, ':') : NULL;
  *static_cast<const char **>(save)= NULL;
  if (cookie++)
    my_printf_error(1105, "%s", ME_NOTE,
                    services->check_cookie(strtoull(text, NULL, 10),
                                           cookie, text + length - cookie) ?
                    "refused" : "agreed");
  return 0;
}

static MYSQL_THDVAR_STR(cookie, PLUGIN_VAR_RQCMDARG | PLUGIN_VAR_MEMALLOC,
                        "session:cookie, to ask if it has that",
                        check_cookie, NULL, NULL);

static my_bool resume;

/* Whatever it is set to, those which wait go on */
static void resume_update(MYSQL_THD, struct st_mysql_sys_var *, void *,
                          const void *)
{
  std::set<unsigned long long> ids;
  LOCK_trace.lock();
  ids.swap(paused);
  LOCK_trace.unlock();
  for (unsigned long long id : ids)
    services->wake(id);
}

static MYSQL_SYSVAR_BOOL(resume, resume, PLUGIN_VAR_OPCMDARG,
                         "Let the sessions which wait go on",
                         NULL, resume_update, FALSE);

/*
  A session is let go of by the thread which began its command: the dap plugin
  keeps what it knows of the command for that thread. A connection which
  installs the plugin is let go of too, without having been asked
*/
static std::map<MYSQL_THD, std::thread::id> asked;   ///< under LOCK_trace
static unsigned long elsewhere;

static MYSQL_SYSVAR_ULONG(released_elsewhere, elsewhere,
                          PLUGIN_VAR_READONLY | PLUGIN_VAR_NOCMDOPT,
                          "How often a session was let go of by another thread",
                          NULL, NULL, 0, 0, ULONG_MAX, 0);

static struct st_mysql_sys_var *system_variables[]=
{
  MYSQL_SYSVAR(trace),
  MYSQL_SYSVAR(variables),
  MYSQL_SYSVAR(source),
  MYSQL_SYSVAR(set),
  MYSQL_SYSVAR(show),
  MYSQL_SYSVAR(pause),
  MYSQL_SYSVAR(resume),
  MYSQL_SYSVAR(log),
  MYSQL_SYSVAR(cookie),
  MYSQL_SYSVAR(released_elsewhere),
  NULL
};


static void print_routine(const struct mariadb_event_debug *event)
{
  fprintf(trace_file, " %s", event->routine_type);
  if (event->routine.length)
    fprintf(trace_file, " %.*s.%.*s",
            (int) event->database.length, event->database.str,
            (int) event->routine.length, event->routine.str);
  if (event->package.length)
    fprintf(trace_file, " package=%.*s",
            (int) event->package.length, event->package.str);
  if (strncmp(event->language.str, "SQL", event->language.length))
    fprintf(trace_file, " language=%.*s",
            (int) event->language.length, event->language.str);
}


static void print_condition(const struct mariadb_event_debug *event)
{
  static const char *levels[]= { "note", "warning", "error" };
  fprintf(trace_file, " line=%u depth=%u %s %u %s ",
          event->line, event->depth, levels[event->condition.level],
          event->condition.error_code, event->condition.sqlstate);
  /* It can have what the routine keeps from the user */
  if (event->routine_type && !event->source_visible)
    fprintf(trace_file, "(not visible)\n");
  else
    fprintf(trace_file, "%.*s\n", (int) event->condition.message.length,
            event->condition.message.str);
}


#define MAX_PATH 4

static void print_variable(MYSQL_THD thd, unsigned int frame,
                           unsigned int *path, unsigned int length)
{
  struct mariadb_audit_debug_value value;
  fprintf(trace_file, "  %*s", (int) length * 2, "");
  if (services->variable(thd, frame, path, length, &value))
  {
    fprintf(trace_file, "failed\n");
    return;
  }
  fprintf(trace_file, "%.*s %.*s", (int) value.name.length, value.name.str,
          (int) value.type.length, value.type.str);
  if (value.is_null)
    fprintf(trace_file, " NULL\n");
  else if (value.children)
    fprintf(trace_file, " (%u)\n", value.children);
  else
    fprintf(trace_file, " '%.*s'\n",
            (int) value.value.length, value.value.str);
  for (unsigned int i= 0; i < value.children && length < MAX_PATH; i++)
  {
    path[length]= i;
    print_variable(thd, frame, path, length + 1);
  }
}


static void print_frames(MYSQL_THD thd)
{
  struct mariadb_audit_debug_frame frame;
  unsigned int path[MAX_PATH];
  for (unsigned int i= 0; !services->frame(thd, i, &frame); i++)
  {
    fprintf(trace_file, "  frame %u %s %.*s", i, frame.routine_type,
            (int) frame.routine.length, frame.routine.str);
    if (frame.package.length)
      fprintf(trace_file, " package=%.*s",
              (int) frame.package.length, frame.package.str);
    fprintf(trace_file, " line=%u visible=%d own=%d\n",
            frame.line, frame.source_visible, frame.own_rights);
    for (path[0]= 0; path[0] < frame.variables; path[0]++)
      print_variable(thd, i, path, 1);
  }
}


static void print_return_value(MYSQL_THD thd)
{
  struct mariadb_audit_debug_value value;
  if (services->return_value(thd, &value))
    return;
  fprintf(trace_file, "  returns %.*s", (int) value.type.length,
          value.type.str);
  if (value.is_null)
    fprintf(trace_file, " NULL\n");
  else
    fprintf(trace_file, " '%.*s'\n",
            (int) value.value.length, value.value.str);
}


static void print_lines(MYSQL_THD thd)
{
  unsigned int lines[100];
  unsigned int n= services->lines(thd, 0, lines, 100);
  fprintf(trace_file, "  lines:");
  for (unsigned int i= 0; i < n && i < 100; i++)
    fprintf(trace_file, " %u", lines[i]);
  fprintf(trace_file, "\n");
}


/* Each line with its number, for the routine and those which called it */
static void print_source(MYSQL_THD thd)
{
  struct mariadb_audit_debug_frame frame;
  for (unsigned int i= 0; !services->frame(thd, i, &frame); i++)
  {
    MYSQL_CONST_LEX_STRING source;
    if (services->source(thd, i, &source))
    {
      fprintf(trace_file, "  source %u: none\n", i);
      continue;
    }
    fprintf(trace_file, "  source %u:\n", i);
    const char *pos= source.str, *end= pos + source.length;
    for (unsigned int line= 1; pos < end; line++)
    {
      const char *eol= static_cast<const char *>(memchr(pos, '\n', end - pos));
      if (!eol)
        eol= end;
      fprintf(trace_file, "  %u: %.*s\n", line, (int) (eol - pos), pos);
      pos= eol + 1;
    }
  }
}


/* Do what audit_debug_test_set says */
static void set_variable(MYSQL_THD thd, unsigned int at, const char *what)
{
  unsigned int line, frame, path[MAX_PATH], length= 0;
  int start= 0;
  struct mariadb_audit_debug_value value;
  if (sscanf(what, "%u:%u:%n", &line, &frame, &start) < 2 || !start ||
      line != at)
    return;
  const char *name= what + start, *to= strchr(name, '=');
  if (!to)
    return;
  bool failed= false;
  while (!failed && name < to && length < MAX_PATH)
  {
    size_t len= strcspn(name, ".=");
    for (path[length]= 0;
         !(failed= services->variable(thd, frame, path, length + 1, &value));
         path[length]++)
      if (value.name.length == len && !memcmp(value.name.str, name, len))
        break;
    name+= len + 1;
    length++;
  }
  to++;
  if (!failed)
    failed= services->set_variable(thd, frame, path, length, to, strlen(to),
                                   !strcmp(to, "NULL"));
  fprintf(trace_file, "  set %s: %s\n", what + start,
          failed ? "failed" : "done");
}


/* What audit_debug_test_show asks for */
static void show_others(MYSQL_THD thd, const char *what)
{
  static const char *kinds[]= { "local", "user", "session", "global" };
  while (*what)
  {
    size_t length= strcspn(what, " "), colon= strcspn(what, ":");
    const char *name= what + colon + 1;
    int kind= 0;
    while (kind < 3 && strncmp(kinds[kind], what, colon))
      kind++;
    fprintf(trace_file, "  show %.*s =", (int) length, what);
    if (colon + 1 < length)
    {
      struct mariadb_audit_debug_value value;
      if (services->other_variable(thd, kind, name, length - colon - 1,
                                   &value))
        fprintf(trace_file, " none\n");
      else if (value.is_null)
        fprintf(trace_file, " %.*s NULL\n", (int) value.type.length,
                value.type.str);
      else
        fprintf(trace_file, " %.*s '%.*s'\n", (int) value.type.length,
                value.type.str, (int) value.value.length, value.value.str);
    }
    else
    {
      static MYSQL_CONST_LEX_STRING names[5000];
      unsigned int n= services->variable_names(thd, kind, names, 5000);
      bool sorted= true, cookie= false;
      for (unsigned int i= 0; i < n && i < 5000; i++)
      {
        sorted= sorted && (!i || strcmp(names[i - 1].str, names[i].str) < 0);
        cookie= cookie || !strcmp(names[i].str, "debug_dap_cookie");
      }
      if (n < 10)
        fprintf(trace_file, " %u", n);
      else
        fprintf(trace_file, " many");
      fprintf(trace_file, "%s%s, first of 1: %u", sorted ? " sorted" : "",
              cookie ? " with the cookie" : "",
              services->variable_names(thd, kind, names, 1) == n);
      /* A name is valid until the next call */
      unsigned int unreadable= 0;
      for (unsigned int i= 0; i < n && i < 5000; i++)
      {
        struct mariadb_audit_debug_value value;
        services->variable_names(thd, kind, names, 5000);
        std::string one(names[i].str, names[i].length);
        unreadable+= services->other_variable(thd, kind, one.data(),
                                              one.length(), &value);
      }
      fprintf(trace_file, ", unreadable: %u\n", unreadable);
    }
    what+= length;
    what+= strspn(what, " ");
  }
}


/* Let the session wait until audit_debug_test_resume or a KILL */
static void wait_here(MYSQL_THD thd, unsigned long long thread_id)
{
  int res= MARIADB_AUDIT_DEBUG_WOKEN;
  LOCK_trace.lock();
  paused.insert(thread_id);
  while (paused.count(thread_id) && res != MARIADB_AUDIT_DEBUG_KILLED)
  {
    LOCK_trace.unlock();
    res= services->wait(thd, 1000);
    LOCK_trace.lock();
  }
  paused.erase(thread_id);
  if (trace_file && THDVAR(thd, trace))
  {
    fprintf(trace_file, "  waited: %s\n",
            res == MARIADB_AUDIT_DEBUG_KILLED ? "killed" : "resumed");
    fflush(trace_file);
  }
  LOCK_trace.unlock();
}


static void notify(MYSQL_THD thd, unsigned int event_class, const void *data)
{
  if (event_class != MARIADB_AUDIT_DEBUG_CLASS)
    return;

  const struct mariadb_event_debug *event=
    static_cast<const struct mariadb_event_debug *>(data);

  if (event->event_subclass == MARIADB_AUDIT_DEBUG_ATTACH)
  {
    LOCK_trace.lock();
    asked[thd]= std::this_thread::get_id();
    LOCK_trace.unlock();
    if (!services->check_cookie(event->thread_id, "test", 4))
      *event->attach.wanted= 1;
    return;
  }

  /* The server may hold any lock, and THDVAR can take one */
  const bool only_note= event->event_subclass == MARIADB_AUDIT_DEBUG_RAISE ||
                        event->event_subclass == MARIADB_AUDIT_DEBUG_LOG;
  bool trace= !only_note && THDVAR(thd, trace);

  LOCK_trace.lock();
  if (only_note)
  {
    std::map<unsigned long long, bool>::iterator it= traced.find(event->thread_id);
    trace= it != traced.end() ? it->second : THDVAR((MYSQL_THD) NULL, trace);
  }
  else
    traced[event->thread_id]= trace;
  if (trace_file && trace)
  {
    switch (event->event_subclass)
    {
    case MARIADB_AUDIT_DEBUG_ENTER:
      fprintf(trace_file, "ENTER");
      print_routine(event);
      fprintf(trace_file, " depth=%u\n", event->depth);
      if (THDVAR(thd, source))
        print_source(thd);
      if (THDVAR(thd, variables))
      {
        print_lines(thd);
        print_frames(thd);
      }
      break;
    case MARIADB_AUDIT_DEBUG_LEAVE:
      fprintf(trace_file, "LEAVE");
      print_routine(event);
      fprintf(trace_file, " depth=%u\n", event->depth);
      if (THDVAR(thd, variables))
        print_return_value(thd);
      break;
    case MARIADB_AUDIT_DEBUG_RETURN:
      fprintf(trace_file, "RETURN");
      print_routine(event);
      fprintf(trace_file, " line=%u depth=%u\n", event->line, event->depth);
      if (THDVAR(thd, variables))
        print_return_value(thd);
      break;
    case MARIADB_AUDIT_DEBUG_CONDITION:
      fprintf(trace_file, "CONDITION");
      print_routine(event);
      fprintf(trace_file, " handled=%d", event->condition.handled);
      print_condition(event);
      break;
    case MARIADB_AUDIT_DEBUG_RAISE:
      fprintf(trace_file, "RAISE");
      if (event->routine_type)
        print_routine(event);
      print_condition(event);
      break;
    case MARIADB_AUDIT_DEBUG_VARIABLE:
    {
      static const char *kinds[]= { "local", "user", "session", "global" };
      /* Its own are how a test asks for the trace, and not worth a line */
      if (event->variable.name.length > sizeof(OWN_PREFIX) - 1 &&
          !strncmp(event->variable.name.str, OWN_PREFIX,
                   sizeof(OWN_PREFIX) - 1))
        break;
      fprintf(trace_file, "VARIABLE");
      if (event->routine_type)
        print_routine(event);
      fprintf(trace_file, " line=%u depth=%u %s %.*s\n", event->line,
              event->depth, kinds[event->variable.kind],
              (int) event->variable.name.length, event->variable.name.str);
      break;
    }
    case MARIADB_AUDIT_DEBUG_LOG:
    {
      static const char *levels[]= { "note", "warning", "error" };
      fprintf(trace_file, "LOG");
      if (event->routine_type)
        print_routine(event);
      fprintf(trace_file, " line=%u %s %.*s\n", event->line,
              levels[event->log.level],
              (int) event->log.message.length, event->log.message.str);
      break;
    }
    case MARIADB_AUDIT_DEBUG_RESET:
      fprintf(trace_file, "RESET\n");
      break;
    case MARIADB_AUDIT_DEBUG_STATEMENT:
      fprintf(trace_file, "STATEMENT");
      print_routine(event);
      fprintf(trace_file, " line=%u depth=%u\n", event->line, event->depth);
      if (THDVAR(thd, log))
        my_printf_error(1105, "%s, in an event", ME_ERROR_LOG_ONLY | ME_NOTE,
                        THDVAR(thd, log));
      if (THDVAR(thd, set))
        set_variable(thd, event->line, THDVAR(thd, set));
      if (THDVAR(thd, show))
        show_others(thd, THDVAR(thd, show));
      if (THDVAR(thd, variables))
        print_frames(thd);
      break;
    }
    fflush(trace_file);
  }
  LOCK_trace.unlock();

  if (event->event_subclass == MARIADB_AUDIT_DEBUG_STATEMENT &&
      THDVAR(thd, pause) && event->line == THDVAR(thd, pause))
    wait_here(thd, event->thread_id);
}


static int init(void *arg)
{
  services= static_cast<const struct mariadb_audit_debug_services *>(arg);
  /* It may have more than this one knows, but not less */
  if (services->version < MARIADB_AUDIT_DEBUG_SERVICES_VERSION ||
      services->version >> 8 != MARIADB_AUDIT_DEBUG_SERVICES_VERSION >> 8)
    return 1;
  if (!(trace_file= fopen(LOG_NAME, "w")))
    return 1;
  return 0;
}


static int deinit(void *)
{
  if (trace_file)
    fclose(trace_file);
  trace_file= NULL;
  return 0;
}


static void release_thd(MYSQL_THD thd)
{
  LOCK_trace.lock();
  auto it= asked.find(thd);
  if (it != asked.end())
  {
    if (it->second != std::this_thread::get_id())
      elsewhere++;
    asked.erase(it);
  }
  LOCK_trace.unlock();
}


static struct st_mysql_audit descriptor=
{
  MYSQL_AUDIT_INTERFACE_VERSION, release_thd, notify,
  { MARIADB_AUDIT_DEBUG_CLASSMASK }
};

maria_declare_plugin(audit_debug_test)
{
  MYSQL_AUDIT_PLUGIN,
  &descriptor,
  "AUDIT_DEBUG_TEST",
  "Antony T Curtis",
  "Writes the events of the audit debug class to a file",
  PLUGIN_LICENSE_GPL,
  init,
  deinit,
  0x0100,
  NULL,
  system_variables,
  "1.0",
  MariaDB_PLUGIN_MATURITY_STABLE
}
maria_declare_plugin_end;
