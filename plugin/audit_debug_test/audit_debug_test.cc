/* Copyright (c) 2007-2026 Antony T Curtis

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
  data directory.
*/

#include <my_global.h>
#include <stdio.h>
#include <string.h>
#include <mutex>
#include <mysql/plugin.h>
#include <mysql/plugin_audit.h>

#define LOG_NAME "audit_debug_test.log"

static FILE *trace_file;
static std::mutex LOCK_trace;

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

static struct st_mysql_sys_var *system_variables[]=
{
  MYSQL_SYSVAR(trace),
  NULL
};


static void print_routine(const struct mariadb_event_debug *event)
{
  fprintf(trace_file, " %s", event->routine_type);
  if (event->routine.length)
    fprintf(trace_file, " %.*s.%.*s",
            (int) event->database.length, event->database.str,
            (int) event->routine.length, event->routine.str);
  if (strncmp(event->language.str, "SQL", event->language.length))
    fprintf(trace_file, " language=%.*s",
            (int) event->language.length, event->language.str);
}


static void print_condition(const struct mariadb_event_debug *event)
{
  static const char *levels[]= { "note", "warning", "error" };
  fprintf(trace_file, " line=%u depth=%u %s %u %s %.*s\n",
          event->line, event->depth, levels[event->level], event->error_code,
          event->sqlstate, (int) event->message.length, event->message.str);
}


static void notify(MYSQL_THD thd, unsigned int event_class, const void *data)
{
  if (event_class != MARIADB_AUDIT_DEBUG_CLASS || !THDVAR(thd, trace))
    return;

  const struct mariadb_event_debug *event=
    static_cast<const struct mariadb_event_debug *>(data);

  LOCK_trace.lock();
  if (trace_file)
  {
    switch (event->event_subclass)
    {
    case MARIADB_AUDIT_DEBUG_ENTER:
      fprintf(trace_file, "ENTER");
      print_routine(event);
      fprintf(trace_file, " depth=%u\n", event->depth);
      break;
    case MARIADB_AUDIT_DEBUG_LEAVE:
      fprintf(trace_file, "LEAVE");
      print_routine(event);
      fprintf(trace_file, " depth=%u\n", event->depth);
      break;
    case MARIADB_AUDIT_DEBUG_CONDITION:
      fprintf(trace_file, "CONDITION");
      print_routine(event);
      fprintf(trace_file, " handled=%d", event->handled);
      print_condition(event);
      break;
    case MARIADB_AUDIT_DEBUG_RAISE:
      fprintf(trace_file, "RAISE");
      if (event->routine_type)
        print_routine(event);
      print_condition(event);
      break;
    case MARIADB_AUDIT_DEBUG_STATEMENT:
      fprintf(trace_file, "STATEMENT");
      print_routine(event);
      fprintf(trace_file, " line=%u depth=%u\n", event->line, event->depth);
      break;
    }
    fflush(trace_file);
  }
  LOCK_trace.unlock();
}


static int init(void *)
{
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


static struct st_mysql_audit descriptor=
{
  MYSQL_AUDIT_INTERFACE_VERSION, NULL, notify,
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
