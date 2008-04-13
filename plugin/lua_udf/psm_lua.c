/* Copyright (C) 2008 Antony T Curtis

   This program is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation; version 2 of the License.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with this program; if not, write to the Free Software
   Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301  USA */

#include <stdlib.h>
#include <my_global.h>
#include <my_sys.h>
#include <my_time.h>
#include <m_ctype.h>
#include <m_string.h>

#include <xmlrpc-c/base.h>
#include <xmlrpc-c/client.h>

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
  void *userdata= luaL_checkudata(L, 1, "MySQL.context");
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



static const struct luaL_reg context_funcs[]=
{
  {"arg_count", psm_lua_arg_count},
  {"store_null", psm_lua_store_null},
  {"store_string", psm_lua_store_string},
  {"store_double", psm_lua_store_double},
  {"store_integer", psm_lua_store_integer},
  {"val_null", psm_lua_val_null},
  {"val_string", psm_lua_val_string},
  {"val_double", psm_lua_val_double},
  {"val_integer", psm_lua_val_integer},
  {NULL, NULL}
};

static lua_State *acquire_session(xmlrpc_env *env, MYSQL_THD thd)
{
  struct my_lua_session *session;
  if (!(session= THDVAR(thd, session)))
  {
    if (!(session= (struct my_lua_session *)
                   my_malloc(sizeof(*session), MYF(MY_WME))))
      return NULL;

    session->L= luaL_newstate();

    luaL_openlibs(session->L);

    luaL_newmetatable(session->L, "MySQL.context");
    lua_pushstring(session->L, "__index");
    lua_pushvalue(session->L, -2);
    lua_settable(session->L, -3);
    luaL_openlib(session->L, NULL, context_funcs, 0);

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

static int xmlrpc_plugin_init(void *arg __attribute__((unused)))
{
  xmlrpc_env env;
  
  xmlrpc_env_init(&env);
  
  xmlrpc_client_setup_global_const(&env);
  
  xmlrpc_env_clean(&env);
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

static int xmlrpc_plugin_deinit(void *arg __attribute__((unused)))
{
  xmlrpc_client_teardown_global_const();
  return(0);
}


#if 0
static const char *parse_xmlrpc_arg(xmlrpc_env *env, const char pos)
{
  if (!strncmp(pos, "array(", 6))
  {
    pos+= 5;
    do {
      pos= parse_xmlrpc_urlarg(env, pos + 1);
      XMLRPC_FAIL_IF_FAULT(env);
    } while (*pos == ',');
    if (*pos != ')')
      XMLRPC_FAIL(env, XMLRPC_INTERNAL_ERROR, "')' expected");
    return pos + 1;
  }
  if (!strncmp(pos, "struct(", 7))
  {
    pos+= 6;
    do {
      pos= parse_xmlrpc_urlname(env, pos + 1);
      XMLRPC_FAIL_IF_FAULT(env);
      if (*pos != '=')
        XMLRPC_FAIL(env, XMLRPC_INTERNAL_ERROR, "'=' expected");
      pos= parse_xmlrpc_urlarg(env, pos + 1);
      XMLRPC_FAIL_IF_FAULT(env);
    } while (*pos == ',');
    if (*pos != ')')
      XMLRPC_FAIL(env, XMLRPC_INTERNAL_ERROR, "')' expected");
    return pos + 1;          
  }
  if (!strncmp(pos, "string:", 7))
    return parse_xmlrpc_urldata(env, pos + 7);
  if (!strncmp(pos, "int:", 4))
    return parse_xmlrpc_urldata(env, pos + 4);
  if (!strncmp(pos, "boolean:", 8))
    return parse_xmlrpc_urldata(env, pos + 8);
  if (!strncmp(pos, "double:", 7))
    return parse_xmlrpc_urldata(env, pos + 7);
  if (!strncmp(pos, "base64:", 7))
    return parse_xmlrpc_urldata(env, pos + 7);
  if (!strncmp(pos, "dateTime.iso8601:", 17))
    return parse_xmlrpc_urldata(env, pos + 17);

cleanup:
  return NULL;  
}
#endif


static xmlrpc_server_info *
parse_xmlrpc_url(xmlrpc_env *env, const char *url, int url_length,
                 char *method_name, int *method_name_length)
{
  char *tmp= NULL;
  xmlrpc_server_info *server= NULL;
  const char *scheme_end, *login_end, *path_end, *method_end;
  const char *hostname_start, *password_start;
  
  if (url[url_length])
  {
    if (!(tmp= (char*) my_malloc(url_length + 1, MYF(MY_WME))))
      XMLRPC_FAIL(env, XMLRPC_INTERNAL_ERROR, "out of memory");
    url= strmake(tmp, url, url_length);
  }
  
  if (!(scheme_end= strstr(url, "://")))
    XMLRPC_FAIL(env, XMLRPC_INTERNAL_ERROR, "malformed url");

  if (!(login_end= strchr(scheme_end + 3, '/')))
    login_end= url + url_length;

  if (!(path_end= strchr(login_end, ';')))
    path_end= url + url_length;
  
  if (!(method_end= strchr(path_end, '?')))
    method_end= url + url_length;
  
  if (method_end == path_end)
    XMLRPC_FAIL(env, XMLRPC_INTERNAL_ERROR, "malformed url");

  hostname_start= login_end;
  while (hostname_start[0] != '@' && hostname_start > scheme_end + 2)
    hostname_start--;
  
  password_start= scheme_end + 2;
  while (password_start[0] != ':' && password_start < (hostname_start + 1))
    password_start++;

#if 0
  /* now its time to parse the complicated argument list */
  if (*method_end)
  {
    char *pos= method_end;
    do {
      pos= parse_xmlrpc_urlarg(env, pos + 1);
      XMLRPC_FAIL_IF_NULL(pos, env, XMLRPC_INTERNAL_ERROR, "malformed url");
    } while (*pos == ',');

    if (*pos)
      XMLRPC_FAIL(env, XMLRPC_INTERNAL_ERROR, "malformed url");
  }
#else
  if (*method_end)
    XMLRPC_FAIL(env, XMLRPC_INTERNAL_ERROR, "malformed url");
#endif

  if (*method_name_length < (int) (method_end - path_end))
    XMLRPC_FAIL(env, XMLRPC_INTERNAL_ERROR, "malformed url");
  *method_name_length= my_snprintf(method_name, *method_name_length, "%*s",
                                   (int)(method_end - path_end) - 1,
                                   path_end + 1);

  if (strncasecmp(url, "xmlrpc", 6) || ((url + 6 != scheme_end) &&
      (url + 7 != scheme_end || (url[6] != 's' && url[6] != 'S'))))
    XMLRPC_FAIL(env, XMLRPC_INTERNAL_ERROR, "malformed url");

  if (1)
  {  
    char *server_url= (char*) my_alloca((int)(path_end - hostname_start) + 8);
    strmake(strxmov(server_url, (url[6] == ':') ? "http" : "https",
                     "://", NullS),
            hostname_start + 1, (int)(path_end - hostname_start) - 1);
    server= xmlrpc_server_info_new(env, server_url);
    my_afree((void*) server_url);
    XMLRPC_FAIL_IF_FAULT(env);
  } 
  
  if (hostname_start != scheme_end + 2)
  {
    int username_length= (int) (password_start - scheme_end) - 3;
    int password_length= (int) (hostname_start - password_start);
    char *username= (char*) my_alloca(username_length + 1);
    char *password= (char*) my_alloca(password_length + 1);
    
    xmlrpc_server_info_set_basic_auth(env, server, 
          strmake(username, scheme_end + 3, username_length),
          strmake(password, password_start + 1, password_length));
    my_afree((void*) password);
    my_afree((void*) username);
    XMLRPC_FAIL_IF_FAULT(env);
  }

  return server;
  
cleanup:
  my_free((void*) tmp, MYF(MY_ALLOW_ZERO_PTR));
  if (server)
    xmlrpc_server_info_free(server);
  return NULL;
}


static int xmlrpc_plugin_find(MYSQL_PSM_ROUTINE *handle,
                              const char *name, int name_length)
{
  xmlrpc_env env;
  xmlrpc_server_info *server= NULL;
  char method_name[64];
  int method_name_length= sizeof(method_name);
  
  xmlrpc_env_init(&env);
  
  server= parse_xmlrpc_url(&env, name, name_length, 
                           method_name, &method_name_length);
  XMLRPC_FAIL_IF_FAULT(&env);

  *handle= (MYSQL_PSM_ROUTINE)
           my_malloc(sizeof(**handle) + method_name_length, MYF(MY_WME));
  XMLRPC_FAIL_IF_NULL(*handle, &env, XMLRPC_INTERNAL_ERROR, "out of memory");

  (*handle)->server= server;
  strmake((*handle)->method_name, method_name, method_name_length);

  xmlrpc_env_clean(&env);
  return 0;
  
cleanup:
  if (server)
    xmlrpc_server_info_free(server);
  xmlrpc_env_clean(&env);
  return -1;
}


static long long get_value_integer(xmlrpc_env *env, xmlrpc_value *result,
                                   char *is_unsigned)
{
  switch (xmlrpc_value_type(result)) {
  case XMLRPC_TYPE_INT:
  {
    int intvalue;
    xmlrpc_read_int(env, result, &intvalue);
    XMLRPC_FAIL_IF_FAULT(env);
    *is_unsigned= 0;
    return intvalue;
  }
  case XMLRPC_TYPE_BOOL:
  {
    xmlrpc_bool boolvalue;
    xmlrpc_read_bool(env, result, &boolvalue);
    XMLRPC_FAIL_IF_FAULT(env);
    *is_unsigned= 1;
    return boolvalue ? 1 : 0;
  }
  case XMLRPC_TYPE_DOUBLE:
  {
    double dblvalue= 0.0;
    xmlrpc_read_double(env, result, &dblvalue);
    XMLRPC_FAIL_IF_FAULT(env);
    if ((*is_unsigned= (dblvalue > 0.0)))
    {
      *is_unsigned= 1;
      return (unsigned long long) dblvalue;
    }
    return (long long) dblvalue;
  }
  case XMLRPC_TYPE_DATETIME:
  {
    const char *str;
    MYSQL_TIME l_time;
    int cut;
    xmlrpc_read_datetime_str(env, result, &str);
    XMLRPC_FAIL_IF_FAULT(env);
    str_to_datetime(str, strlen(str), &l_time, TIME_FUZZY_DATE, &cut);
    *is_unsigned= 1;
    return (long long) TIME_to_ulonglong(&l_time);
  }
  case XMLRPC_TYPE_STRING:
  {
    const char *str;
    int dummy;
    xmlrpc_read_string(env, result, &str);
    XMLRPC_FAIL_IF_FAULT(env);
    *is_unsigned= 0;
    return my_strtoll10(str, NULL, &dummy);
  }
  case XMLRPC_TYPE_BASE64:
  {
    unsigned char buffer[8];
    const unsigned char *ptr;
    size_t len;
    long long value;
    xmlrpc_read_base64(env, result, &len, &ptr);
    XMLRPC_FAIL_IF_FAULT(env);
    bzero(buffer, sizeof(buffer));
    memcpy(buffer, ptr, min(len, sizeof(buffer)));
    value= sint8korr(buffer);
    free((void*) ptr);
    return value;
  }
  default:
  cleanup:
    *is_unsigned= 1;
    return 0;
  }
}


static double get_value_double(xmlrpc_env *env, xmlrpc_value *result,
                               int *precision)
{
  switch (xmlrpc_value_type(result)) {
  case XMLRPC_TYPE_INT:
  {
    int intvalue;
    xmlrpc_read_int(env, result, &intvalue);
    XMLRPC_FAIL_IF_FAULT(env);
    *precision= 11;
    return (double) intvalue;
  }
  case XMLRPC_TYPE_BOOL:
  {
    xmlrpc_bool boolvalue;
    xmlrpc_read_bool(env, result, &boolvalue);
    XMLRPC_FAIL_IF_FAULT(env);
    *precision= 1;
    return boolvalue ? 1.0 : 0.0;
  }
  case XMLRPC_TYPE_DOUBLE:
  {
    double dblvalue= 0.0;
    xmlrpc_read_double(env, result, &dblvalue);
    XMLRPC_FAIL_IF_FAULT(env);
    *precision=53;
    return dblvalue;
  }
  case XMLRPC_TYPE_DATETIME:
  {
    const char *str;
    MYSQL_TIME l_time;
    int cut;
    xmlrpc_read_datetime_str(env, result, &str);
    XMLRPC_FAIL_IF_FAULT(env);
    str_to_datetime(str, strlen(str), &l_time, TIME_FUZZY_DATE, &cut);
    *precision=13;
    return (long long) TIME_to_ulonglong(&l_time);
  }
  case XMLRPC_TYPE_STRING:
  {
    const char *str;
    int dummy;
    xmlrpc_read_string(env, result, &str);
    XMLRPC_FAIL_IF_FAULT(env);
    *precision= 53;
    return my_strtod(str, NULL, &dummy);
  }
  case XMLRPC_TYPE_BASE64:
  {
    unsigned char buffer[sizeof(double)];
    const unsigned char *ptr;
    size_t len;
    double value;
    xmlrpc_read_base64(env, result, &len, &ptr);
    XMLRPC_FAIL_IF_FAULT(env);
    bzero(buffer, sizeof(buffer));
    memcpy(buffer, ptr, min(len, sizeof(buffer)));
    float8get(value, buffer);
    free((void*) ptr);
    return value;
  }
  default:
  cleanup:
    *precision= 0;
    return 0.0;
  }
}


static void get_value_time(xmlrpc_env *env, xmlrpc_value *result,
                           MYSQL_TIME *p_time)
{
  int cut;
  switch (xmlrpc_value_type(result)) {
  case XMLRPC_TYPE_INT:
  {
    int intvalue;
    xmlrpc_read_int(env, result, &intvalue);
    XMLRPC_FAIL_IF_FAULT(env);
    number_to_datetime(intvalue, p_time, TIME_FUZZY_DATE, &cut);
    break;
  }
  case XMLRPC_TYPE_BOOL:
    XMLRPC_FAIL(env, XMLRPC_INTERNAL_ERROR, "cannot convert BOOL to time");

  case XMLRPC_TYPE_DOUBLE:
  {
    double dblvalue= 0.0;
    xmlrpc_read_double(env, result, &dblvalue);
    XMLRPC_FAIL_IF_FAULT(env);
    number_to_datetime((longlong) dblvalue, p_time, TIME_FUZZY_DATE, &cut);
    break;
  }
  case XMLRPC_TYPE_DATETIME:
  {
    const char *str;
    xmlrpc_read_datetime_str(env, result, &str);
    XMLRPC_FAIL_IF_FAULT(env);
    str_to_datetime(str, strlen(str), p_time, TIME_FUZZY_DATE, &cut);
    break;
  }
  case XMLRPC_TYPE_STRING:
  {
    const char *str;
    size_t len;
    xmlrpc_read_string_lp(env, result, &len, &str);
    XMLRPC_FAIL_IF_FAULT(env);
    str_to_datetime(str, len, p_time, TIME_FUZZY_DATE, &cut);
    break;
  }
  case XMLRPC_TYPE_BASE64:
  {
    unsigned char buffer[sizeof(longlong)];
    const unsigned char *ptr;
    size_t len;
    xmlrpc_read_base64(env, result, &len, &ptr);
    XMLRPC_FAIL_IF_FAULT(env);
    bzero(buffer, sizeof(buffer));
    memcpy(buffer, ptr, min(len, sizeof(buffer)));
    number_to_datetime(sint8korr(buffer), p_time, TIME_FUZZY_DATE, &cut);
    free((void*) ptr);
    break;
  }
  default:
  cleanup:
    bzero(p_time, sizeof(*p_time));
    break;
  }
}


static const char *get_value_string(xmlrpc_env *env, xmlrpc_value *result,
                                    char *buf, int *len, CHARSET_INFO **cs)
{
  switch (xmlrpc_value_type(result)) {
  case XMLRPC_TYPE_INT:
  {
    int intvalue;
    xmlrpc_read_int(env, result, &intvalue);
    XMLRPC_FAIL_IF_FAULT(env);
    *len= (int) (longlong10_to_str(intvalue, buf, 10) - buf);
    cs= &my_charset_latin1;
    return buf;
  }
  case XMLRPC_TYPE_BOOL:
  {
    xmlrpc_bool boolvalue;
    xmlrpc_read_bool(env, result, &boolvalue);
    XMLRPC_FAIL_IF_FAULT(env);
    *len= my_sprintf(buf, (buf, boolvalue ? "TRUE" : "FALSE"));
    cs= &my_charset_latin1;
    return buf;
  }
  case XMLRPC_TYPE_DOUBLE:
  {
    double dblvalue= 0.0;
    xmlrpc_read_double(env, result, &dblvalue);
    XMLRPC_FAIL_IF_FAULT(env);
    *len= my_sprintf(buf, (buf, "%.14g", dblvalue));
    cs= &my_charset_latin1;
    return buf;
  }
  case XMLRPC_TYPE_DATETIME:
  {
    const char *str;
    xmlrpc_read_datetime_str(env, result, &str);
    XMLRPC_FAIL_IF_FAULT(env);
    *len= my_snprintf(buf, *len, "%s", str);
    cs= &my_charset_latin1;
    return buf;
  }
  case XMLRPC_TYPE_STRING:
  {
    const char *str;
    size_t length;
    int dummy;
    xmlrpc_read_string_lp(env, result, &length, &str);
    XMLRPC_FAIL_IF_FAULT(env);
    if ((length >= (size_t) *len) && !(buf= (char*) malloc(length + 1)))
      XMLRPC_FAIL(env, XMLRPC_INTERNAL_ERROR, "out of memory");
    *len= (int) (strmake(buf, str, length) - buf);
    *cs= &my_charset_utf8_general_ci;
    return buf;
  }
  case XMLRPC_TYPE_BASE64:
  {
    const unsigned char *ptr;
    size_t length;
    xmlrpc_read_base64(env, result, &length, &ptr);
    XMLRPC_FAIL_IF_FAULT(env);
    *len= length;
    *cs= &my_charset_bin;
    return (const char *) ptr;
  }
  default:
  cleanup:
    return NULL;
  }
}


static void store_value(xmlrpc_env *env, MYSQL_PSM_CONTEXT context,
                        xmlrpc_value *result, int type)
{
  if (xmlrpc_value_type(result) == XMLRPC_TYPE_NIL)
    type= MYSQL_TYPE_NULL;

  switch (type)
  {
  case MYSQL_TYPE_LONGLONG:
  {
    char is_unsigned;
    long long val= get_value_integer(env, result, &is_unsigned);
    XMLRPC_FAIL_IF_FAULT(env);
    context->cb->store_integer(context, -1, val, is_unsigned);
    break;
  }
  case MYSQL_TYPE_DOUBLE:
  {
    int precision;
    double val= get_value_double(env, result, &precision);
    XMLRPC_FAIL_IF_FAULT(env);
    context->cb->store_double(context, -1, val, precision);
    break;
  }
  case MYSQL_TYPE_DATETIME:
  {
    MYSQL_TIME l_time;
    get_value_time(env, result, &l_time);
    XMLRPC_FAIL_IF_FAULT(env);
    context->cb->store_time(context, -1, &l_time);
    break;
  }
  case MYSQL_TYPE_STRING:
  {
    char buffer[512];
    int len= sizeof(buffer);
    CHARSET_INFO *cs;
    const char *str= get_value_string(env, result, buffer, &len, &cs);
    XMLRPC_FAIL_IF_FAULT(env);
    context->cb->store_string(context, -1, str, len, cs);
    if (str != buffer)
      my_free((void*) str, MYF(0));
    break;
  }
  case MYSQL_TYPE_NULL:
  default:
  cleanup:
    context->cb->store_null(context, -1);
    break;
  }
}


static int
prepare_column_one_element(xmlrpc_env *env, xmlrpc_value *elem,
                           int mask, int *width, int *precision)
{
  const char *ptr;
  size_t size;
  
  switch (xmlrpc_value_type(elem)) {
  case XMLRPC_TYPE_INT:
    mask|= 1;
    if (*width < 7)
      *width= 7;
    break;
  case XMLRPC_TYPE_BOOL:
    mask|= 2;
    break;
  case XMLRPC_TYPE_DOUBLE:
    mask|= 4;
    if (*width < 12)
      *width= 12;
    if (*precision < 8)
      *precision= 8;
    break;
  case XMLRPC_TYPE_DATETIME:
    mask|= 8;
    xmlrpc_read_datetime_str(env, elem, &ptr);
    if ((int) (size= strlen(ptr)) > *width)
      *width= size;
    break;
  case XMLRPC_TYPE_STRING:
    mask|= 16;
    xmlrpc_read_string_lp(env, elem, &size, &ptr);
    if ((int) size > *width)
      *width= size;
    break;
  case XMLRPC_TYPE_BASE64:
    mask|= 32;
    xmlrpc_read_base64_size(env, elem, &size);
    if ((int) size > *width)
      *width= size;
    break;
  default:
    break;
  }
  return mask;
}


static int
mask_to_mysql_type(int mask)
{
  if (mask & 32)
    return MYSQL_TYPE_STRING;
  if (mask & 16 || ((mask & 8) && (mask & ~8)))
    return MYSQL_TYPE_STRING;
  if (mask & 8)
    return MYSQL_TYPE_DATETIME;
  if (mask & 4)
    return MYSQL_TYPE_DOUBLE;
  if (mask & 1)
    return MYSQL_TYPE_LONGLONG;
  if (mask & 2)
    return MYSQL_TYPE_LONGLONG;    
  return MYSQL_TYPE_NULL;
}


static int
prepare_column_type(xmlrpc_env *env, xmlrpc_value *result,
                    int *type, int *width, int *precision)
{
  int max_rows= xmlrpc_array_size(env, result), row, mask= 0;

  *type= MYSQL_TYPE_STRING;
  *precision= 0;
  *width= 4;
  
  for (row= 0; row < max_rows; row++)
  {
    xmlrpc_value *elem;
    
    xmlrpc_array_read_item(env, result, row, &elem);

    mask= prepare_column_one_element(env, elem, mask, width, precision);
  }
  
  *type= mask_to_mysql_type(mask);

  return max_rows;
}


static void store_struct(xmlrpc_env *env, MYSQL_PSM_CONTEXT context,
                         xmlrpc_value *result)
{
  xmlrpc_value *key, *value;
  int columns= xmlrpc_struct_size(env, result), i;
  int *types, *widths, *precision;
  xmlrpc_value **names, **column;
  
  char *ptr= (char*) 
             my_alloca(columns * (3*sizeof(int) + 2*sizeof(xmlrpc_value*)));
  
  types= (int*) ptr; ptr+= columns * sizeof(int);
  widths= (int*) ptr; ptr+= columns * sizeof(int);
  precision= (int*) ptr; ptr+= columns * sizeof(int);
  names= (xmlrpc_value**) ptr; ptr+= columns * sizeof(xmlrpc_value*);
  column= (xmlrpc_value**) ptr; ptr+= columns * sizeof(xmlrpc_value*);


  xmlrpc_struct_read_member(env, result, 0, &key, &value);

  if (xmlrpc_value_type(value) == XMLRPC_TYPE_ARRAY)
  {
    int row, max_rows;
    int *rows= (int*) my_alloca(columns * sizeof(int));


    names[0]= key;
    column[0]= value;
    max_rows= rows[0]= 
    prepare_column_type(env, value, types, widths, precision);
    for (i= 1; i < columns; i++)
    {
      xmlrpc_struct_read_member(env, result, i, &key, &value);
      
      rows[i]= prepare_column_type(env, value, 
                                   &types[i], &widths[i], &precision[i]);
      if (rows[i] > max_rows)
        max_rows= rows[i];

      column[i]= value;
      names[i]= key;
    }

    
    for (i= 0; i < columns; i++)
    {
      const char *name;
      xmlrpc_read_string(env, names[i], &name);
      if (context->cb->row_field(context, name,
                                 types[i], widths[i], precision[i]))
        XMLRPC_FAIL(env, XMLRPC_INTERNAL_ERROR, "out of memory");
    } 

    if (context->cb->row_prepare(context))
      XMLRPC_FAIL(env, XMLRPC_INTERNAL_ERROR, "out of memory");
    for (row= 0; row < max_rows; row++)
    {
      if (row && context->cb->row_prepare(context))
        XMLRPC_FAIL(env, XMLRPC_INTERNAL_ERROR, "out of memory");

      for (i= 0; i < columns; i++)
      {
        if (types[i] == MYSQL_TYPE_NULL || row >= rows[i])
          context->cb->store_null(context, -1);
        else
        {
          xmlrpc_value *elem;
          xmlrpc_array_read_item(env, column[i], row, &elem);
          store_value(env, context, elem, types[i]);
        }
      }      
      context->cb->row_send(context);
    }
    context->cb->row_send_eof(context);
  }
  else
  {
    names[0]= key;
    column[0]= value;
    types[0]= mask_to_mysql_type(
              prepare_column_one_element(env, value, 0, 
                                         &widths[0], &precision[0]));
    for (i= 1; i < columns; i++)
    {
      xmlrpc_struct_read_member(env, result, i, &key, &value);
      
      types[i]= mask_to_mysql_type(
                prepare_column_one_element(env, value, 0, 
                                           &widths[i], &precision[i]));
      names[i]= key;
      column[i]= value;
    }

    for (i= 0; i < columns; i++)
    {
      const char *name;
      xmlrpc_read_string(env, names[i], &name);
      if (context->cb->row_field(context, name,
                                 types[i], widths[i], precision[i]))
        XMLRPC_FAIL(env, XMLRPC_INTERNAL_ERROR, "out of memory");
    } 

    if (context->cb->row_prepare(context))
      XMLRPC_FAIL(env, XMLRPC_INTERNAL_ERROR, "out of memory");

    for (i= 0; i < columns; i++)
    {
      store_value(env, context, column[i], types[i]);
    }      
    context->cb->row_send(context);
    context->cb->row_send_eof(context);
  }

cleanup:
  my_afree((void*) types);
}


static void store_array(xmlrpc_env *env, MYSQL_PSM_CONTEXT context,
                        xmlrpc_value *result)
{
  int max_rows= xmlrpc_array_size(env, result);
  xmlrpc_value *first= NULL, *new_results= NULL;

  if (max_rows)
  {
    xmlrpc_array_read_item(env, result, 0, &first);
    XMLRPC_FAIL_IF_FAULT(env);
  }

  if (first && xmlrpc_value_type(first) == XMLRPC_TYPE_STRUCT)
  {
    /*
      transform this resultset into a struct of arrays and call store_struct
    */
    int columns= xmlrpc_struct_size(env, first), i;
  
    new_results= xmlrpc_struct_new(env);
    XMLRPC_FAIL_IF_FAULT(env);

    for (i= 0; i < columns; i++)
    {
      xmlrpc_value *key, *value, *column;
      int row;

      xmlrpc_struct_read_member(env, first, i, &key, &value);
      XMLRPC_FAIL_IF_FAULT(env);
      column= xmlrpc_array_new(env);
      XMLRPC_FAIL_IF_FAULT(env);
      xmlrpc_struct_set_value_v(env, new_results, key, column);
      XMLRPC_FAIL_IF_FAULT(env);

      for (row= 0; row < max_rows; row++)
      {
        xmlrpc_value *cell;
        
        xmlrpc_array_read_item(env, result, row, &value);
        XMLRPC_FAIL_IF_FAULT(env);
        xmlrpc_struct_find_value_v(env, value, key, &cell);
        XMLRPC_FAIL_IF_FAULT(env);
        if (cell)
          xmlrpc_array_append_item(env, column, cell);
        else
          xmlrpc_array_append_item(env, column, xmlrpc_nil_new(env));
        XMLRPC_FAIL_IF_FAULT(env);
      }
    }
    store_struct(env, context, new_results);
  }
  else
  {
    int type= MYSQL_TYPE_NULL, width=4, precision=0, row;
    
    if (first)
      prepare_column_type(env, result, &type, &width, &precision);

    if (context->cb->row_field(context, "ARRAY",
                               type, width, precision))
      XMLRPC_FAIL(env, XMLRPC_INTERNAL_ERROR, "out of memory");

    if (context->cb->row_prepare(context))
      XMLRPC_FAIL(env, XMLRPC_INTERNAL_ERROR, "out of memory");

    for (row= 0; row < max_rows; row++)
    {
      xmlrpc_value *elem;
      if (row && context->cb->row_prepare(context))
        XMLRPC_FAIL(env, XMLRPC_INTERNAL_ERROR, "out of memory");
      xmlrpc_array_read_item(env, result, row, &elem);
      store_value(env, context, elem, type);
      context->cb->row_send(context);
    }
    context->cb->row_send_eof(context);
  }

cleanup:
  if (new_results)
    xmlrpc_DECREF(new_results);
  return;
}


static void store_result(xmlrpc_env *env, MYSQL_PSM_CONTEXT context,
                         xmlrpc_value *result)
{
  switch (xmlrpc_value_type(result))
  {
  case XMLRPC_TYPE_INT:
  {
    int value;
    xmlrpc_read_int(env, result, &value);
    XMLRPC_FAIL_IF_FAULT(env);
    context->cb->store_integer(context, -1, value, 0);
    break;
  }
  case XMLRPC_TYPE_BOOL:
  {
    xmlrpc_bool value;
    xmlrpc_read_bool(env, result, &value);
    XMLRPC_FAIL_IF_FAULT(env);
    context->cb->store_integer(context, -1, value ? 1 : 0, 0);
    break;
  }      
  case XMLRPC_TYPE_DOUBLE:
  {
    double value;
    xmlrpc_read_double(env, result, &value);
    XMLRPC_FAIL_IF_FAULT(env);
    context->cb->store_double(context, -1, value, 53);
    break;
  }      
  case XMLRPC_TYPE_DATETIME:
  {
    const char *str;
    xmlrpc_read_datetime_str(env, result, &str);
    XMLRPC_FAIL_IF_FAULT(env);
    context->cb->store_string(context, -1, str, strlen(str), 
                              &my_charset_latin1);
    break;
  }
  case XMLRPC_TYPE_STRING:
  {
    const char *str;
    size_t len;
    xmlrpc_read_string_lp(env, result, &len, &str);
    XMLRPC_FAIL_IF_FAULT(env);
    context->cb->store_string(context, -1, str, len,
                              &my_charset_utf8_general_ci);
    break;
  }
  case XMLRPC_TYPE_BASE64:
  {
    const unsigned char *ptr;
    size_t len;
    xmlrpc_read_base64(env, result, &len, &ptr);
    XMLRPC_FAIL_IF_FAULT(env);
    context->cb->store_string(context, -1, ptr, len,
                              &my_charset_bin);
    free((void*) ptr);
    break;
  }

  case XMLRPC_TYPE_ARRAY:
    /*
      If the first element of the array is a structure, assume that
      all subsequent elements are structures containing the same elements.
      Otherwise, assume that only one column exists for this resultset
    */
    store_array(env, context, result);
    break;
    
  case XMLRPC_TYPE_STRUCT:
    /*
      If the first element of this structure is an array, assume that
      all other elements are arrays and return a resultset.
      Otherwise, assume that only one row exists for this resultset
    */
    store_struct(env, context, result);
    break;
    
  default:
  cleanup:
    context->cb->store_null(context, -1);
    break;
  }
}


static xmlrpc_value *
val_field(xmlrpc_env *env, MYSQL_PSM_CONTEXT context, int i)
{
  CHARSET_INFO * const utf8= &my_charset_utf8_general_ci;
  xmlrpc_value *value= NULL;
  int field_type, length, cut;
  void *ptr;

  if (context->cb->field_ptr(context, i, &field_type, &ptr, &length) ||
      context->cb->val_null(context, i))
    field_type= MYSQL_TYPE_NULL;

  switch (field_type)
  {
  case MYSQL_TYPE_LONG:
  case MYSQL_TYPE_LONGLONG:
  case MYSQL_TYPE_TIMESTAMP:
#ifdef HAVE_XMLRPC_CLIENT_SET_INTERRUPT
    value= xmlrpc_i8_new(env, context->cb->val_integer(context, i));
    break;
#endif

  case MYSQL_TYPE_TINY:
  case MYSQL_TYPE_SHORT:
  case MYSQL_TYPE_INT24:
    value= xmlrpc_int_new(env, (int) context->cb->val_integer(context, i));
    break;

  case MYSQL_TYPE_FLOAT:
  case MYSQL_TYPE_DOUBLE:
    value= xmlrpc_double_new(env, context->cb->val_double(context, i));
    break;

  case MYSQL_TYPE_YEAR:
  {
    char buf[8];
    my_snprintf(buf, sizeof(buf)-1, "%04d", 
                (int) context->cb->val_integer(context, i));
    value= xmlrpc_datetime_new_str(env, buf);
    break;
  }

  case MYSQL_TYPE_DATE:
  case MYSQL_TYPE_NEWDATE:
  {
    char buf[64];
    CHARSET_INFO *cs;
    MYSQL_TIME l_time;
    if (!context->cb->val_string(context, i, buf, &length, &cs) ||
        str_to_datetime(buf, length, &l_time, TIME_FUZZY_DATE, 
                        &cut) <= MYSQL_TIMESTAMP_ERROR)
      goto cleanup;
    my_snprintf(buf, sizeof(buf)-1, "%04d%02d%02d",
                l_time.year, l_time.month, l_time.day);
    value= xmlrpc_datetime_new_str(env, buf);
    break;
  }

  case MYSQL_TYPE_TIME:
  {
    char buf[64];
    CHARSET_INFO *cs;
    MYSQL_TIME l_time;
    if (!context->cb->val_string(context, i, buf, &length, &cs) ||
        str_to_time(buf, length, &l_time, &cut))
      goto cleanup;
    my_snprintf(buf, sizeof(buf)-1, "%02d%02d%02d",
                l_time.hour, l_time.minute, l_time.second);
    value= xmlrpc_datetime_new_str(env, buf);
    break;
  }

  case MYSQL_TYPE_DATETIME:
  {
    char buf[64];
    CHARSET_INFO *cs;
    MYSQL_TIME l_time;
    if (!context->cb->val_string(context, i, buf, &length, &cs) ||
        str_to_datetime(buf, length, &l_time, TIME_FUZZY_DATE,
                        &cut) <= MYSQL_TIMESTAMP_ERROR)
      goto cleanup;
    snprintf(buf, sizeof(buf)-1, "%04d%02d%02dT%02d:%02d:%02d",
             l_time.year, l_time.month, l_time.day,
             l_time.hour, l_time.minute, l_time.second);
    value= xmlrpc_datetime_new_str(env, buf);
    break;
  }

  case MYSQL_TYPE_VARCHAR:
  case MYSQL_TYPE_VAR_STRING:
  case MYSQL_TYPE_STRING:
  case MYSQL_TYPE_ENUM:
  case MYSQL_TYPE_SET:
  case MYSQL_TYPE_DECIMAL:
    do {
      int alloc_length= (length + 64) & ~63;
      CHARSET_INFO *cs= system_charset_info;
      char *str= (char*) my_alloca((length= alloc_length));
      const char *res= context->cb->val_string(context, i, str, &length, &cs);
      if (res && length < alloc_length && length < 4096)
      {
        int addlen= length / cs->mbminlen * utf8->mbmaxlen;
        char *tgtstr= (char*) my_alloca(addlen+1);
        int tgtlen= copy_and_convert(tgtstr, addlen, utf8,
                                     res, length, cs, &cut);
        tgtstr[tgtlen]= 0;
        value= xmlrpc_string_new_lp(env, tgtlen, tgtstr);
        my_afree((void*) tgtstr);
      }
      else
      if (res && length < alloc_length)
      {
        int addlen= length / cs->mbminlen * utf8->mbmaxlen, tgtlen;
        char *tgtstr= (char*) my_malloc(addlen+1, MYF(MY_WME));
        if (!tgtstr)
      goto cleanup;
        tgtlen= copy_and_convert(tgtstr, addlen, utf8,
                                 res, length, cs, &cut);
        tgtstr[tgtlen]= 0;
        value= xmlrpc_string_new_lp(env, tgtlen, tgtstr);
        my_free((void*) tgtstr, MYF(0));
      }
      my_afree((void*) str);
    } while (!value);
    break;

  case MYSQL_TYPE_BIT:
  case MYSQL_TYPE_GEOMETRY:    
  case MYSQL_TYPE_NEWDECIMAL:
    value= xmlrpc_base64_new(env, length, ptr);
    break;

  case MYSQL_TYPE_TINY_BLOB:
  case MYSQL_TYPE_MEDIUM_BLOB:
  case MYSQL_TYPE_LONG_BLOB:
  case MYSQL_TYPE_BLOB:
    value= xmlrpc_base64_new(env, length, ptr);
    break;

  case MYSQL_TYPE_NULL:
  default:
  cleanup:
    value= xmlrpc_nil_new(env);
    break;
  }
  return value;
}


static xmlrpc_value *
build_parameter(xmlrpc_env *env, MYSQL_PSM_CONTEXT context)
{
  xmlrpc_value *parameters;
  int i;
  
  parameters= xmlrpc_array_new(env);
  XMLRPC_FAIL_IF_FAULT(env);
  
  for (i= 0; i < context->arg_count; i++)
  {
    xmlrpc_value *value= val_field(env, context, i);
    XMLRPC_FAIL_IF_FAULT(env);
    xmlrpc_array_append_item(env, parameters, value);
    XMLRPC_FAIL_IF_FAULT(env);
  }
  return parameters;

cleanup:
  xmlrpc_DECREF(parameters);
  return NULL;
}


static int xmlrpc_plugin_execute(MYSQL_PSM_ROUTINE handle,
                                 MYSQL_PSM_CONTEXT context)
{
  xmlrpc_env env;
  xmlrpc_value *parameters, *result;
  struct xmlrpc_client *client;

  xmlrpc_env_init(&env);
  
  client= acquire_session(&env, context->thd);
  
  lua_getfield(L, 
  
  *(MYSQL_PSM_CONTEXT *) lua_newuserdata(client->L, sizeof(context))= context;
  luaL_getmetatable(client->L, "MySQL.context");
  lua_setmetatable(L, -2);
  
  rc= lua_pcall(client->L, 2, 0, 0);

  parameters= build_parameter(&env, context);
  
  XMLRPC_FAIL_IF_FAULT(&env);
  
  xmlrpc_client_call2(&env, client, handle->server, handle->method_name,
                      parameters, &result);

  XMLRPC_FAIL_IF_FAULT(&env);

  store_result(&env, context, result);

  xmlrpc_DECREF(result);

  release_session(context->thd);

  xmlrpc_env_clean(&env);
  return 0;

cleanup:
  my_error(ER_ERROR_WHEN_EXECUTING_COMMAND, MYF(0),
           "XMLRPC", env.fault_string);
  release_session(context->thd);
  xmlrpc_env_clean(&env);
  return -1;
}


static int xmlrpc_plugin_release(MYSQL_PSM_ROUTINE handle)
{
  if (handle && handle->server)
    xmlrpc_server_info_free(handle->server);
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

