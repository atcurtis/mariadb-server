/* Copyright (c) 2007, 2013, Oracle and/or its affiliates. All rights reserved.

   This program is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation; version 2 of the License.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with this program; if not, write to the Free Software
   Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1335  USA */

#include "mariadb.h"
#include "sql_priv.h"
#include "mysqld.h"
#include "sql_audit.h"
#include "sp_head.h"
#include "sp_rcontext.h"
#include "sp_debug.h"

extern int initialize_audit_plugin(void *plugin);
extern int finalize_audit_plugin(void *plugin);

#ifndef EMBEDDED_LIBRARY

struct st_mysql_event_generic
{
  unsigned long event_class_mask[MYSQL_AUDIT_CLASS_MASK_SIZE];
  unsigned int event_class;
  const void *event;
};

unsigned long mysql_global_audit_mask[MYSQL_AUDIT_CLASS_MASK_SIZE];

static mysql_mutex_t LOCK_audit_mask;


static inline
void set_audit_mask(unsigned long *mask, uint event_class)
{
  mask[0]= 1;
  mask[0]<<= event_class;
}

static inline
void add_audit_mask(unsigned long *mask, const unsigned long *rhs)
{
  mask[0]|= rhs[0];
}

static inline
bool check_audit_mask(const unsigned long *lhs,
                      const unsigned long *rhs)
{
  return !(lhs[0] & rhs[0]);
}


/**
  Acquire and lock any additional audit plugins as required
  
  @param[in] thd
  @param[in] plugin
  @param[in] arg

  @retval FALSE Always  
*/

static my_bool acquire_plugins(THD *thd, plugin_ref plugin, void *arg)
{
  ulong *event_class_mask= (ulong*) arg;
  st_mysql_audit *data= plugin_data(plugin, struct st_mysql_audit *);

  /* Check if this plugin is interested in the event */
  if (check_audit_mask(data->class_mask, event_class_mask))
    return 0;

  /*
    Check if this plugin may already be registered. This will fail to
    acquire a newly installed plugin on a specific corner case where
    one or more event classes already in use by the calling thread
    are an event class of which the audit plugin has interest.
  */
  if (!check_audit_mask(data->class_mask, thd->audit_class_mask))
    return 0;
  
  /* Check if we need to initialize the array of acquired plugins */
  if (unlikely(!thd->audit_class_plugins.buffer))
  {
    /* specify some reasonable initialization defaults */
    my_init_dynamic_array(PSI_INSTRUMENT_ME, &thd->audit_class_plugins,
                          sizeof(plugin_ref), 16, 16, MYF(0));
  }
  
  /* lock the plugin and add it to the list */
  plugin= my_plugin_lock(NULL, plugin);
  insert_dynamic(&thd->audit_class_plugins, (uchar*) &plugin);

  return 0;
}


/**
  @brief Acquire audit plugins

  @param[in]   thd              MySQL thread handle
  @param[in]   event_class      Audit event class

  @details Ensure that audit plugins interested in given event
  class are locked by current thread.
*/
void mysql_audit_acquire_plugins(THD *thd, ulong *event_class_mask)
{
  DBUG_ENTER("mysql_audit_acquire_plugins");
  DBUG_ASSERT(thd);
  if (check_audit_mask(thd->audit_class_mask, event_class_mask))
  {
    plugin_foreach(thd, acquire_plugins, MYSQL_AUDIT_PLUGIN, event_class_mask);
    add_audit_mask(thd->audit_class_mask, event_class_mask);
    thd->audit_plugin_version= global_plugin_version;
  }
  DBUG_VOID_RETURN;
}


/**
  Check if there were changes in the state of plugins
  so we need to do the mysql_audit_release asap.

  @param[in] thd

*/

my_bool mysql_audit_release_required(THD *thd)
{
  return thd && (thd->audit_plugin_version != global_plugin_version);
}


/**
  Release any resources associated with the current thd.
  
  @param[in] thd

*/

void mysql_audit_release(THD *thd)
{
  plugin_ref *plugins, *plugins_last;
  
  if (!thd || !(thd->audit_class_plugins.elements))
    return;
  
  plugins= (plugin_ref*) thd->audit_class_plugins.buffer;
  plugins_last= plugins + thd->audit_class_plugins.elements;
  for (; plugins < plugins_last; plugins++)
  {
    st_mysql_audit *data= plugin_data(*plugins, struct st_mysql_audit *);
	
    /* Check to see if the plugin has a release method */
    if (!(data->release_thd))
      continue;

    /* Tell the plugin to release its resources */
    data->release_thd(thd);
  }

  /* Now we actually unlock the plugins */  
  plugin_unlock_list(NULL, (plugin_ref*) thd->audit_class_plugins.buffer,
                     thd->audit_class_plugins.elements);
  
  /* Reset the state of thread values */
  reset_dynamic(&thd->audit_class_plugins);
  bzero(thd->audit_class_mask, sizeof(thd->audit_class_mask));
  thd->audit_plugin_version= -1;
}


/**
  Initialize thd variables used by Audit
  
  @param[in] thd

*/

void mysql_audit_init_thd(THD *thd)
{
  bzero(&thd->audit_class_plugins, sizeof(thd->audit_class_plugins));
  bzero(thd->audit_class_mask, sizeof(thd->audit_class_mask));
  thd->debug_plugin= NULL;
  bzero((void *) &thd->debug_event, sizeof(thd->debug_event));
  thd->debug_event_busy= false;
  thd->debug_woken= false;
  init_sql_alloc(PSI_NOT_INSTRUMENTED, &thd->debug_event_root, 1024, 0, MYF(0));
}


/**
  Free thd variables used by Audit
  
  @param[in] thd
  @param[in] plugin
  @param[in] arg

  @retval FALSE Always  
*/

void mysql_audit_free_thd(THD *thd)
{
  DBUG_ASSERT(!thd->debug_plugin);
  mysql_audit_release(thd);
  DBUG_ASSERT(thd->audit_class_plugins.elements == 0);
  delete_dynamic(&thd->audit_class_plugins);
}

#ifdef HAVE_PSI_INTERFACE
static PSI_mutex_key key_LOCK_audit_mask;

static PSI_mutex_info all_audit_mutexes[]=
{
  { &key_LOCK_audit_mask, "LOCK_audit_mask", PSI_FLAG_GLOBAL}
};

static void init_audit_psi_keys(void)
{
  const char* category= "sql";
  int count;

  if (PSI_server == NULL)
    return;

  count= array_elements(all_audit_mutexes);
  PSI_server->register_mutex(category, all_audit_mutexes, count);
}
#endif /* HAVE_PSI_INTERFACE */

/**
  Initialize Audit global variables
*/

void mysql_audit_initialize()
{
#ifdef HAVE_PSI_INTERFACE
  init_audit_psi_keys();
#endif

  mysql_mutex_init(key_LOCK_audit_mask, &LOCK_audit_mask, MY_MUTEX_INIT_FAST);
  bzero(mysql_global_audit_mask, sizeof(mysql_global_audit_mask));
  sp_debug_initialize();
}


/**
  Finalize Audit global variables  
*/

void mysql_audit_finalize()
{
  sp_debug_finalize();
  mysql_mutex_destroy(&LOCK_audit_mask);
}


/**
  Initialize an Audit plug-in

  @param[in] plugin

  @retval FALSE  OK
  @retval TRUE   There was an error.
*/

int initialize_audit_plugin(void *plugin_)
{
  st_plugin_int *plugin= static_cast<st_plugin_int *>(plugin_);
  st_mysql_audit *data= (st_mysql_audit*) plugin->plugin->info;

  if (!data->event_notify || !data->class_mask[0])
  {
    sql_print_error("Plugin '%s' has invalid data.",
                    plugin->name.str);
    return 1;
  }

  /* What those of the debug class can do, also in threads of their own */
  void *services= data->class_mask[0] & MARIADB_AUDIT_DEBUG_CLASSMASK ?
                  const_cast<mariadb_audit_debug_services *>(&sp_debug_services) :
                  NULL;
  if (plugin->plugin->init && plugin->plugin->init(services))
  {
    sql_print_error("Plugin '%s' init function returned error.",
                    plugin->name.str);
    return 1;
  }

  /* Make the interface info more easily accessible */
  plugin->data= plugin->plugin->info;

  /* Add the bits the plugin is interested in to the global mask */
  mysql_mutex_lock(&LOCK_audit_mask);
  add_audit_mask(mysql_global_audit_mask, data->class_mask);
  mysql_mutex_unlock(&LOCK_audit_mask);

  /*
    Pre-acquire the newly installed audit plugin for events that
    may potentially occur further during INSTALL PLUGIN.

    When audit event is triggered, audit subsystem acquires interested
    plugins by walking through plugin list. Evidently plugin list
    iterator protects plugin list by acquiring LOCK_plugin, see
    plugin_foreach_with_mask().

    On the other hand [UN]INSTALL PLUGIN is acquiring LOCK_plugin
    rather for a long time.

    When audit event is triggered during [UN]INSTALL PLUGIN, plugin
    list iterator acquires the same lock (within the same thread)
    second time.

    This hack should be removed when LOCK_plugin is fixed so it
    protects only what it supposed to protect.

    See also mysql_install_plugin() and mysql_uninstall_plugin()
  */
  THD *thd= current_thd;
  if (thd)
  {
    acquire_plugins(thd, plugin_int_to_ref(plugin), data->class_mask);
    add_audit_mask(thd->audit_class_mask, data->class_mask);
  }

  return 0;
}


/**
  Performs a bitwise OR of the installed plugins event class masks

  @param[in] thd
  @param[in] plugin
  @param[in] arg

  @retval FALSE  always
*/
static my_bool calc_class_mask(THD *thd, plugin_ref plugin, void *arg)
{
  st_mysql_audit *data= plugin_data(plugin, struct st_mysql_audit *);
  if ((data= plugin_data(plugin, struct st_mysql_audit *)))
    add_audit_mask((unsigned long *) arg, data->class_mask);
  return 0;
}


/**
  Finalize an Audit plug-in
  
  @param[in] plugin

  @retval FALSE  OK
  @retval TRUE   There was an error.
*/
int finalize_audit_plugin(void *plugin_)
{
  st_plugin_int *plugin= static_cast<st_plugin_int *>(plugin_);
  int deinit_status= 0;
  unsigned long event_class_mask[MYSQL_AUDIT_CLASS_MASK_SIZE];
  
  if (plugin->plugin->deinit)
    deinit_status= plugin->plugin->deinit(NULL);
  
  plugin->data= NULL;
  bzero(&event_class_mask, sizeof(event_class_mask));

  /* Iterate through all the installed plugins to create new mask */

  /*
    LOCK_audit_mask/LOCK_plugin order is not fixed, but serialized with table
    lock on mysql.plugin.
  */
  mysql_mutex_lock(&LOCK_audit_mask);
  plugin_foreach(current_thd, calc_class_mask, MYSQL_AUDIT_PLUGIN,
                 &event_class_mask);

  /* Set the global audit mask */
  bmove(mysql_global_audit_mask, event_class_mask, sizeof(event_class_mask));
  mysql_mutex_unlock(&LOCK_audit_mask);

  return deinit_status;
}


/**
  Dispatches an event by invoking the plugin's event_notify method.  

  @param[in] thd
  @param[in] plugin
  @param[in] arg

  @retval FALSE  always
*/

static my_bool plugins_dispatch(THD *thd, plugin_ref plugin, void *arg)
{
  const struct st_mysql_event_generic *event_generic=
    (const struct st_mysql_event_generic *) arg;
  st_mysql_audit *data= plugin_data(plugin, struct st_mysql_audit *);

  /* Check to see if the plugin is interested in this event */
  if (!check_audit_mask(data->class_mask, event_generic->event_class_mask))
    data->event_notify(thd, event_generic->event_class, event_generic->event);

  return 0;
}


/**
  Distributes an audit event to plug-ins

  @param[in] thd
  @param[in] event_class
  @param[in] event
*/

void mysql_audit_notify(THD *thd, uint event_class, const void *event)
{
  struct st_mysql_event_generic event_generic;
  event_generic.event_class= event_class;
  event_generic.event= event;
  set_audit_mask(event_generic.event_class_mask, event_class);
  /*
    Check if we are doing a slow global dispatch. This event occurs when
    thd == NULL as it is not associated with any particular thread.
  */
  if (unlikely(!thd))
  {
    plugin_foreach(thd, plugins_dispatch, MYSQL_AUDIT_PLUGIN, &event_generic);
  }
  else
  {
    plugin_ref *plugins, *plugins_last;

    mysql_audit_acquire_plugins(thd, event_generic.event_class_mask);

    /* Use the cached set of audit plugins */
    plugins= (plugin_ref*) thd->audit_class_plugins.buffer;
    plugins_last= plugins + thd->audit_class_plugins.elements;

    for (; plugins < plugins_last; plugins++)
      plugins_dispatch(thd, *plugins, &event_generic);
  }
}


/** From now on the event is about the routine being executed */

static void debug_set_routine(THD *thd, Sp_debug_frame *frame)
{
  mariadb_event_debug *event= &thd->debug_event;
  const sp_head *sp= frame->sp;
  memcpy(frame->caller_event, (void *) event, sizeof(frame->caller_event));
  frame->in_event= true;
  event->routine_type= sp->m_handler->type_str();
  event->database= sp->m_db;
  event->routine= sp->m_name;
  event->package= sp->m_parent ? sp->m_parent->m_name : null_clex_str;
  event->language= sp->chistics().is_external() ? sp->chistics().language :
                                                  "SQL"_LEX_CSTRING;
  event->depth= frame->depth;
  event->own_rights= frame->own_rights;
}


/** That routine has ended: the event is about its caller again, if any */

void mysql_audit_debug_return(THD *thd)
{
  const Sp_debug_frame *frame= thd->debug_frame;
  memcpy((void *) &thd->debug_event, frame->caller_event,
         sizeof(frame->caller_event));
}


/**
  Begin an event of the debug class

  What is before the union only changes when it has to. Who asks for an event
  sets all of its part of the union.

  @param thd       Thread handle
  @param subclass  MARIADB_AUDIT_DEBUG_xxx

  @return the event, with what is known about any of them, or NULL if the
          session is in the middle of another
*/

static mariadb_event_debug *debug_begin(THD *thd, uint subclass)
{
  if (thd->debug_event_busy)
    return NULL;
  thd->debug_event_busy= true;
  mariadb_event_debug *event= &thd->debug_event;
  if (Sp_debug_frame *frame= thd->debug_frame)
  {
    if (unlikely(!frame->in_event))
      debug_set_routine(thd, frame);
    event->line= frame->line;
    event->source_visible= frame->source_visible > 0;
  }
  event->event_subclass= subclass;
  event->may_block= 0;
  event->thread_id= thd->thread_id;
  event->query_id= thd->query_id;
  return event;
}


/** The session is where it can wait: between two instructions */

static void debug_set_may_block(THD *thd, mariadb_event_debug *event)
{
  /* Now, as this takes locks: RAISE can only have what is known */
  if (thd->debug_frame)
    event->source_visible= sp_debug_source_visible(thd, thd->debug_frame);
  event->may_block= 1;
}


/** Tell the plugin, which the session holds: this takes no lock */

static void debug_end(THD *thd)
{
  plugin_data(thd->debug_plugin, st_mysql_audit *)->
    event_notify(thd, MARIADB_AUDIT_DEBUG_CLASS, &thd->debug_event);
  free_root(&thd->debug_event_root, MYF(0));
  thd->debug_event_busy= false;
}


static void debug_set_condition(mariadb_event_debug *event, uint error_code,
                                const char *sqlstate,
                                Sql_condition::enum_warning_level level,
                                const char *message, bool handled= false)
{
  event->condition.error_code= error_code;
  event->condition.sqlstate= sqlstate;
  event->condition.level=
    level == Sql_condition::WARN_LEVEL_ERROR ? MARIADB_AUDIT_DEBUG_ERROR :
    level == Sql_condition::WARN_LEVEL_WARN ? MARIADB_AUDIT_DEBUG_WARNING :
                                              MARIADB_AUDIT_DEBUG_NOTE;
  event->condition.message.str= message;
  event->condition.message.length= strlen(message);
  event->condition.handled= handled;
}


/** ENTER, LEAVE, STATEMENT and RETURN, of the routine being executed */

void mysql_audit_debug(THD *thd, uint subclass)
{
  if (mariadb_event_debug *event= debug_begin(thd, subclass))
  {
    debug_set_may_block(thd, event);
    debug_end(thd);
  }
}


/**
  CONDITION, if an instruction has left an error, or a warning which the
  routine handles

  @param thd    Thread handle
  @param instr  The instruction
*/

void mysql_audit_debug_condition(THD *thd, const sp_instr *instr)
{
  const Diagnostics_area *da= thd->get_stmt_da();
  const Sql_condition *cond= NULL;
  bool handled= !thd->is_fatal_error &&
                thd->spcont->find_condition_handler(thd, instr, &cond);

  if (!handled && !thd->is_error())
    return;

  if (mariadb_event_debug *event= debug_begin(thd,
                                              MARIADB_AUDIT_DEBUG_CONDITION))
  {
    debug_set_may_block(thd, event);
    if (thd->is_error())
      debug_set_condition(event, da->sql_errno(), da->get_sqlstate(),
                          Sql_condition::WARN_LEVEL_ERROR, da->message(),
                          handled);
    else
      debug_set_condition(event, cond->get_sql_errno(), cond->get_sqlstate(),
                          cond->get_level(), cond->get_message_text(),
                          handled);
    debug_end(thd);
  }
}


/** RAISE, for an error or a warning which goes to the diagnostics area */

void mysql_audit_debug_raise(THD *thd, uint error_code, const char *sqlstate,
                             Sql_condition::enum_warning_level level,
                             const char *message)
{
  if (mariadb_event_debug *event= debug_begin(thd, MARIADB_AUDIT_DEBUG_RAISE))
  {
    debug_set_condition(event, error_code, sqlstate, level, message);
    debug_end(thd);
  }
}


/** VARIABLE, for a user or a system variable */

void mysql_audit_debug_variable(THD *thd,
                                enum mariadb_audit_debug_variable kind,
                                const LEX_CSTRING &name)
{
  if (mariadb_event_debug *event= debug_begin(thd,
                                              MARIADB_AUDIT_DEBUG_VARIABLE))
  {
    event->variable.kind= kind;
    event->variable.name= name;
    debug_end(thd);
  }
}


/**
  VARIABLE, for one of a routine

  @param thd    Thread handle
  @param ctx    Where it is
  @param name   The variable
  @param key    The key, if it is in an element of an array, or NULL
  @param field  The field, if it is one, or NULL
*/

void mysql_audit_debug_local(THD *thd, const sp_rcontext *ctx,
                             const LEX_CSTRING &name, const LEX_CSTRING *key,
                             const LEX_CSTRING *field)
{
  /* A routine which is not in the list yet is only given its arguments */
  const Sp_debug_frame *frame= thd->debug_frame;
  while (frame && frame->ctx != ctx &&
         !(frame->sp->m_parent && frame->sp->m_parent->m_rcontext == ctx))
    frame= frame->caller;
  if (!frame)
    return;

  mariadb_event_debug *event= debug_begin(thd, MARIADB_AUDIT_DEBUG_VARIABLE);
  if (!event)
    return;
  event->variable.kind= MARIADB_AUDIT_DEBUG_LOCAL;
  event->variable.name= name;
  if (key || field)
  {
    size_t size= name.length + (key ? key->length + 4 : 0) +
                 (field ? field->length + 1 : 0) + 1;
    if (char *buf= (char *) alloc_root(&thd->debug_event_root, size))
    {
      event->variable.name.str= buf;
      event->variable.name.length= size - 1;
      memcpy(buf, name.str, name.length);
      buf+= name.length;
      if (key)
      {
        *buf++= '(';
        *buf++= '\'';
        memcpy(buf, key->str, key->length);
        buf+= key->length;
        *buf++= '\'';
        *buf++= ')';
      }
      if (field)
      {
        *buf++= '.';
        memcpy(buf, field->str, field->length);
        buf+= field->length;
      }
      *buf= 0;
    }
  }
  debug_end(thd);
}


/** RESET */

void mysql_audit_debug_reset(THD *thd)
{
  if (debug_begin(thd, MARIADB_AUDIT_DEBUG_RESET))
    debug_end(thd);
}


/** LOG, for a line of the error log */

void mysql_audit_debug_log(THD *thd, enum loglevel level,
                           const char *message, size_t length)
{
  if (mariadb_event_debug *event= debug_begin(thd, MARIADB_AUDIT_DEBUG_LOG))
  {
    event->log.level= level == ERROR_LEVEL ? MARIADB_AUDIT_DEBUG_ERROR :
                      level == WARNING_LEVEL ? MARIADB_AUDIT_DEBUG_WARNING :
                                               MARIADB_AUDIT_DEBUG_NOTE;
    event->log.message.str= message;
    event->log.message.length= length;
    debug_end(thd);
  }
}


/** ATTACH: ask a plugin of the debug class if it wants the session */

static my_bool debug_ask_plugin(THD *thd, plugin_ref plugin, void *)
{
  if (!(plugin_data(plugin, st_mysql_audit *)->class_mask[0] &
        MARIADB_AUDIT_DEBUG_CLASSMASK) ||
      !(thd->debug_plugin= my_plugin_lock(NULL, plugin)))
    return FALSE;

  int wanted= 0;
  if (mariadb_event_debug *event= debug_begin(thd, MARIADB_AUDIT_DEBUG_ATTACH))
  {
    event->attach.wanted= &wanted;
    debug_end(thd);
  }
  if (!wanted)
    mysql_audit_debug_release(thd);
  return wanted != 0;
}


/**
  Look for a plugin of the debug class which wants the session, when a command
  begins and the user has agreed. It is the one for all of the command
*/

void mysql_audit_debug_acquire(THD *thd)
{
  DBUG_ASSERT(!thd->debug_plugin);
  plugin_foreach(thd, debug_ask_plugin, MYSQL_AUDIT_PLUGIN, NULL);
}


/** Let go of it, when the command has ended */

void mysql_audit_debug_release(THD *thd)
{
  st_mysql_audit *data= plugin_data(thd->debug_plugin, st_mysql_audit *);
  if (data->release_thd)
    data->release_thd(thd);
  plugin_unlock(NULL, thd->debug_plugin);
  thd->debug_plugin= NULL;
}


#else /* EMBEDDED_LIBRARY */


void mysql_audit_acquire_plugins(THD *thd, ulong *event_class_mask)
{
}


void mysql_audit_initialize()
{
}


void mysql_audit_finalize()
{
}


int initialize_audit_plugin(void *plugin)
{
  return 1;
}


int finalize_audit_plugin(void *plugin)
{
  return 0;
}


void mysql_audit_release(THD *thd)
{
}

void mysql_audit_init_thd(THD *thd)
{
}

void mysql_audit_free_thd(THD *thd)
{
}

#endif /* EMBEDDED_LIBRARY */
