/*
Copyright (c) 2007-2012 Antony T Curtis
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

#define PERL_NO_GET_CONTEXT

#include <EXTERN.h>
#include <perl.h>
#include <XSUB.h>
#include <perl_init.h>

#ifndef MULTIPLICITY
#error "This plugin needs a Perl which was built with usemultiplicity"
#endif

#undef my_vsnprintf
#undef my_snprintf
#undef my_atof
#undef my_stat
#undef my_popen
#undef my_pclose
#undef my_strtod
#undef instr
#undef U_32

#include <my_global.h>
#include <my_sys.h>
#include <m_ctype.h>
#include <m_string.h>
#include <mysql.h>
#include <mysql/plugin_psm.h>
#include <mysqld_error.h>
#include <dlfcn.h>
#include <locale.h>

#define BINARY_CHARSET_NUMBER 63


/*
  The interpreter of a session. It is made when the session calls its first
  routine and lives until the session ends. Nothing in it is shared, so there
  is no lock.
*/

struct st_perl_thread
{
  MYSQL_THD thd;
  PerlInterpreter *interp;
  locale_t locale;              /* Perl changes the locale of the thread */
  SV *find_routine;
  SV *exec_routine;
  MYSQL_PSM_CONTEXT context;    /* of the call which is running, or NULL */
  bool failed;                  /* a callback did, the session has its error */
};

struct st_mysql_psmroutine
{
  SV *routine;
  size_t name_length;
  char name[1];
};

#define MY_CXT_KEY "MySQLUDF::_guts"

typedef struct
{
  st_perl_thread *thread;
} my_cxt_t;

START_MY_CXT


/*
  The first interpreter of the process is special: only it can change the
  environment and the signal handlers. So it never runs a routine.
*/
static st_perl_thread init_thread;


/*
  Switch the thread to an interpreter, and back at the end of the block. A
  routine can run inside of another one.

  A thread which is not in Perl gets the context of the first interpreter: Perl
  can not set none, and that one is never freed.
*/

class Enter_perl
{
  st_perl_thread *m_thread;
  void *m_context;
  locale_t m_locale;
public:
  Enter_perl(st_perl_thread *thread)
   :m_thread(thread), m_context(NULL), m_locale(uselocale(0))
  {
    /* Until there is an interpreter, this reads a key of somebody else */
    if (init_thread.interp)
      m_context= PERL_GET_CONTEXT;
    if (thread->interp)
      PERL_SET_CONTEXT(thread->interp);
    if (thread->locale)
      uselocale(thread->locale);
  }
  ~Enter_perl()
  {
    m_thread->locale= uselocale(0);
    if (!m_context)
      m_context= init_thread.interp;
    if (m_context)
      PERL_SET_CONTEXT(m_context);
    uselocale(m_locale);
  }
};


class MySQLCallback :public st_mysql_psmcontext
{
  /* The message of the server is better than what the Perl code can say */
  int check(pTHX_ int error)
  {
    dMY_CXT;
    if (error)
      MY_CXT.thread->failed= true;
    return error;
  }
public:
  int get_arg_count() const { return (int) arg_count; }
  int has_result() const { return is_function; }
  int store_null(pTHX_ int idx)
  { return check(aTHX_ cb->store_null(this, idx)); }
  int store_string(pTHX_ int idx, SV *value)
  {
    STRLEN length;
    const char *str= SvPV(value, length);
    /* A string which has only bytes is latin1 */
    return check(aTHX_ cb->store_string(this, idx, str, length,
                                        SvUTF8(value) ? NULL : latin1));
  }
  int store_double(pTHX_ int idx, double value)
  { return check(aTHX_ cb->store_double(this, idx, value, -1)); }
  int store_integer(pTHX_ int idx, long long value)
  { return check(aTHX_ cb->store_integer(this, idx, value, 0)); }
  int val_null(pTHX_ int idx)
  {
    int res= cb->val_null(this, idx);
    check(aTHX_ res < 0);
    return res;
  }
  SV *val_string(pTHX_ int idx);
  long long val_integer(int idx) { return cb->val_integer(this, idx); }
  double val_double(int idx) { return cb->val_double(this, idx); }
  int row_field(pTHX_ const char *title, int type, int size, int precision)
  { return check(aTHX_ cb->row_field(this, title, type, size, precision)); }
  int row_prepare(pTHX) { return check(aTHX_ cb->row_prepare(this)); }
  int row_send(pTHX) { return check(aTHX_ cb->row_send(this)); }
  int row_send_eof(pTHX) { return check(aTHX_ cb->row_send_eof(this)); }
};


/* Text becomes a string of characters, and binary data a string of bytes */

SV *MySQLCallback::val_string(pTHX_ int idx)
{
  CHARSET_INFO *cs;
  size_t length;
  const char *str= cb->val_string(this, idx, &length, &cs);
  const uchar *pos, *end;
  SV *sv;
  U8 *to, *start;

  if (!str)
    return &PL_sv_undef;

  pos= (const uchar *) str;
  end= pos + length;
  if (cs->number != BINARY_CHARSET_NUMBER && cs->mbminlen == 1)
  {
    while (pos < end && *pos < 0x80)
      pos++;
  }
  if (cs->number == BINARY_CHARSET_NUMBER || pos == end)
    return newSVpvn(str, length);

  /* The functions of the server to convert a string are not available */
  pos= (const uchar *) str;
  sv= newSV(length / cs->mbminlen * 4 + 1);
  SvPOK_on(sv);
  to= start= (U8 *) SvPVX(sv);
  while (pos < end)
  {
    my_wc_t wc;
    int res= my_ci_mb_wc(cs, &wc, pos, end);
    if (res > 0)
      pos+= res;
    else
    {
      wc= '?';
      pos+= res < 0 && res > MY_CS_TOOSMALL ? -res : (int) cs->mbminlen;
    }
    to= uvchr_to_utf8(to, (UV) wc);
  }
  *to= 0;
  SvCUR_set(sv, to - start);
  SvUTF8_on(sv);
  return sv;
}


/* The object is only good for the call which it was made for */

static MYSQL_PSM_CONTEXT running_context(pTHX_ SV *object)
{
  dMY_CXT;
  MYSQL_PSM_CONTEXT context= MY_CXT.thread ? MY_CXT.thread->context : NULL;
  if (!context || !sv_isobject(object) || !SvIOK(SvRV(object)) ||
      INT2PTR(MYSQL_PSM_CONTEXT, SvIV(SvRV(object))) != context)
    croak("This is not the context of the running routine");
  return context;
}


static MYSQL_THDVAR_OPAQUE(thread, struct st_perl_thread);

static char *perl_module_path;
static char *perl_udf_module;
static char *find_routine_name;
static char *exec_routine_name;
static char perl_version[64];

static int perl_thread_init(st_perl_thread *thread);


static void report_error(const char *errmsg)
{
  int length= (int) strlen(errmsg);
  while (length && errmsg[length - 1] == '\n')
    length--;
  my_printf_error(ER_ERROR_WHEN_EXECUTING_COMMAND, "Perl: %.*s", MYF(0),
                  length, errmsg);
}


/* Report $@, unless the session has an error already */

static void report_perl_error(pTHX_ st_perl_thread *thread)
{
  if (!thread->failed)
    report_error(SvTRUE(ERRSV) ? SvPVutf8_nolen(ERRSV) : "unknown error");
}


static st_perl_thread* acquire_perl(MYSQL_THD thd)
{
  st_perl_thread *thread;
  
  if (!(thread= THDVAR(thd, thread)))
  {
    if (!(thread= (st_perl_thread *) calloc(1, sizeof(st_perl_thread))))
    {
      report_error("out of memory");
      return 0;
    }

    {
      Enter_perl enter(thread);
      if (!(thread->interp= perl_udf_startup()))
        report_error("failed to initialize Perl interpreter");
      else if (perl_thread_init(thread))
      {
        dTHXa(thread->interp);
        report_perl_error(aTHX_ thread);
        perl_udf_shutdown(thread->interp);
        thread->interp= NULL;
      }
    }
    if (!thread->interp)
    {
      free(thread);
      return 0;
    }

    thread->thd= thd;
    THDVAR(thd, thread)= thread;
  }
  
  return thread;
}


static void perl_udf_close_session(MYSQL_THD thd)
{
  st_perl_thread *thread= THDVAR(thd, thread);
  if (thread)
  {
    THDVAR(thd, thread)= 0;
    {
      Enter_perl enter(thread);
      perl_udf_shutdown(thread->interp);
    }
    free(thread);
  }
}


static int udf_find_routine(st_perl_thread *thread,
                            MYSQL_PSM_ROUTINE handle,
                            const char *name, size_t name_length)
{
  int count, error= 0;
  dTHXa(thread->interp);
  Enter_perl enter(thread);
  dSP;

  ENTER;SAVETMPS;
  PUSHMARK(SP);

  XPUSHs(newSVpvn_flags(name, name_length, SVs_TEMP | SVf_UTF8));
  handle->routine= Nullsv;

  PUTBACK;
  count= call_sv(thread->find_routine, G_EVAL | G_SCALAR);
  SPAGAIN;

  if (count == 1)
  {
    handle->routine= SvREFCNT_inc(POPs);
  }

  PUTBACK;

  if (SvTRUE(ERRSV) || !handle->routine || !SvOK(handle->routine))
  {
    report_perl_error(aTHX_ thread);
    SvREFCNT_dec(handle->routine);
    handle->routine= Nullsv;
    error= ESRCH;
  }
  FREETMPS;LEAVE;

  return error;
}


static int perl_udf_find(MYSQL_THD thd, MYSQL_PSM_ROUTINE *phandle,
                         const char *name, size_t name_length)
{
  st_perl_thread *thread= acquire_perl(thd);
  int error;

  if (!thread)
    return ENOMEM;

  thread->failed= false;
  if (!(*phandle= (MYSQL_PSM_ROUTINE) malloc(sizeof(**phandle) + name_length)))
  {
    report_error("out of memory");
    return ENOMEM;
  }

  memcpy((*phandle)->name, name, name_length);
  (*phandle)->name[name_length]= '\0';
  (*phandle)->name_length= name_length;

  if ((error= udf_find_routine(thread, *phandle, name, name_length)))
  {
    free(*phandle);
    *phandle= NULL;
  }

  return error;
}


static int perl_udf_release(MYSQL_THD thd, MYSQL_PSM_ROUTINE handle)
{
  st_perl_thread *thread= THDVAR(thd, thread);
  {
    Enter_perl enter(thread);
    dTHXa(thread->interp);
    SvREFCNT_dec(handle->routine);
  }
  free(handle);
  return 0;
}


static int perl_udf_execute(MYSQL_PSM_ROUTINE handle,
                            MYSQL_PSM_CONTEXT context)
{
  int error= 0;
  st_perl_thread *thread= THDVAR(context->thd, thread);
  MYSQL_PSM_CONTEXT outer_context= thread->context;
  dTHXa(thread->interp);
  Enter_perl enter(thread);

  thread->context= context;
  thread->failed= false;

  {
    SV *sv_context;

    dSP;

    ENTER;SAVETMPS;
    PUSHMARK(SP);

    sv_context= sv_newmortal();
    sv_setref_iv(sv_context, "MySQLUDF", PTR2IV(context));

    XPUSHs(sv_context);
    XPUSHs(handle->routine);

    PUTBACK;
    call_sv(thread->exec_routine, G_EVAL | G_SCALAR | G_DISCARD);

    if (SvTRUE(ERRSV))
    {
      report_perl_error(aTHX_ thread);
      error= EINVAL;
    }
    FREETMPS;LEAVE;
  }

  thread->context= outer_context;
  return error;  
}


static int perl_udf_init(void *arg __attribute__((unused)))
{
  Dl_info info;

  if (!perl_module_path)
  {
    my_printf_error(ER_CANT_INITIALIZE_UDF,
                    "Perl: module-path has not been configured", MYF(0));
    return -1;
  }

  /* The library stays in memory, and so does the first interpreter */
  if (init_thread.interp)
    return 0;

  /*
    We need to load the libperl.so library with RTLD_GLOBAL scope
    otherwise Perl modules, such as DBI, will not be able to resolve
    missing symbols. See ELF specifications for symbol resolution.
    It is loaded already, so ask for its name: there can be many versions.
  */
  if (!dladdr((void *) perl_alloc, &info) ||
      !dlopen(info.dli_fname, RTLD_NOW | RTLD_GLOBAL))
  {
    my_printf_error(ER_CANT_INITIALIZE_UDF,
                    "Perl: failed to make Perl symbols global",
                    MYF(ME_WARNING));
  }

  perl_udf_sys_init();

  Enter_perl enter(&init_thread);
  if (!(init_thread.interp= perl_udf_startup()))
  {
    my_printf_error(ER_CANT_INITIALIZE_UDF,
                    "Perl: failed to initialize Perl interpreter", MYF(0));
    return -1;
  }

  dTHXa(init_thread.interp);
  if (perl_thread_init(&init_thread))
  {
    my_printf_error(ER_CANT_INITIALIZE_UDF, "Perl: %s", MYF(0),
                    SvPV_nolen(ERRSV));
    perl_udf_shutdown(init_thread.interp);
    init_thread.interp= NULL;
    return -1;
  }

  snprintf(perl_version, sizeof(perl_version), "%s",
           SvPV_nolen(eval_pv("sprintf \"%vd\", $^V", FALSE)));
  return 0;
}


static int perl_thread_init(st_perl_thread *thread)
{
  char buffer[1024], *paths, *path, *saveptr;
  int error= -1;
  dTHXa(thread->interp);

  /* strtok_r() writes into the string, and other sessions read the variable */
  if (!(paths= strdup(perl_module_path)))
    return error;

  if (!SvOK(eval_pv("require DynaLoader", FALSE)))
    goto err;

  for (path= strtok_r(paths, ";:", &saveptr);
       path;
       path= strtok_r(NULL, ";:", &saveptr))
    av_push(get_av("INC", GV_ADD), newSVpv(path, 0));

  snprintf(buffer, sizeof(buffer), "require %s", perl_udf_module);
  if (!SvOK(eval_pv(buffer, FALSE)))
    goto err;
  
  snprintf(buffer, sizeof(buffer), "\\&%s::%s",
           perl_udf_module, find_routine_name);
  if (!SvOK(thread->find_routine= SvREFCNT_inc(eval_pv(buffer, FALSE))))
    goto err;

  snprintf(buffer, sizeof(buffer), "\\&%s::%s",
           perl_udf_module, exec_routine_name);
  if (!SvOK(thread->exec_routine= SvREFCNT_inc(eval_pv(buffer, FALSE))))
    goto err;

  {
    dMY_CXT;
    MY_CXT.thread= thread;
  }
  error= 0;

err:
  free(paths);
  return error;
}


static struct st_mysql_psmlanguage perl_udf_descriptor=
{
  MariaDB_PSM_INTERFACE_VERSION,
  perl_udf_find,
  perl_udf_release,
  perl_udf_execute,
  perl_udf_close_session
};


static struct st_mysql_show_var perl_udf_status[]=
{
  {"perl_version", (char*) perl_version, SHOW_CHAR},
  {0,0,SHOW_UNDEF}
};


static MYSQL_SYSVAR_STR(module_path, perl_module_path,
  PLUGIN_VAR_READONLY, "Additional module paths for Perl UDF modules",
  NULL, NULL, DEFAULT_MODULE_PATH);


static MYSQL_SYSVAR_STR(udf_module, perl_udf_module,
  PLUGIN_VAR_READONLY, "Perl module for the Perl UDF support routines",
  NULL, NULL, "MySQLUDF");

static MYSQL_SYSVAR_STR(udf_find_routine, find_routine_name,
  PLUGIN_VAR_READONLY, "Perl UDF support routine",
  NULL, NULL, "find_udf_routine");


static MYSQL_SYSVAR_STR(udf_exec_routine, exec_routine_name,
  PLUGIN_VAR_READONLY, "Perl UDF support routine",
  NULL, NULL, "exec_udf_routine");


static struct st_mysql_sys_var *perl_udf_variables[]=
{
  MYSQL_SYSVAR(thread),
  MYSQL_SYSVAR(udf_find_routine),
  MYSQL_SYSVAR(udf_exec_routine),
  MYSQL_SYSVAR(module_path),
  MYSQL_SYSVAR(udf_module),
  NULL
};


maria_declare_plugin(perl_udf)
{
  MariaDB_PSM_PLUGIN,
  &perl_udf_descriptor,
  "Perl",
  "Antony T Curtis",
  "Perl External Language",
  PLUGIN_LICENSE_GPL,
  perl_udf_init,
  NULL,
  0x0001,
  perl_udf_status,
  perl_udf_variables,
  "0.1",
  MariaDB_PLUGIN_MATURITY_EXPERIMENTAL
}
maria_declare_plugin_end;


MODULE = MySQLUDF	PACKAGE = MySQLUDF

PROTOTYPES: DISABLE

int
MySQLCallback::get_arg_count( )

int
MySQLCallback::is_function( )
    CODE:
	RETVAL= THIS->has_result();
    OUTPUT:
	RETVAL

int 
MySQLCallback::store_null( int idx )
    C_ARGS: aTHX_ idx

int
MySQLCallback::store_string( int idx, SV *str )
    C_ARGS: aTHX_ idx, str

int
MySQLCallback::store_double( int idx, double value )
    C_ARGS: aTHX_ idx, value

int
MySQLCallback::store_integer( int idx, long long value )
    C_ARGS: aTHX_ idx, value

int
MySQLCallback::val_null( int idx )
    C_ARGS: aTHX_ idx

SV *
MySQLCallback::val_string( int idx )
    C_ARGS: aTHX_ idx

long long
MySQLCallback::val_integer( int idx )

double
MySQLCallback::val_double( int idx )

int
MySQLCallback::row_field( const char *title, int type, int size=0, int precision=0 )
    C_ARGS: aTHX_ title, type, size, precision

int
MySQLCallback::row_prepare()
    C_ARGS: aTHX

int
MySQLCallback::row_send()
    C_ARGS: aTHX

int
MySQLCallback::row_send_eof()
    C_ARGS: aTHX

BOOT:
  {
    MY_CXT_INIT;
    MY_CXT.thread= NULL;
  }
