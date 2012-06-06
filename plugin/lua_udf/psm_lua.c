/*
Copyright (c) 2008-2012 Antony T Curtis
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are
met:

    * Redistributions of source code must retain the above copyright
notice, this list of conditions and the following disclaimer.

    * Neither the name of External Language Stored Procedures for
MySQL nor the names of its contributors may be used to endorse or
promote products derived from this software without specific prior
written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
"AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
*/

#include <stdlib.h>
#include <my_global.h>
#include <my_sys.h>
#include <my_time.h>
#include <m_ctype.h>
#include <m_string.h>

#include <lua.h>
#include <luaxlib.h>
#include <lualib.h>

#include <mysql.h>
#include <mysqld_error.h>
#include <mysql/plugin.h>

#if !defined(__attribute__) && (defined(__cplusplus) || !defined(__GNUC__)  || __GNUC__ == 2 && __GNUC_MINOR__ < 8)
#define __attribute__(A)
#endif

/*
  The external name must be an xmlrpc or xmlrpcs URL scheme
  for example xmlrpc://time.userland.com/RPC2;currentTime.getCurrentTime
*/



struct st_mysql_psmroutine
{
  xmlrpc_server_info *server;
  char method_name[1];
};


struct my_lua_session
{
  lua_State *L;
  uint use_count;
};


extern char server_version[];
extern CHARSET_INFO *system_charset_info;

/* the following function is copied from sql_string.h */
extern
uint32 copy_and_convert(char *to, uint32 to_length, CHARSET_INFO *to_cs,
                        const char *from, uint32 from_length,
                        CHARSET_INFO *from_cs, uint *errors);



static MYSQL_THDVAR_OPAQUE(session, struct my_lua_session);

static CHARSET_INFO *lua_charset;

static const char LUA_THD_KEY= 'k';
static const char LUATYPE_CONTEXT[]= "MySQL.context";

static HASH bytecodes;
static rwlock_t LOCK_bytecodes;

static void check_session(lua_State *L, lua_Debug *ar)
{
  MYSQL_THD thd;
  
  lua_pushlightuserdata(L, (void*) &LUA_THD_KEY);
  lua_gettable(L, LUA_REGISTRYINDEX);
  thd= (MYSQL_THD) lua_touserdata(L, -1);
  lua_pop(L, 1);
  
  if (thd_killed(thd))
  {
    lua_pushstring(L, "thread killed");
    lua_error(L);
  }
}


static MYSQL_PSM_CONTEXT check_context(lua_State *L)
{
  void *userdata= luaL_checkudata(L, 1, LUATYPE_CONTEXT);
  luaL_argcheck(L, userdata != NULL, 1, "'context' expected");
  return (MYSQL_PSM_CONTEXT) userdata;
}


static int psm_lua_arg_count(lua_State *L)
{
  MYSQL_PSM_CONTEXT context= check_context(L);
  lua_pushnumber(L, context->arg_count);
  return 1;
}


static int psm_lua_store_null(lua_State *L)
{
  MYSQL_PSM_CONTEXT context= check_context(L);
  int index= luaL_checkint(L, 2);
  int rc= context->cb->store_null(context, index);
  luaL_argcheck(L, rc < 0, 2, "index out of range");
  return 0;
}


static int psm_lua_store_string(lua_State *L)
{
  MYSQL_PSM_CONTEXT context= check_context(L);
  int index= luaL_checkint(L, 2);
  size_t length;
  const char *str= luaL_checklstring(L, 3, &length);
  int rc= context->cb->store_string(context, index, str, length, lua_charset);
  luaL_argcheck(L, rc < 0, 2, "index out of range");
  return 0;
}


static int psm_lua_store_double(lua_State *L)
{
  MYSQL_PSM_CONTEXT context= check_context(L);
  int index= luaL_checkint(L, 2);
  lua_Number value= luaL_checknumber(L, 3);
  int rc= context->cb->store_double(context, index, value, 53);
  luaL_argcheck(L, rc < 0, 2, "index out of range");
  return 0;
}


static int psm_lua_store_integer(lua_State *L)
{
  MYSQL_PSM_CONTEXT context= check_context(L);
  int index= luaL_checkint(L, 2);
  lua_Integer value= luaL_checkinteger(L, 3);
  int rc= context->cb->store_integer(context, index, value, 0);
  luaL_argcheck(L, rc < 0, 2, "index out of range");
  return 0;
}


static int psm_lua_store_boolean(lua_State *L)
{
  MYSQL_PSM_CONTEXT context= check_context(L);
  int index= luaL_checkint(L, 2);
  int value= luaL_checkboolean(L, 3);
  int rc= context->cb->store_integer(context, index, value, 1);
  luaL_argcheck(L, rc < 0, 2, "index out of range");
  return 0;
}


static int psm_lua_store_value(lua_State *L)
{
  switch (lua_type(L, 3)) {
  case LUA_TNIL:
    return psm_lua_store_null(L);
  case LUA_TBOOLEAN:
    return psm_lua_store_boolean(L);
  case LUA_TNUMBER:
    return psm_lua_store_double(L);
  case LUA_TSTRING:
    return psm_lua_store_string(L);
  default:
    luaL_argcheck(L, 1, 3, "invalid value type");
    return 0;
  }
}

static int psm_lua_val_null(lua_State *L)
{
  MYSQL_PSM_CONTEXT context= check_context(L);
  int index= luaL_checkint(L, 2);
  int rc= context->cb->val_null(context, index);
  luaL_argcheck(L, rc < 0, 2, "index out of range");
  lua_pushboolean(L, rc);
  return 1;
}


static int psm_lua_val_string(lua_State *L)
{
  MYSQL_PSM_CONTEXT context= check_context(L);
  int index= luaL_checkint(L, 2);
  int rc= context->cb->val_null(context, index);
  CHARSET_INFO *cs= lua_charset;
  char buffer[1024];
  int len= sizeof(buffer);
  const char *ptr= context->cb->val_string(context, index, buffer, &len, &cs);
  lua_pushlstring(L, ptr, len);
  return 1;
}


static int psm_lua_val_double(lua_State *L)
{
  MYSQL_PSM_CONTEXT context= check_context(L);
  int index= luaL_checkint(L, 2);
  lua_Number value= (lua_Number) context->cb->val_double(context, index);
  lua_pushnumber(L, value);
  return 1;
}


static int psm_lua_val_integer(lua_State *L)
{
  MYSQL_PSM_CONTEXT context= check_context(L);
  int index= luaL_checkint(L, 2);
  lua_Integer value= (lua_Integer) context->cb->val_integer(context, index);
  lua_pushinteger(L, value);
  return 1;
}

static int psm_lua_val_auto(lua_State *L)
{
  MYSQL_PSM_CONTEXT context= check_context(L);
  int index= luaL_checkint(L, 2), length, rc, isnull;
  void *ptr;

  isnull= context->cb->val_null(context, index);
  rc= context->cb->field_ptr(context, index, &type, &ptr, &length);
  luaL_argcheck(L, rc < 0, 2, "index out of range");

  if (isnull || type == MYSQL_TYPE_NULL)
  {
    lua_pushnil(L);
    return 1;
  }

  switch (type)
  {
  case MYSQL_TYPE_TINY:
  case MYSQL_TYPE_SHORT:
  case MYSQL_TYPE_LONG:
  case MYSQL_TYPE_LONGLONG:
  case MYSQL_TYPE_INT24:
    return psm_lua_val_integer(L);
  case MYSQL_TYPE_FLOAT:
  case MYSQL_TYPE_DOUBLE:
    return psm_lua_val_double(L);
  default:
    return psm_lua_val_string(L);
  } 
}


static const struct luaL_reg context_funcs[]=
{
  {"arg_count", psm_lua_arg_count},
  {"store", psm_lua_store_value},
  {"store_null", psm_lua_store_null},
  {"store_string", psm_lua_store_string},
  {"store_double", psm_lua_store_double},
  {"store_integer", psm_lua_store_integer},
  {"val", psm_lua_val_auto},
  {"val_null", psm_lua_val_null},
  {"val_string", psm_lua_val_string},
  {"val_double", psm_lua_val_double},
  {"val_integer", psm_lua_val_integer},
  {NULL, NULL}
};

static lua_State *create_session()
{
  lua_State *L;

  L= luaL_newstate();

#if LUA_VER >= 0x050100
  luaL_openlibs(L);
#else
  luaopen_base(L);
  luaopen_table(L);
  luaopen_io(L);
  luaopen_string(L);
  luaopen_debug(L);
  luaopen_loadlib(L);
#endif

  luaL_newmetatable(L, LUATYPE_CONTEXT);
  lua_pushstring(L, "__index");
  lua_pushvalue(L, -2);
  lua_settable(L, -3);
  luaL_openlib(L, NULL, context_funcs, 0);

  return L;
}

static lua_State *acquire_session(xmlrpc_env *env, MYSQL_THD thd)
{
  struct my_lua_session *session;
  if (!(session= THDVAR(thd, session)))
  {
    if (!(session= (struct my_lua_session *)
                   my_malloc(sizeof(*session), MYF(MY_WME))))
      return NULL;

    session->L= create_session();

    lua_pushlightuserdata(session->L, (void*) &LUA_THD_KEY);
    lua_pushlightuserdata(session->L, (void*) thd);
    lua_settable(session->L, LUA_REGISTRYINDEX);

    lua_sethook(session->L, check_session, LUA_MASKCOUNT, 50);
    
    session->use_count= 1;

    THDVAR(thd, session)= session;
  }
  else
    session->use_count++;

  return session->client;
}


static void release_session(MYSQL_THD thd)
{
  struct my_lya_session *session= THDVAR(thd, session);
  if (!--(session->use_count))
  {
    lua_close(session->L);
    THDVAR(thd, session)= 0;
    my_free((void*) session, MYF(0));
  }
}



/*
  Initialize the PSM plugin at server start or plugin installation.

  SYNOPSIS
    simple_psm_plugin_init()

  DESCRIPTION
    Does nothing.

  RETURN VALUE
    0                    success
    1                    failure (cannot happen)
*/

static int lua_plugin_init(void *arg __attribute__((unused)))
{
  return(0);
}


/*
  Terminate the PSM plugin at server shutdown or plugin deinstallation.

  SYNOPSIS
    simple_psm_plugin_deinit()
    Does nothing.

  RETURN VALUE
    0                    success
    1                    failure (cannot happen)

*/

static int lua_plugin_deinit(void *arg __attribute__((unused)))
{
  rwlock_destroy(&LOCK_bytecode);
  return(0);
}


static int lua_plugin_find(MYSQL_PSM_ROUTINE *handle,
                           const char *name, int name_length)
{
  /* resolve the routine */
  /* use lua_dump to create a 'precompiled' bytecode */ 

  return -1;
}


static int lua_plugin_execute(MYSQL_PSM_ROUTINE handle,
                              MYSQL_PSM_CONTEXT context)
{
  /* load/execute the bytecode */
  
  return -1;
}


static int lua_plugin_release(MYSQL_PSM_ROUTINE handle)
{
  my_free(handle, MYF(MY_ALLOW_ZERO_PTR));
  return 0;
};


/*
  Plugin type-specific descriptor
*/

static struct st_mysql_psmlanguage lua_plugin_descriptor=
{
  MYSQL_PSM_LANGUAGE_INTERFACE_VERSION, /* interface version      */
  lua_plugin_find,                   /* function resolution function */
  lua_plugin_release,                /* function release function   */
  lua_plugin_execute                 /* execute function */
};


/*
  Plugin system variables.
*/

static struct st_mysql_sys_var* lua_plugin_variables[]= {
  MYSQL_SYSVAR(session),
  NULL
};


/*
  Plugin library descriptor
*/

mysql_declare_plugin(lua)
{
  MYSQL_PSMLANGUAGE_PLUGIN,   /* type                            */
  &lua_plugin_descriptor,     /* descriptor                      */
  "LUA",                      /* name                            */
  "Antony T Curtis",          /* author                          */
  "LUA Language Demo",        /* description                     */
  PLUGIN_LICENSE_GPL,
  lua_plugin_init,            /* init function (when loaded)     */
  lua_plugin_deinit,          /* deinit function (when unloaded) */
  0x0001,                     /* version                         */
  NULL,                       /* status variables                */
  lua_plugin_variables,       /* system variables                */
  NULL
}
mysql_declare_plugin_end;

