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

#include "EXTERN.h"
#include "perl.h"
#include "XSUB.h"
#include "perl_init.h"

#undef my_vsnprintf
#undef my_snprintf
#undef my_atof
#undef my_stat
#undef U_32

#include <my_global.h>
#include <my_sys.h>
#include <my_pthread.h>
#include <m_ctype.h>
#include <m_string.h>
#include <hash.h>
#include <mysql.h>
#include <mysql/plugin_psm.h>
#include <mysqld_error.h>

#undef SvPV
#define SvPV(X,Y) SvPVutf8(X,Y)

EXTERN_C
CHARSET_INFO *system_charset_info;

extern void sql_print_error(const char *format, ...) ATTRIBUTE_FORMAT(printf, 1, 2);
extern void sql_print_warning(const char *format, ...) ATTRIBUTE_FORMAT(printf, 1, 2);
extern void sql_print_information(const char *format, ...)
  ATTRIBUTE_FORMAT(printf, 1, 2);

EXTERN_C
uint32 copy_and_convert(char *to, uint32 to_length, CHARSET_INFO *to_cs,
                        const char *from, uint32 from_length,
                        CHARSET_INFO *from_cs, uint *errors);

EXTERN_C
MYSQL_THD thd_current(void);


struct st_perl_thread
{
  int use_count;
  MYSQL_THD thd;
  PerlInterpreter *interp;
  SV *find_routine;
  SV *exec_routine;
};

struct st_mysql_psmroutine
{
  SV *routine, *global_routine;
  st_perl_thread *thread;
  int name_length;
  char name[1];
};


class MySQLCallback :public st_mysql_psmcontext
{
public:
  int get_arg_count() const
  {
    return arg_count;
  }
  
  int get_phase() const
  {
    return psm_phase;
  }
  
  int store_double(int idx, double value)
  {
    return st_mysql_psmcontext::store_double(idx, value, 53);
  }
  
  int store_integer(int idx, long long value)
  {
    return st_mysql_psmcontext::store_integer(idx, value, 0);
  }
};


static MYSQL_THDVAR_OPAQUE(thread, struct st_perl_thread);

static st_perl_thread init_thread;
static pthread_mutex_t LOCK_perl;
static void *libperl_dlhandle= 0;

static char *perl_module_path;
static char *perl_udf_module;
static char *find_routine_name;
static char *exec_routine_name;
static char perl_version[64];

static int perl_thread_init(st_perl_thread *thread);


static st_perl_thread* acquire_perl(MYSQL_THD thd)
{
  st_perl_thread *thread;
  
  if (!(thread= THDVAR(thd, thread)))
  {
    if (!(thread= (st_perl_thread *)
	          my_malloc(sizeof(st_perl_thread), MYF(MY_WME))))
      return 0;

    if (!(thread->interp= perl_alloc()))
    {
      my_free(thread);
      return 0;
    }

    dTHXa(thread->interp);
    PERL_SET_CONTEXT(aTHX);
    perl_construct(thread->interp);

    PL_perl_destruct_level= 2;

    pthread_mutex_lock(&LOCK_perl);
    perl_udf_startup(thread->interp);
    pthread_mutex_unlock(&LOCK_perl);

    if (perl_thread_init(thread))
    {
      perl_destruct(thread->interp);
      perl_free(thread->interp);
      my_free((void*)thread);
      return 0;
    }

    thread->use_count= 1;
    
    thread->thd= thd;
    THDVAR(thd, thread)= thread;
  }
  else
    thread->use_count++;
  
  return thread;
}


static void release_perl(st_perl_thread *thread)
{
  if (!(--thread->use_count))
  {
    dTHXa(thread->interp);
    PERL_SET_CONTEXT(aTHX);
    PL_perl_destruct_level= 1;
    perl_destruct(thread->interp);
    perl_free(thread->interp);
    THDVAR(thread->thd, thread)= 0;
    my_free((void*)thread);
  }
}


static int udf_report_error(const char *errmsg)
{
  sql_print_error("PERL: %s", errmsg);
  my_message(ER_ERROR_WHEN_EXECUTING_COMMAND, errmsg, MYF(0));  
  return 0;
}

static int udf_find_routine(st_perl_thread *thread,
                            MYSQL_PSM_ROUTINE handle,
                            const char *name, int name_length,
                            bool report_error=0)
{
  const char *errmsg= NULL;
  int count, error= 0;
  dTHXa(thread->interp);

  PERL_SET_CONTEXT(aTHX);
  dSP;

  ENTER;SAVETMPS;
  PUSHMARK(SP);

  XPUSHs(sv_2mortal(newSVpv(name, name_length)));
  handle->routine= Nullsv;

  PUTBACK;
  count= call_sv(thread->find_routine, G_EVAL | G_SCALAR);
  SPAGAIN;

  if (count == 1)
  {
    handle->routine= SvREFCNT_inc(POPs);
  }

  PUTBACK;
  FREETMPS;LEAVE;

  if (SvTRUE(ERRSV))
    errmsg= SvPVX(ERRSV);

  if (errmsg || !SvOK(handle->routine) || count != 1)
  {
    if (report_error)
    {
      if (errmsg)
        udf_report_error(errmsg);
      else
      {
	    char ebuff[MYSQL_ERRMSG_SIZE + 20];
        my_snprintf(ebuff, sizeof(ebuff), "Cannot find routine '%*s'", 
                    name_length, name);
        udf_report_error(ebuff);
      }
    }
    if (handle->routine != Nullsv)
    {
      SvREFCNT_dec(handle->routine);
      handle->routine= Nullsv;
    }
    error= ESRCH;
  }
  else
    handle->thread= thread;

  return error;
}


static int perl_udf_find(MYSQL_THD thd, MYSQL_PSM_ROUTINE *phandle,
                         const char *name, int name_length)
{
  st_perl_thread *thread= THDVAR(thd, thread);
  int alloc_size= sizeof(**phandle) + name_length;
  int error= 0;
  
  if (!(*phandle= (MYSQL_PSM_ROUTINE) my_malloc(alloc_size, MYF(MY_WME))))
    return ENOMEM;

  memcpy((*phandle)->name, name, name_length);
  (*phandle)->name[name_length]= '\0';
  (*phandle)->name_length= name_length;
  (*phandle)->global_routine= 0;

  if (!thread)
  {
    pthread_mutex_lock(&LOCK_perl);
    thread= &init_thread;
  }
  
  if (!(error= udf_find_routine(thread, *phandle, name, name_length)))
  {
    if (thread == &init_thread)
    {
      (*phandle)->global_routine= (*phandle)->routine;
    }
    else
     thread->use_count++;
  }
  
  if (thread == &init_thread)
    pthread_mutex_unlock(&LOCK_perl);

  if (error)
  {
    my_free((void*) *phandle);
    *phandle= NULL;
  }

  return error;
}


static int perl_udf_release(MYSQL_THD thd, MYSQL_PSM_ROUTINE handle)
{
  if (handle->thread != &init_thread)
  {
    dTHXa(handle->thread->interp);
    PERL_SET_CONTEXT(aTHX);
    SvREFCNT_dec(handle->routine);
    release_perl(handle->thread);
  }

  if (handle->global_routine)
  {
    pthread_mutex_lock(&LOCK_perl);
    dTHXa(init_thread.interp);
    PERL_SET_CONTEXT(aTHX);
    SvREFCNT_dec(handle->global_routine);
    pthread_mutex_unlock(&LOCK_perl);
  }
  
  my_free((void*) handle);
  return 0;
}


static int perl_udf_execute(MYSQL_PSM_ROUTINE handle,
                            MYSQL_PSM_CONTEXT context)
{
  int error= 0;
  st_perl_thread *thread= acquire_perl(context->thd);

  if (!(thread= acquire_perl(context->thd)))
    return ENOMEM;

  if (handle->thread != thread &&
      (error= udf_find_routine(thread, handle,
                               handle->name, handle->name_length, TRUE)))
    goto err;

  DBUG_ASSERT(handle->thread == thread);

  {
    const char *errmsg= NULL;
    SV *sv_context, *result= Nullsv;
    int count;

    dTHXa(thread->interp);
    PERL_SET_CONTEXT(aTHX);

    dSP;

    ENTER;SAVETMPS;
    PUSHMARK(sp);

    sv_context= sv_newmortal();
    sv_setref_pv(sv_context, "MySQLUDF", (void*) context);

    XPUSHs(sv_context);
    XPUSHs(SvREFCNT_inc(handle->routine));

    PUTBACK;
    count= call_sv(thread->exec_routine, G_EVAL | G_SCALAR);
    SPAGAIN;

    if (count == 1)
    {
      result= POPs;
    }
    
    PUTBACK;
    FREETMPS;LEAVE;
    
    if (SvTRUE(ERRSV))
      errmsg= SvPVX(ERRSV);

    if (errmsg/* || !SvOK(result) || count != 1*/)
    {
      if (errmsg)
        udf_report_error(errmsg);
      else
      {
        char ebuff[MYSQL_ERRMSG_SIZE + 20];
        my_snprintf(ebuff, sizeof(ebuff), "Failed to execute routine '%*s'", 
                    handle->name_length, handle->name);
        udf_report_error(ebuff);
      }
      error= EINVAL;
    }
  }
  
err:
  release_perl(thread);
  return error;  
}


static int perl_udf_fini(void *arg)
{
  if (perl_module_path && init_thread.interp)
  {
    dTHXa(init_thread.interp);
    PERL_SET_CONTEXT(aTHX);
    SvREFCNT_dec(init_thread.find_routine);
    SvREFCNT_dec(init_thread.exec_routine);
    perl_udf_shutdown(init_thread.interp);
    pthread_mutex_destroy(&LOCK_perl);
    init_thread.interp= 0;
  }

  if (libperl_dlhandle)
  {
    dlclose(libperl_dlhandle);
    libperl_dlhandle= 0;
  }

  return 0;
}


static int perl_udf_init(void *arg)
{
  int error= -1;

  if (!perl_module_path)
  {
    sql_print_error("PERL: module-path has not been configured");
    return error;
  };

#if defined( MYSQL_DYNAMIC_PLUGIN ) && defined( __ELF__ )
  /*
    We need to load the libperl.so library with RTLD_GLOBAL scope
    otherwise Perl modules, such as DBI, will not be able to resolve
    missing symbols. See ELF specifications for symbol resolution.
  */
  if (!(libperl_dlhandle= dlopen("libperl.so", RTLD_NOW | RTLD_GLOBAL)))
  {
    sql_print_warning("PERL: failed to make Perl symbols global");
  }
#endif

  if (!(init_thread.interp= perl_udf_startup(0)))
  {
    sql_print_error("PERL: failed to initialize Perl interpreter");
    return error;
  }

  pthread_mutex_init(&LOCK_perl, NULL);
  
  if (!(error= perl_thread_init(&init_thread)))
  {
    SV *sv;
    dTHXa(init_thread.interp);
    error= -1;

    if (SvOK(sv= eval_pv("sprintf \"%vd\", $^V", FALSE)))
    {
      strxnmov(perl_version, sizeof(perl_version), SvPV_nolen(sv), NullS);
      error= 0;
      SvREFCNT_dec(sv);
    }
  }

  if (error)
  {
    dTHXa(init_thread.interp);
    sql_print_error("PERL: %s", SvPVX(ERRSV));
    perl_udf_fini(NULL);
  }
  return error;
}


static int perl_thread_init(st_perl_thread *thread)
{
  char buffer[1024], *path, *saveptr;
  int error= -1;
  dTHXa(thread->interp);
  DBUG_ENTER("perl_thread_init");

  if (!SvOK(eval_pv("require DynaLoader", FALSE)))
    goto err;

  for (path= perl_module_path;
       (path= strtok_r(path, ";:", &saveptr));
       path= NULL)
  {
    SV *pathsv= get_sv("path", TRUE);
    sv_setpv(pathsv, path);
    if (!SvOK(eval_pv("push @INC, $path", FALSE)))
      goto err;
    sv_setpvn(pathsv, NULL, 0);
  }

  strxnmov(buffer, sizeof(buffer), "require ", perl_udf_module, NullS);
  if (!SvOK(eval_pv(buffer, FALSE)))
    goto err;
  
  strxnmov(buffer, sizeof(buffer),
           "\\&", perl_udf_module, "::", find_routine_name, NullS);  
  if (!SvOK(thread->find_routine= SvREFCNT_inc(eval_pv(buffer, FALSE))))
    goto err;

  strxnmov(buffer, sizeof(buffer),
           "\\&", perl_udf_module, "::", exec_routine_name, NullS);  
  if (!SvOK(thread->exec_routine= SvREFCNT_inc(eval_pv(buffer, FALSE))))
    goto err;

  error= 0;

err:
  DBUG_RETURN(error);
}


static struct st_mysql_psmlanguage perl_udf_descriptor=
{
  MYSQL_PSM_LANGUAGE_INTERFACE_VERSION,
  perl_udf_find,
  perl_udf_release,
  perl_udf_execute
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


mysql_declare_plugin(perl_udf)
{
  MYSQL_PSMLANGUAGE_PLUGIN,
  &perl_udf_descriptor,
  "Perl",
  "Antony T Curtis",
  "Perl External Language",
  PLUGIN_LICENSE_GPL,
  perl_udf_init,
  perl_udf_fini,
  0x0001,
  perl_udf_status,
  perl_udf_variables,
  NULL,
  0
}
mysql_declare_plugin_end;


MODULE = MySQLUDF	PACKAGE = MySQLUDF

int
MySQLCallback::get_arg_count( )

int
MySQLCallback::get_phase( )

int 
MySQLCallback::store_null( int idx )

int
MySQLCallback::store_string( int idx, const char *str, int length(str) )
    CODE:
	CHARSET_INFO *cs= &my_charset_latin1_bin;
        int &length= XSauto_length_of_str;
	if (SvUTF8( ST(2) ))
	    cs= &my_charset_utf8_general_ci;
	RETVAL= THIS->store_string(idx, str, length, cs);
        XSprePUSH; PUSHTARG;

int
MySQLCallback::store_double( int idx, double value )

int
MySQLCallback::store_integer( int idx, long long value )

bool
MySQLCallback::val_null( int idx )

const char *
MySQLCallback::val_string( int idx, int length=-1 )
    CODE:
	char *ptr;
	CHARSET_INFO *cs= &my_charset_latin1_bin;
	int max_length= length, type, alloced_length;

	THIS->field_ptr(idx, &type, (void**) &ptr, &length);

	if (max_length > 0)
	    length= min(length, max_length);
	if ((length= (length + 63) & ~63) < 256)
        {
            ptr= (char*) my_alloca(alloced_length= length);
	    RETVAL= THIS->val_string(idx, ptr, &length, &cs);
	    if (cs->mbmaxlen > 1)
	    {
		CHARSET_INFO *tgt_cs= &my_charset_utf8_general_ci;
		uint dummy, tgt_len, src_len, add_len;
		char *tgt_str;

		src_len= max_length <= 0 ? length
					 : min(length, max_length);
		add_len= src_len / cs->mbminlen * tgt_cs->mbmaxlen;
		tgt_str= (char*) my_alloca(add_len+1);
		tgt_len= copy_and_convert(tgt_str, add_len, tgt_cs,
					  RETVAL, src_len, cs, &dummy);
		sv_setpvn(TARG, tgt_str, tgt_len);
		SvUTF8_on(TARG);
		my_afree((void*) tgt_str);
	    }
	    else
	    {
		int src_len= max_length <= 0 ? length
					     : min(length, max_length);
		sv_setpvn(TARG, RETVAL, src_len);
		SvUTF8_off(TARG);
	    }
	    XSprePUSH; PUSHTARG;
            my_afree(ptr);
        }
        else
        {
            ptr= (char*) my_malloc(alloced_length= length, MYF(0));
	    RETVAL= THIS->val_string(idx, ptr, &length, &cs);
	    if (cs->mbmaxlen > 1)
	    {
		CHARSET_INFO *tgt_cs= &my_charset_utf8_general_ci;
		uint dummy, tgt_len, src_len, add_len;
		char *tgt_str;

		src_len= max_length <= 0 ? length
					 : min(length, max_length);
		add_len= src_len / cs->mbminlen * tgt_cs->mbmaxlen;
		tgt_str= (char*) my_malloc(add_len+1, MYF(0));
		tgt_len= copy_and_convert(tgt_str, add_len, tgt_cs,
					  RETVAL, src_len, cs, &dummy);
		sv_setpvn(TARG, tgt_str, tgt_len);
		SvUTF8_on(TARG);
		my_free(tgt_str);
	    }
	    else
	    {
		int src_len= max_length <= 0 ? length
					     : min(length, max_length);
		sv_setpvn(TARG, RETVAL, src_len);
		SvUTF8_off(TARG);
	    }
	    XSprePUSH; PUSHTARG;
            my_free(ptr);
        }

long long
MySQLCallback::val_integer( int idx )

double
MySQLCallback::val_double( int idx )

int
MySQLCallback::row_field( const char *title, int type, int size=0, int precision=0 )

int
MySQLCallback::row_prepare()

int
MySQLCallback::row_send()

int
MySQLCallback::row_send_eof()

BOOT:
  do {} while (0);
