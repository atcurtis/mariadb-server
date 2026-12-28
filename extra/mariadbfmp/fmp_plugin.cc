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
  The plugin in mariadbfmp: its library, its services, its variables and its
  init. This is a slice of what the server does in sql/sql_plugin.cc, and the
  names of the functions it mirrors are kept: plugin_dl_add() (the checks of
  the versions, the declarations, the services), plugin_opt_set_limits()
  (the my_option of a variable) and test_plugin_options() (the variables
  are set by my_getopt, as on the server's command line). The messages are
  read as read_texts() in sql/derror.cc reads them.
*/

#include "fmp.h"
#include <m_string.h>
#include <m_ctype.h>
#include <my_getopt.h>
#include <mysqld_error.h>
#include <mysql/service_my_print_error.h>
#include <mysql/service_kill_statement.h>
#include <mysql/service_base64.h>
#include <mysql/service_my_snprintf.h>
#include <service_versions.h>
#include <my_byteorder.h>
#include <dlfcn.h>
#include <stdarg.h>
#include <deque>
#include "fmp_services.h"       /* the names of every service of the server */

const st_mysql_psmlanguage *fmp_language;
const char *fmp_plugin_name;
static st_maria_plugin *plugin;
static bool initialized, said_hello;
/* Why the plugin can't run here, said at HELLO */
static std::string load_error;

/* For init(): what a plugin can look at of the server's st_plugin_int */
static struct
{
  LEX_CSTRING name;
  st_maria_plugin *plugin;
  char rest[512];
} plugin_int;


/* Services */

static void fmp_my_printv_error(uint nr, const char *format, ulong flags,
                                va_list args)
{
  char text[MYSQL_ERRMSG_SIZE];
  my_vsnprintf_ex(&my_charset_utf8mb3_general_ci, text, sizeof(text), format,
                  args);
  fmp_message(nr, flags, text);
}

static void fmp_my_error(uint nr, ulong flags, ...)
{
  const char *format= my_get_err_msg(nr);
  char text[MYSQL_ERRMSG_SIZE];
  if (!format)
    my_snprintf(text, sizeof(text), "Unknown error %d", nr);
  else
  {
    va_list args;
    va_start(args, flags);
    my_vsnprintf_ex(&my_charset_utf8mb3_general_ci, text, sizeof(text),
                    format, args);
    va_end(args);
  }
  fmp_message(nr, flags, text);
}

static void fmp_my_printf_error(uint nr, const char *format, ulong flags, ...)
{
  va_list args;
  va_start(args, flags);
  fmp_my_printv_error(nr, format, flags, args);
  va_end(args);
}

static struct my_print_error_service_st my_print_error_handler=
{ fmp_my_error, fmp_my_printf_error, fmp_my_printv_error };

static enum thd_kill_levels fmp_thd_kill_level(const MYSQL_THD thd)
{
  return thd ? (enum thd_kill_levels)
               ((const Fmp_session *) thd)->killed.load() : THD_IS_NOT_KILLED;
}

static struct kill_statement_service_st thd_kill_statement_handler=
{ fmp_thd_kill_level };

static struct base64_service_st base64_handler=
{
  my_base64_needed_encoded_length,
  my_base64_encode_max_arg_length,
  my_base64_needed_decoded_length,
  my_base64_decode_max_arg_length,
  my_base64_encode,
  my_base64_decode
};

static struct my_snprintf_service_st my_snprintf_handler=
{ my_snprintf, my_vsnprintf };

static int fmp_in_fence(void)
{
  return 1;
}

static struct psm_fence_service_st psm_fence_handler= { fmp_in_fence };

/*
  The leader's --cache-dir, else what HELLO says of the server's; and the
  server's psm_library_dir
*/
static std::string cache_dir, library_dir;

static const char *fmp_cache_dir(void)
{
  return cache_dir.c_str();
}

static const char *fmp_library_dir(void)
{
  return library_dir.c_str();
}

/* The server says what a library is, see fmp_ask_library() */
static int fmp_library(MYSQL_THD, const char *db, size_t db_length,
                       const char *name, size_t name_length,
                       struct st_mysql_psm_library *library)
{
  return fmp_ask_library(db, db_length, name, name_length, library);
}

static struct psm_library_service_st psm_library_handler=
{ fmp_library, fmp_cache_dir, fmp_library_dir };

/* The services a fence process has; debug_sync is NULL, as in a release */
static const struct
{
  const char *name;
  uint version;
  void *service;
} services[]=
{
  { "base64_service",             VERSION_base64,         &base64_handler },
  { "debug_sync_service",         VERSION_debug_sync,     NULL },
  { "my_print_error_service",     VERSION_my_print_error, &my_print_error_handler },
  { "my_snprintf_service",        VERSION_my_snprintf,    &my_snprintf_handler },
  { "psm_fence_service",          VERSION_psm_fence,      &psm_fence_handler },
  { "psm_library_service",        VERSION_psm_library,    &psm_library_handler },
  { "thd_kill_statement_service", VERSION_kill_statement, &thd_kill_statement_handler }
};


/*
  Every service of the server which the plugin uses must be one this
  process has. A pointer of a service which is not filled in holds its
  version, so a call through it would jump to a small address.
*/

static bool fill_services(void *dl, const char *path)
{
  for (const char *name : fmp_server_services)
  {
    void **ptr= (void **) dlsym(dl, name);
    if (!ptr)
      continue;
    size_t i;
    for (i= 0; i < array_elements(services); i++)
      if (!strcmp(services[i].name, name))
        break;
    if (i == array_elements(services))
    {
      load_error= std::string("the plugin needs the service ") + name +
                  ", which a fence process does not have";
      return true;
    }
    uint version= (uint) (intptr) *ptr;
    if (version > services[i].version ||
        (version >> 8) < (services[i].version >> 8))
    {
      load_error= std::string(path) + ": service '" + name +
                  "' interface version mismatch";
      return true;
    }
    *ptr= services[i].service;
  }
  return false;
}


/* Variables */

#undef MYSQL_SYSVAR_NAME
#define MYSQL_SYSVAR_NAME(name) name
#define PLUGIN_VAR_TYPEMASK 0x7f

/* The header which every variable starts with, as in sql_plugin.cc */
struct st_mysql_sys_var
{
  MYSQL_PLUGIN_VAR_HEADER;
};

typedef DECLARE_MYSQL_SYSVAR_BASIC(sysvar_bool_t, my_bool);
typedef DECLARE_MYSQL_THDVAR_BASIC(thdvar_bool_t, my_bool);
typedef DECLARE_MYSQL_SYSVAR_BASIC(sysvar_str_t, char *);
typedef DECLARE_MYSQL_THDVAR_BASIC(thdvar_str_t, char *);
typedef DECLARE_MYSQL_THDVAR_BASIC(thdvar_opaque_t, void *);
typedef DECLARE_MYSQL_SYSVAR_TYPELIB(sysvar_enum_t, unsigned long);
typedef DECLARE_MYSQL_THDVAR_TYPELIB(thdvar_enum_t, unsigned long);
typedef DECLARE_MYSQL_SYSVAR_TYPELIB(sysvar_set_t, ulonglong);
typedef DECLARE_MYSQL_THDVAR_TYPELIB(thdvar_set_t, ulonglong);
typedef DECLARE_MYSQL_SYSVAR_SIMPLE(sysvar_int_t, int);
typedef DECLARE_MYSQL_SYSVAR_SIMPLE(sysvar_long_t, long);
typedef DECLARE_MYSQL_SYSVAR_SIMPLE(sysvar_longlong_t, longlong);
typedef DECLARE_MYSQL_SYSVAR_SIMPLE(sysvar_uint_t, uint);
typedef DECLARE_MYSQL_SYSVAR_SIMPLE(sysvar_ulong_t, ulong);
typedef DECLARE_MYSQL_SYSVAR_SIMPLE(sysvar_ulonglong_t, ulonglong);
typedef DECLARE_MYSQL_SYSVAR_SIMPLE(sysvar_double_t, double);
typedef DECLARE_MYSQL_THDVAR_SIMPLE(thdvar_int_t, int);
typedef DECLARE_MYSQL_THDVAR_SIMPLE(thdvar_long_t, long);
typedef DECLARE_MYSQL_THDVAR_SIMPLE(thdvar_longlong_t, longlong);
typedef DECLARE_MYSQL_THDVAR_SIMPLE(thdvar_uint_t, uint);
typedef DECLARE_MYSQL_THDVAR_SIMPLE(thdvar_ulong_t, ulong);
typedef DECLARE_MYSQL_THDVAR_SIMPLE(thdvar_ulonglong_t, ulonglong);
typedef DECLARE_MYSQL_THDVAR_SIMPLE(thdvar_double_t, double);

static const char *bool_names[]= { "OFF", "ON", NullS };
static TYPELIB bool_typelib= CREATE_TYPELIB_FOR(bool_names);

#define OPTION_SET_LIMITS(type, options, opt) \
  options->var_type= type; \
  options->def_value= (opt)->def_val; \
  options->min_value= (opt)->min_val; \
  options->max_value= (opt)->max_val; \
  options->block_size= (long) (opt)->blk_sz

#define OPTION_SET_LIMITS_DOUBLE(options, opt) \
  options->var_type= GET_DOUBLE; \
  options->def_value= (longlong) getopt_double2ulonglong((opt)->def_val); \
  options->min_value= (longlong) getopt_double2ulonglong((opt)->min_val); \
  options->max_value= getopt_double2ulonglong((opt)->max_val); \
  options->block_size= (long) (opt)->blk_sz;

/* As the server's: the my_option of a variable, but its value */
static void plugin_opt_set_limits(struct my_option *options,
                                  const struct st_mysql_sys_var *opt)
{
  switch (opt->flags & (PLUGIN_VAR_TYPEMASK |
                        PLUGIN_VAR_UNSIGNED | PLUGIN_VAR_THDLOCAL)) {
  case PLUGIN_VAR_INT:
    OPTION_SET_LIMITS(GET_INT, options, (sysvar_int_t*) opt);
    break;
  case PLUGIN_VAR_INT | PLUGIN_VAR_UNSIGNED:
    OPTION_SET_LIMITS(GET_UINT, options, (sysvar_uint_t*) opt);
    break;
  case PLUGIN_VAR_LONG:
    OPTION_SET_LIMITS(GET_LONG, options, (sysvar_long_t*) opt);
    break;
  case PLUGIN_VAR_LONG | PLUGIN_VAR_UNSIGNED:
    OPTION_SET_LIMITS(GET_ULONG, options, (sysvar_ulong_t*) opt);
    break;
  case PLUGIN_VAR_LONGLONG:
    OPTION_SET_LIMITS(GET_LL, options, (sysvar_longlong_t*) opt);
    break;
  case PLUGIN_VAR_LONGLONG | PLUGIN_VAR_UNSIGNED:
    OPTION_SET_LIMITS(GET_ULL, options, (sysvar_ulonglong_t*) opt);
    break;
  case PLUGIN_VAR_ENUM:
    options->var_type= GET_ENUM;
    options->typelib= ((sysvar_enum_t*) opt)->typelib;
    options->def_value= ((sysvar_enum_t*) opt)->def_val;
    options->min_value= options->block_size= 0;
    options->max_value= options->typelib->count - 1;
    break;
  case PLUGIN_VAR_SET:
    options->var_type= GET_SET;
    options->typelib= ((sysvar_set_t*) opt)->typelib;
    options->def_value= ((sysvar_set_t*) opt)->def_val;
    options->min_value= options->block_size= 0;
    options->max_value= (1ULL << options->typelib->count) - 1;
    break;
  case PLUGIN_VAR_BOOL:
    options->var_type= GET_BOOL;
    options->def_value= ((sysvar_bool_t*) opt)->def_val;
    options->typelib= &bool_typelib;
    break;
  case PLUGIN_VAR_STR:
    options->var_type= ((opt->flags & PLUGIN_VAR_MEMALLOC) ?
                        GET_STR_ALLOC : GET_STR);
    options->def_value= (intptr) ((sysvar_str_t*) opt)->def_val;
    break;
  case PLUGIN_VAR_DOUBLE:
    OPTION_SET_LIMITS_DOUBLE(options, (sysvar_double_t*) opt);
    break;
  case PLUGIN_VAR_INT | PLUGIN_VAR_THDLOCAL:
    OPTION_SET_LIMITS(GET_INT, options, (thdvar_int_t*) opt);
    break;
  case PLUGIN_VAR_INT | PLUGIN_VAR_UNSIGNED | PLUGIN_VAR_THDLOCAL:
    OPTION_SET_LIMITS(GET_UINT, options, (thdvar_uint_t*) opt);
    break;
  case PLUGIN_VAR_LONG | PLUGIN_VAR_THDLOCAL:
    OPTION_SET_LIMITS(GET_LONG, options, (thdvar_long_t*) opt);
    break;
  case PLUGIN_VAR_LONG | PLUGIN_VAR_UNSIGNED | PLUGIN_VAR_THDLOCAL:
    OPTION_SET_LIMITS(GET_ULONG, options, (thdvar_ulong_t*) opt);
    break;
  case PLUGIN_VAR_LONGLONG | PLUGIN_VAR_THDLOCAL:
    OPTION_SET_LIMITS(GET_LL, options, (thdvar_longlong_t*) opt);
    break;
  case PLUGIN_VAR_LONGLONG | PLUGIN_VAR_UNSIGNED | PLUGIN_VAR_THDLOCAL:
    OPTION_SET_LIMITS(GET_ULL, options, (thdvar_ulonglong_t*) opt);
    break;
  case PLUGIN_VAR_DOUBLE | PLUGIN_VAR_THDLOCAL:
    OPTION_SET_LIMITS_DOUBLE(options, (thdvar_double_t*) opt);
    break;
  case PLUGIN_VAR_ENUM | PLUGIN_VAR_THDLOCAL:
    options->var_type= GET_ENUM;
    options->typelib= ((thdvar_enum_t*) opt)->typelib;
    options->def_value= ((thdvar_enum_t*) opt)->def_val;
    options->min_value= options->block_size= 0;
    options->max_value= options->typelib->count - 1;
    break;
  case PLUGIN_VAR_SET | PLUGIN_VAR_THDLOCAL:
    options->var_type= GET_SET;
    options->typelib= ((thdvar_set_t*) opt)->typelib;
    options->def_value= ((thdvar_set_t*) opt)->def_val;
    options->min_value= options->block_size= 0;
    options->max_value= (1ULL << options->typelib->count) - 1;
    break;
  case PLUGIN_VAR_BOOL | PLUGIN_VAR_THDLOCAL:
    options->var_type= GET_BOOL;
    options->def_value= ((thdvar_bool_t*) opt)->def_val;
    options->typelib= &bool_typelib;
    break;
  case PLUGIN_VAR_STR | PLUGIN_VAR_THDLOCAL:
    options->var_type= ((opt->flags & PLUGIN_VAR_MEMALLOC) ?
                        GET_STR_ALLOC : GET_STR);
    options->def_value= (intptr) ((thdvar_str_t*) opt)->def_val;
    break;
  default:                      /* opaque: not an option */
    options->var_type= GET_NO_ARG;
    break;
  }
  /* Every value is given, whatever the server's command line allows */
  options->arg_type= REQUIRED_ARG;
}

/*
  A variable of the plugin, or of another plugin in its library: the
  plugin's code can use those too, as in the server, where they are there
  when that plugin is installed. They have their defaults, and the server
  sets only the plugin's own.
*/
struct Fmp_var
{
  st_mysql_sys_var *var;
  bool session;                 /* THDVAR */
  bool own;                     /* of the plugin */
  int offset;                   /* in Fmp_session::vars */
  my_option option;             /* its value points to the global one */
};

/* The option names of the other plugins' variables: plugin_name */
static std::deque<std::string> other_names;

static std::vector<Fmp_var> vars;
static int session_vars_size;
/*
  The values of string variables are copies of this process, by where they
  are; a default is the plugin's own, and not in here
*/
static std::map<char **, char *> strings;

static int var_type(const st_mysql_sys_var *var)
{
  return var->flags & PLUGIN_VAR_TYPEMASK;
}

/* The THDVAR() of a session */
static void *fmp_resolve(MYSQL_THD thd, int offset)
{
  return ((Fmp_session *) thd)->vars + offset;
}

/* The value of a global variable: the pointer after the header */
static void *global_value(st_mysql_sys_var *var)
{
  return ((sysvar_bool_t *) var)->value;
}

/*
  Where the resolve pointer of a THDVAR is: after the default, and after
  the limits for the simple ones.
*/
static void set_resolve(st_mysql_sys_var *var)
{
  typedef void *(*resolve_t)(MYSQL_THD, int);
  resolve_t r= fmp_resolve;
  switch (var_type(var)) {
  case PLUGIN_VAR_BOOL:
    ((thdvar_bool_t *) var)->resolve= (my_bool *(*)(MYSQL_THD, int)) r;
    break;
  case PLUGIN_VAR_STR:
    ((thdvar_str_t *) var)->resolve= (char **(*)(MYSQL_THD, int)) r;
    break;
  case PLUGIN_VAR_OPAQUE:
    ((thdvar_opaque_t *) var)->resolve= (void **(*)(MYSQL_THD, int)) r;
    break;
  case PLUGIN_VAR_ENUM:
    ((thdvar_enum_t *) var)->resolve= (unsigned long *(*)(MYSQL_THD, int)) r;
    break;
  case PLUGIN_VAR_SET:
    ((thdvar_set_t *) var)->resolve= (ulonglong *(*)(MYSQL_THD, int)) r;
    break;
  case PLUGIN_VAR_INT:
    ((thdvar_int_t *) var)->resolve= (int *(*)(MYSQL_THD, int)) r;
    break;
  case PLUGIN_VAR_LONG:
    ((thdvar_long_t *) var)->resolve= (long *(*)(MYSQL_THD, int)) r;
    break;
  case PLUGIN_VAR_LONGLONG:
    ((thdvar_longlong_t *) var)->resolve= (longlong *(*)(MYSQL_THD, int)) r;
    break;
  case PLUGIN_VAR_DOUBLE:
    ((thdvar_double_t *) var)->resolve= (double *(*)(MYSQL_THD, int)) r;
    break;
  }
}

static bool known_type(const st_mysql_sys_var *var)
{
  switch (var_type(var)) {
  case PLUGIN_VAR_BOOL: case PLUGIN_VAR_INT: case PLUGIN_VAR_LONG:
  case PLUGIN_VAR_LONGLONG: case PLUGIN_VAR_STR: case PLUGIN_VAR_ENUM:
  case PLUGIN_VAR_SET: case PLUGIN_VAR_DOUBLE:
    return true;
  case PLUGIN_VAR_OPAQUE:
    return (var->flags & PLUGIN_VAR_THDLOCAL) != 0;
  }
  return false;
}

static bool register_vars(st_maria_plugin *decl)
{
  for (st_mysql_sys_var **v= decl->system_vars; v && *v; v++)
  {
    Fmp_var fv;
    bool known= false;
    for (const Fmp_var &other : vars)
      known|= other.var == *v;
    if (known)                  /* in the plugin's own, which come first */
      continue;
    memset((void *) &fv, 0, sizeof(fv));
    fv.var= *v;
    fv.own= decl == plugin;
    if (!known_type(fv.var))
    {
      load_error= std::string("the variable ") + fv.var->name +
                  " is of a type which is not known";
      return true;
    }
    fv.session= (fv.var->flags & PLUGIN_VAR_THDLOCAL) != 0;
    if (fv.own)
      fv.option.name= fv.var->name;
    else
    {
      other_names.push_back(std::string(decl->name) + "_" + fv.var->name);
      fv.option.name= other_names.back().c_str();
    }
    fv.option.comment= fv.var->comment;
    plugin_opt_set_limits(&fv.option, fv.var);
    if (fv.session)
    {
      fv.offset= session_vars_size;
      session_vars_size+= 8;    /* every type fits, aligned */
      ((thdvar_int_t *) fv.var)->offset= fv.offset;
      set_resolve(fv.var);
    }
    else
      fv.option.value= global_value(fv.var);
    vars.push_back(fv);
  }
  return false;
}

/* What my_getopt says goes to the request's messages */
static void fmp_getopt_reporter(enum loglevel level, const char *format, ...)
{
  if (level != ERROR_LEVEL)
    return;
  char text[MYSQL_ERRMSG_SIZE];
  va_list args;
  va_start(args, format);
  my_vsnprintf(text, sizeof(text), format, args);
  va_end(args);
  fmp_message(ER_WRONG_ARGUMENTS, 0, text);
}

static my_bool fmp_get_one_option(const struct my_option *, const char *,
                                  const char *)
{
  return 0;
}

static bool is_string(const Fmp_var &fv)
{
  return fv.option.var_type == GET_STR || fv.option.var_type == GET_STR_ALLOC;
}

static char **value_of(Fmp_session *session, const Fmp_var &fv)
{
  return (char **) (fv.session ? session->vars + fv.offset : fv.option.value);
}

/* NULL is NULL; a copy otherwise */
static bool set_string(char **at, const char *value)
{
  char *copy= NULL;
  if (value && !(copy= my_strdup(PSI_NOT_INSTRUMENTED, value, MYF(MY_WME))))
    return true;
  auto old= strings.find(at);
  if (old != strings.end())
  {
    my_free(old->second);
    strings.erase(old);
  }
  if (copy)
    strings[at]= copy;
  *at= copy;
  return false;
}

/*
  Sets variables of the session (or the global ones, if session is NULL)
  from "--name=value" options, "--name" for a string which is NULL; with
  init, every one of them first gets its default, as at the server's start.
  The strings are set here, the rest by my_getopt.
*/
static bool set_options(Fmp_session *session,
                        const std::vector<std::string> &options, bool init)
{
  std::vector<my_option> longopts;
  for (const Fmp_var &fv : vars)
  {
    if (fv.session != (session != NULL) || fv.option.var_type == GET_NO_ARG)
      continue;
    if (!fv.own && !init)
      continue;
    if (is_string(fv))
    {
      if (init)
      {
        set_string(value_of(session, fv), NULL);
        *value_of(session, fv)= (char *) (intptr) fv.option.def_value;
      }
      continue;
    }
    my_option o= fv.option;
    if (session)
      o.value= session->vars + fv.offset;
    longopts.push_back(o);
  }
  my_option end;
  memset((void *) &end, 0, sizeof(end));
  longopts.push_back(end);

  std::vector<char *> argv;
  argv.push_back((char *) "mariadbfmp");
  for (const std::string &o : options)
  {
    size_t eq= o.find('=');
    std::string name= o.substr(2, eq == std::string::npos ? std::string::npos
                                                          : eq - 2);
    const Fmp_var *string_var= NULL;
    for (const Fmp_var &fv : vars)
      if (fv.own && fv.session == (session != NULL) && is_string(fv) &&
          !my_strcasecmp_latin1(fv.var->name, name.c_str()))
        string_var= &fv;
    if (!string_var)
      argv.push_back((char *) o.c_str());
    else if (set_string(value_of(session, *string_var),
                        eq == std::string::npos ? NULL : o.c_str() + eq + 1))
      return true;
  }
  argv.push_back(NULL);
  int argc= (int) argv.size() - 1;
  char **args= argv.data();

  my_handle_options_init_variables= init;
  my_getopt_error_reporter= fmp_getopt_reporter;
  int error= handle_options(&argc, &args, longopts.data(), fmp_get_one_option);
  my_handle_options_init_variables= 1;
  return error != 0;
}

bool fmp_set_options(Fmp_session *session,
                     const std::vector<std::string> &options)
{
  return set_options(session, options, false);
}

bool fmp_session_start(Fmp_session *session)
{
  if (!(session->vars= (char *) my_malloc(PSI_NOT_INSTRUMENTED,
                                          session_vars_size + 8,
                                          MYF(MY_WME | MY_ZEROFILL))))
    return true;
  return set_options(session, std::vector<std::string>(), true);
}

void fmp_session_end(Fmp_session *session)
{
  for (const Fmp_var &fv : vars)
    if (fv.session && is_string(fv))
      set_string(value_of(session, fv), NULL);
  my_free(session->vars);
  session->vars= NULL;
}

/* The text of a value, as the server's SHOW VARIABLES has it */
static bool option_text(const my_option &o, const void *value,
                        std::string *out)
{
  char buf[64];
  switch (o.var_type & GET_TYPE_MASK) {
  case GET_BOOL:
    *out= *(const my_bool *) value ? "ON" : "OFF";
    return false;
  case GET_INT:
    snprintf(buf, sizeof(buf), "%d", *(const int *) value);
    break;
  case GET_UINT:
    snprintf(buf, sizeof(buf), "%u", *(const uint *) value);
    break;
  case GET_LONG:
    snprintf(buf, sizeof(buf), "%ld", *(const long *) value);
    break;
  case GET_ULONG:
    snprintf(buf, sizeof(buf), "%lu", *(const ulong *) value);
    break;
  case GET_LL:
    snprintf(buf, sizeof(buf), "%lld", *(const longlong *) value);
    break;
  case GET_ULL:
    snprintf(buf, sizeof(buf), "%llu", *(const ulonglong *) value);
    break;
  case GET_DOUBLE:
    snprintf(buf, sizeof(buf), "%.17g", *(const double *) value);
    break;
  case GET_ENUM:
    *out= get_type(o.typelib, (uint) *(const ulong *) value);
    return false;
  case GET_SET:
  {
    ulonglong set= *(const ulonglong *) value;
    out->clear();
    for (uint i= 0; i < o.typelib->count; i++)
    {
      if (set & (1ULL << i))
      {
        if (!out->empty())
          *out+= ",";
        *out+= o.typelib->type_names[i];
      }
    }
    return false;
  }
  case GET_STR:
  case GET_STR_ALLOC:
  {
    const char *s= *(char * const *) value;
    if (!s)
      return true;              /* NULL */
    *out= s;
    return false;
  }
  default:
    return true;
  }
  *out= buf;
  return false;
}

void fmp_session_options(Fmp_session *session, std::vector<std::string> *out)
{
  out->clear();
  for (const Fmp_var &fv : vars)
  {
    if (!fv.own || !fv.session || fv.option.var_type == GET_NO_ARG ||
        (fv.var->flags & PLUGIN_VAR_READONLY))
      continue;
    std::string text;
    if (option_text(fv.option, session->vars + fv.offset, &text))
      out->push_back(std::string("--") + fv.var->name);
    else
      out->push_back(std::string("--") + fv.var->name + "=" + text);
  }
}


/* Messages */

#define MAX_ERROR_RANGES 4
#define ERRORS_PER_RANGE 1000
static const char ***messages;

static const char **get_server_errmsgs(int nr)
{
  return messages[(nr - ER_ERROR_FIRST) / ERRORS_PER_RANGE];
}

/* As read_texts() in sql/derror.cc, for the server's language */
static bool read_messages(const char *dir, const char *language)
{
  char path[FN_REFLEN], lang_path[FN_REFLEN];
  uchar head[32];
  uint errors_per_range[MAX_ERROR_RANGES + 1];
  File file;

  strxnmov(lang_path, sizeof(lang_path) - 1, dir, "/", language, NullS);
  fn_format(path, "errmsg.sys", lang_path, "", 4);
  if ((file= my_open(path, O_RDONLY | O_BINARY, MYF(0))) < 0)
  {
    load_error= std::string("can't find messagefile '") + path + "'";
    return true;
  }
  if (my_read(file, head, 32, MYF(MY_NABP)) ||
      head[0] != 254 || head[1] != 254 || head[2] != 2 || head[3] != 5)
  {
    my_close(file, MYF(0));
    load_error= std::string("incompatible header in messagefile '") + path +
                "'";
    return true;
  }
  size_t text_length= uint4korr(head + 6);
  uint errors= uint2korr(head + 12);
  uint sections= uint2korr(head + 14);
  if (sections != MAX_ERROR_RANGES)
  {
    my_close(file, MYF(0));
    load_error= std::string("messagefile '") + path +
                "' is for another version";
    return true;
  }

  if (!(messages= (const char ***)
        my_malloc(PSI_NOT_INSTRUMENTED,
                  (MAX_ERROR_RANGES + 1) * sizeof(char **) +
                  MY_MAX(text_length, errors * 2) + errors * sizeof(char *),
                  MYF(MY_WME))))
  {
    my_close(file, MYF(0));
    return true;
  }
  const char **point= (const char **) (messages + MAX_ERROR_RANGES);
  uchar *buff= (uchar *) (point + errors);
  if (my_read(file, buff, (errors + sections) * 2, MYF(MY_NABP)))
    goto err;
  {
    uchar *pos= buff;
    size_t offset= 0;
    for (uint i= 0; i < sections; i++)
    {
      messages[i]= point + offset;
      errors_per_range[i]= uint2korr(pos);
      offset+= errors_per_range[i];
      pos+= 2;
    }
    offset= 0;
    for (uint i= 0; i < errors; i++)
    {
      point[i]= (char *) buff + offset;
      offset+= uint2korr(pos);
      pos+= 2;
    }
  }
  if (my_read(file, buff, text_length, MYF(MY_NABP)))
    goto err;
  my_close(file, MYF(0));

  for (uint i= 0; i < MAX_ERROR_RANGES; i++)
  {
    if (errors_per_range[i] &&
        my_error_register(get_server_errmsgs, (i + 1) * ERRORS_PER_RANGE,
                          (i + 1) * ERRORS_PER_RANGE +
                          errors_per_range[i] - 1))
      return true;
  }
  return false;

err:
  my_close(file, MYF(0));
  load_error= std::string("can't read from messagefile '") + path + "'";
  return true;
}


/* The library: as plugin_dl_add() */

bool fmp_load(const char *library, const char *name,
              const std::string &own_cache_dir)
{
  cache_dir= own_cache_dir;
  void *dl= dlopen(library, RTLD_NOW);
  if (!dl)
  {
    fprintf(stderr, "mariadbfmp: %s\n", dlerror());
    return true;
  }
  int *version= (int *) dlsym(dl, "_maria_plugin_interface_version_");
  int *size= (int *) dlsym(dl, "_maria_sizeof_struct_st_plugin_");
  char *decls= (char *) dlsym(dl, "_maria_plugin_declarations_");
  if (!version || !size || !decls ||
      (*version >> 8) != (MARIA_PLUGIN_INTERFACE_VERSION >> 8))
  {
    fprintf(stderr, "mariadbfmp: %s is not a plugin of this version\n",
            library);
    return true;
  }
  for (char *p= decls; ((st_maria_plugin *) p)->info; p+= *size)
  {
    st_maria_plugin *decl= (st_maria_plugin *) p;
    if (decl->type == MariaDB_PSM_PLUGIN && decl->name &&
        !my_strcasecmp_latin1(decl->name, name))
    {
      plugin= decl;
      break;
    }
  }
  if (!plugin)
  {
    fprintf(stderr, "mariadbfmp: %s has no language %s\n", library, name);
    return true;
  }
  fmp_language= (const st_mysql_psmlanguage *) plugin->info;
  fmp_plugin_name= plugin->name;
  if ((fmp_language->interface_version >> 8) !=
      (MariaDB_PSM_INTERFACE_VERSION >> 8))
  {
    fprintf(stderr, "mariadbfmp: %s: the psm interface is not of this "
            "version\n", library);
    return true;
  }
  /* What is wrong with the plugin is said at HELLO, where it is asked */
  if (!fill_services(dl, library))
  {
    if (!register_vars(plugin))
      for (char *p= decls; ((st_maria_plugin *) p)->info; p+= *size)
        if ((st_maria_plugin *) p != plugin &&
            register_vars((st_maria_plugin *) p))
          break;
  }
  return false;
}


/*
  HELLO: the messages, then the global variables, at their defaults and then
  at the server's values, then init().
*/
bool fmp_hello(Psm_fence_reader *r)
{
  uint32 version, count;
  const char *dir, *language, *charsets, *cache, *libraries;
  size_t dir_length, language_length, charsets_length, cache_length,
         libraries_length;
  std::vector<std::string> options;

  if (said_hello)
  {
    fmp_message(ER_UNKNOWN_ERROR, 0, "HELLO was said already");
    return true;
  }
  said_hello= true;
  if (r->u32(&version) || r->bytes(&dir, &dir_length) ||
      r->bytes(&language, &language_length) ||
      r->bytes(&charsets, &charsets_length) ||
      r->bytes(&cache, &cache_length) ||
      r->bytes(&libraries, &libraries_length) || r->u32(&count))
    return true;
  if (cache_dir.empty())
    cache_dir.assign(cache, cache_length);
  library_dir.assign(libraries, libraries_length);
  for (uint32 i= 0; i < count; i++)
  {
    const char *s;
    size_t length;
    if (r->bytes(&s, &length))
      return true;
    options.push_back(std::string(s, length));
  }
  if (version != PSM_FENCE_PROTOCOL_VERSION)
  {
    fmp_message(ER_UNKNOWN_ERROR, 0, "the protocol is of another version");
    return true;
  }
  if (load_error.empty() &&
      !read_messages(std::string(dir, dir_length).c_str(),
                     std::string(language, language_length).c_str()) &&
      charsets_length)
  {
    static char charsets_dir_buf[FN_REFLEN];
    strmake(charsets_dir_buf, charsets, MY_MIN(charsets_length,
                                               sizeof(charsets_dir_buf) - 1));
    charsets_dir= charsets_dir_buf;
  }
  if (!load_error.empty())
  {
    fmp_message(ER_CANT_INITIALIZE_UDF, 0, load_error.c_str());
    return true;
  }
  if (cache_dir.empty() && fmp_language->load_library)
  {
    fmp_message(ER_CANT_INITIALIZE_UDF, 0, "psm_fenced_cache_dir is not set, "
                "and the fmp has no --cache-dir");
    return true;
  }
  if (set_options(NULL, options, true))
    return true;
  plugin_int.name.str= plugin->name;
  plugin_int.name.length= strlen(plugin->name);
  plugin_int.plugin= plugin;
  if (plugin->init && plugin->init(&plugin_int))
  {
    fmp_message(ER_CANT_INITIALIZE_UDF, 0, "the plugin's init failed");
    return true;
  }
  initialized= true;
  return false;
}


void fmp_unload()
{
  if (initialized && plugin->deinit)
    plugin->deinit(&plugin_int);
  initialized= false;
  for (const Fmp_var &fv : vars)
    if (!fv.session && is_string(fv))
      set_string(value_of(NULL, fv), NULL);
}
