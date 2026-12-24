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

enum enum_leaving
{
  NOT_LEAVING,
  LEAVING,                      /* only destructors can run */
  LEAVING_AT_ONCE               /* one of them was stopped */
};

struct st_perl_thread
{
  MYSQL_THD thd;
  PerlInterpreter *interp;
  locale_t locale;              /* Perl changes the locale of the thread */
  SV *find_routine;
  SV *exec_routine;
  MYSQL_PSM_CONTEXT context;    /* of the call which is running, or NULL */
  bool failed;                  /* a callback did, the session has its error */
  bool guarded;                 /* inside of run_guarded() */
  enum_leaving leaving;         /* exit() of a routine inside of another one */
  unsigned int depth;           /* of run_guarded() */
  locale_t server_locale;
  bool killed;
  bool too_deep;                /* this was reported for the running routine */
  bool spoiled;                 /* a module can be half loaded */
  unsigned int routines;        /* found and not yet released */
  unsigned int operations;
  time_t deadline;              /* of a cleanup, else 0 */
  char error[MYSQL_ERRMSG_SIZE];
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
    thread->server_locale= m_locale;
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
  int store_unsigned(pTHX_ int idx, UV value)
  { return check(aTHX_ cb->store_integer(this, idx, (long long) value, 1)); }
  int val_null(pTHX_ int idx)
  {
    int res= cb->val_null(this, idx);
    check(aTHX_ res < 0);
    return res;
  }
  SV *val_string(pTHX_ int idx);
  long long val_integer(int idx) { return cb->val_integer(this, idx); }
  /* The same 64 bits, for an UNSIGNED type */
  UV val_unsigned(int idx) { return (UV) cb->val_integer(this, idx); }
  double val_double(int idx) { return cb->val_double(this, idx); }
  int row_field(pTHX_ const char *title, int type, int size, int precision)
  { return check(aTHX_ cb->row_field(this, title, type, size, precision)); }
  int row_prepare(pTHX) { return check(aTHX_ cb->row_prepare(this)); }
  int row_send(pTHX) { return check(aTHX_ cb->row_send(this)); }
  int row_send_eof(pTHX) { return check(aTHX_ cb->row_send_eof(this)); }
};


/*
  What is left of the stack of this thread. A thread of the server has much
  less than a program, and Perl does not look: destructors, overloaded
  operators and the like can nest without a limit.
*/

#define STACK_MARGIN (64 * 1024)

static bool stack_is_low()
{
#ifdef __linux__
  static __thread char *stack_end;
  if (!stack_end)
  {
    pthread_attr_t attr;
    void *start;
    size_t size;
    if (pthread_getattr_np(pthread_self(), &attr))
      return false;
    if (!pthread_attr_getstack(&attr, &start, &size))
      stack_end= (char *) start;
    pthread_attr_destroy(&attr);
  }
  return (char *) __builtin_frame_address(0) < stack_end + STACK_MARGIN;
#else
  return false;
#endif
}


static time_t seconds_now()
{
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return now.tv_sec;
}


/*
  End the running routine like exit() does, because a routine can catch die().

  But exit() leaves all of Perl at once. If the routine was called by SQL of
  another one, there are the server and the driver in between, which must
  return. So this one only dies, and each time that something catches it, the
  loop over the operations dies again.
*/

static bool in_destructor(pTHX)
{
  for (PERL_SI *si= PL_curstackinfo; si && si->si_type != PERLSI_UNKNOWN;
       si= si->si_prev)
  {
    if (si->si_type == PERLSI_DESTROY)
      return true;
  }
  return false;
}

static void leave_routine(pTHX_ st_perl_thread *thread)
{
  if (thread->depth <= 1)
    my_exit(1);
  thread->leaving= thread->leaving ? LEAVING_AT_ONCE : LEAVING;
  /* No warning if this is in a destructor */
  PL_curcop= &PL_compiling;
  croak("The routine has ended");
}


/*
  Perl's loop over the operations, with a look now and then if the session was
  killed. The loops can be nested, and the inner ones very short.
*/

#define OPERATIONS_PER_CHECK 1024

static int run_operations(pTHX)
{
  dMY_CXT;
  st_perl_thread *thread= MY_CXT.thread;
  OP *op= PL_op;

  /* A thread which the routine has started, see CLONE below */
  if (!thread || thread->interp != aTHX)
    return Perl_runops_standard(aTHX);

  if (thread->leaving == LEAVING_AT_ONCE ||
      (thread->leaving && !in_destructor(aTHX)))
  {
    PL_curcop= &PL_compiling;
    croak("The routine has ended");
  }

  if (thread->guarded && stack_is_low())
  {
    /* Perl warns if this is in a destructor. Not for each object of a list. */
    if (thread->too_deep)
      PL_curcop= &PL_compiling;
    thread->too_deep= true;
    croak("The recursion is too deep for the stack of the server");
  }

  while ((PL_op= op= op->op_ppaddr(aTHX)))
  {
    if (!(++thread->operations % OPERATIONS_PER_CHECK) && thread->guarded)
    {
      if (thread->deadline)
      {
        if (seconds_now() > thread->deadline)
          leave_routine(aTHX_ thread);
      }
      else if (thd_kill_level(thread->thd) != THD_IS_NOT_KILLED)
      {
        thread->killed= true;
        leave_routine(aTHX_ thread);
      }
    }
  }
  PERL_ASYNC_CHECK();
  TAINT_NOT;
  return 0;
}


/* The operation exit, for all interpreters */

static Perl_ppaddr_t perl_exit_operation;

static OP *exit_operation(pTHX)
{
  /* Only the interpreter of a session has this loop, see perl_thread_init() */
  if (PL_runops == run_operations)
  {
    dMY_CXT;
    st_perl_thread *thread= MY_CXT.thread;
    if (thread && thread->interp == aTHX && thread->depth > 1)
      leave_routine(aTHX_ thread);
  }
  return perl_exit_operation(aTHX);
}


/*
  Perl does not count what is on its stacks, and the function which has sent
  the SQL has its arguments there: the handles of DBI. An inner routine can
  drop the last reference to one, so keep them until the outer one goes on.
*/

static void keep_arguments(pTHX)
{
  SV **top= PL_stack_sp;
  for (PERL_SI *si= PL_curstackinfo; si; si= si->si_prev)
  {
    for (SV **sv= AvARRAY(si->si_stack) + 1; sv <= top; sv++)
    {
      if (*sv && SvROK(*sv))
        sv_2mortal(SvREFCNT_inc(SvRV(*sv)));
    }
    if (si->si_type == PERLSI_UNKNOWN || !si->si_prev)
      break;
    top= AvARRAY(si->si_prev->si_stack) + AvFILLp(si->si_prev->si_stack);
  }
}


/*
  Everything which can run the code of a routine must be in here, also when a
  value is freed, because that can call a destructor. Then exit() ends the
  routine and not the server. Returns non-zero after that, and Perl has left
  all its scopes already.

  A cleanup also runs in a session which was killed, so it has a time limit
  instead.

  This can be nested. Then the inner routine has a Perl stack of its own.
*/

#define CLEANUP_SECONDS 5

template <typename Code>
static int run_guarded(pTHX_ st_perl_thread *thread, bool cleanup, Code code)
{
  pid_t pid= getpid();
  bool outer_guarded= thread->guarded;
  enum_leaving outer_leaving= thread->leaving;
  bool nested= thread->depth > 0;
  time_t outer_deadline= thread->deadline;
  COP *outer_cop= PL_curcop;
  int ret;
  dJMPENV;
  dSP;

  if (nested)
  {
    keep_arguments(aTHX);
    PUSHSTACKi(PERLSI_UNKNOWN);
  }
  thread->depth++;
  thread->leaving= NOT_LEAVING;
  thread->guarded= true;
  thread->deadline= cleanup ? seconds_now() + CLEANUP_SECONDS : 0;
  JMPENV_PUSH(ret);
  if (!ret)
    code();
  JMPENV_POP;
  if (thread->leaving)
    ret= 1;
  thread->leaving= outer_leaving;
  thread->depth--;
  if (nested)
  {
    SPAGAIN;
    POPSTACK;
    PL_curcop= outer_cop;
  }
  thread->guarded= outer_guarded;
  thread->deadline= outer_deadline;

  /* A child process must not go on as a copy of the server */
  if (getpid() != pid)
    _exit(ret ? STATUS_EXIT : 0);
  return ret;
}


/* Keep the text of $@. It can be an object, which makes its text with Perl */

static void save_error(pTHX_ st_perl_thread *thread)
{
  SV *error= sv_2mortal(newSVsv(ERRSV));
  const char *text;
  STRLEN length;

  if (SvROK(error))
  {
    dSP;
    PUSHMARK(SP);
    XPUSHs(error);
    PUTBACK;
    call_pv("MySQLUDF::error_text", G_SCALAR | G_EVAL);
    SPAGAIN;
    error= POPs;
    PUTBACK;
    if (SvROK(error))
      return;
  }
  text= SvPVutf8(error, length);
  if (length >= sizeof(thread->error))
  {
    length= sizeof(thread->error) - 1;
    while (length && UTF8_IS_CONTINUATION(text[length]))
      length--;
  }
  memcpy(thread->error, text, length);
  thread->error[length]= 0;
}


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


/* Report the saved error, unless the session has one already */

static void report_perl_error(st_perl_thread *thread, int exited= 0)
{
  /* The server reports a KILL itself */
  if (thread->failed || thread->killed ||
      thd_kill_level(thread->thd) != THD_IS_NOT_KILLED)
    return;
  if (exited)
    report_error("the routine has called exit");
  else
    report_error(thread->error[0] ? thread->error : "unknown error");
}


/* What the outer routine has noted is put back after the inner one */

class Keep_notes
{
  st_perl_thread *m_thread;
  bool m_failed, m_killed, m_too_deep;
public:
  Keep_notes(st_perl_thread *thread)
   :m_thread(thread), m_failed(thread->failed), m_killed(thread->killed),
    m_too_deep(thread->too_deep)
  { }
  ~Keep_notes()
  {
    m_thread->failed= m_failed;
    m_thread->killed= m_killed;
    m_thread->too_deep= m_too_deep;
  }
};


static void forget_error(st_perl_thread *thread)
{
  thread->failed= thread->killed= thread->too_deep= false;
  thread->error[0]= 0;
}


static void stop_perl(st_perl_thread *thread)
{
  if (thread->interp)
  {
    Enter_perl enter(thread);
    thread->guarded= true;
    thread->deadline= seconds_now() + CLEANUP_SECONDS;
    perl_udf_shutdown(thread->interp);
    thread->interp= NULL;
  }
  /* This one has belonged to the interpreter */
  thread->locale= 0;
  thread->guarded= thread->spoiled= false;
  thread->deadline= 0;
}


static bool start_perl(st_perl_thread *thread)
{
  forget_error(thread);
  {
    Enter_perl enter(thread);
    if (!(thread->interp= perl_udf_startup()))
      report_error("failed to initialize Perl interpreter");
    else if (perl_thread_init(thread))
    {
      dTHXa(thread->interp);
      save_error(aTHX_ thread);
      report_perl_error(thread);
    }
    else
      return false;
  }
  stop_perl(thread);
  return true;
}


/*
  When exit() or a KILL ends a routine while a module is loaded, Perl takes
  the module for loaded, but the rest of it has never run. So the session gets
  a new interpreter, as soon as nothing of the old one is in use.
*/

static bool perl_is_spoiled(st_perl_thread *thread)
{
  if (thread->spoiled)
    report_error("a module was not loaded completely, "
                 "Perl starts again with the next statement");
  return thread->spoiled;
}


static st_perl_thread* acquire_perl(MYSQL_THD thd)
{
  st_perl_thread *thread= THDVAR(thd, thread);

  if (!thread)
  {
    if (!(thread= (st_perl_thread *) calloc(1, sizeof(st_perl_thread))))
    {
      report_error("out of memory");
      return 0;
    }
    thread->thd= thd;
    THDVAR(thd, thread)= thread;
  }

  /* A module which is being loaded has no routine yet, but a depth */
  if (thread->spoiled && !thread->routines && !thread->context &&
      !thread->depth)
    stop_perl(thread);
  if (perl_is_spoiled(thread) || (!thread->interp && start_perl(thread)))
    return 0;
  return thread;
}


static void perl_udf_close_session(MYSQL_THD thd)
{
  st_perl_thread *thread= THDVAR(thd, thread);
  if (thread)
  {
    THDVAR(thd, thread)= 0;
    stop_perl(thread);
    free(thread);
  }
}


/*
  The routine of a handle: [code, prototype, [type, ...], type of the
  result or undef], from the [code, prototype] which MySQLUDF.pm gives.
  That one can be shared by routines with other parameters, so the handle
  has its own. The types are the type texts find() and compile() get.
*/
static SV *routine_with_types(pTHX_ SV *routine,
                              const struct st_mysql_psm_param *params,
                              int param_count)
{
  AV *from= (AV *) SvRV(routine), *to= newAV(), *types= newAV();
  SV *result= &PL_sv_undef;
  SV **elem;

  for (int i= 0; i < 2; i++)
    av_push(to, (elem= av_fetch(from, i, 0)) ? newSVsv(*elem) : newSV(0));
  for (int i= 0; i < param_count; i++)
  {
    SV *type= newSVpvn_flags(params[i].type, params[i].type_length, SVf_UTF8);
    if (params[i].mode == MYSQL_PSM_PARAM_RETURN)
      result= type;
    else
      av_push(types, type);
  }
  av_push(to, newRV_noinc((SV *) types));
  av_push(to, result == &PL_sv_undef ? newSV(0) : result);
  return newRV_noinc((SV *) to);
}


static int udf_find_routine(st_perl_thread *thread,
                            MYSQL_PSM_ROUTINE handle,
                            const char *name, size_t name_length,
                            const struct st_mysql_psm_param *params,
                            int param_count)
{
  int exited;
  dTHXa(thread->interp);
  Enter_perl enter(thread);

  handle->routine= Nullsv;
  exited= run_guarded(aTHX_ thread, false, [&]()
  {
    SV *result;
    dSP;

    ENTER;SAVETMPS;
    PUSHMARK(SP);
    XPUSHs(newSVpvn_flags(name, name_length, SVs_TEMP | SVf_UTF8));
    PUTBACK;

    call_sv(thread->find_routine, G_EVAL | G_SCALAR);

    SPAGAIN;
    result= POPs;
    PUTBACK;
    /* Not $@, because an error can be an object which says it is false */
    if (SvROK(result) && SvTYPE(SvRV(result)) == SVt_PVAV)
      handle->routine= routine_with_types(aTHX_ result, params, param_count);
    else if (!thread->leaving)
      save_error(aTHX_ thread);
    FREETMPS;LEAVE;
  });

  if (exited)
    thread->spoiled= true;
  if (!exited && handle->routine)
    return 0;
  report_perl_error(thread, exited);
  return ESRCH;
}


static int perl_udf_find(MYSQL_THD thd, MYSQL_PSM_ROUTINE *phandle,
                         const char *name, size_t name_length,
                         const struct st_mysql_psm_param *params,
                         int param_count,
                         const struct st_mysql_psm_using *libs __attribute__((unused)),
                         int lib_count __attribute__((unused)))
{
  st_perl_thread *thread= acquire_perl(thd);
  int error;

  if (!thread)
    return ENOMEM;

  Keep_notes notes(thread);
  forget_error(thread);
  if (!(*phandle= (MYSQL_PSM_ROUTINE) malloc(sizeof(**phandle) + name_length)))
  {
    report_error("out of memory");
    return ENOMEM;
  }

  memcpy((*phandle)->name, name, name_length);
  (*phandle)->name[name_length]= '\0';
  (*phandle)->name_length= name_length;

  if ((error= udf_find_routine(thread, *phandle, name, name_length, params,
                               param_count)))
  {
    free(*phandle);
    *phandle= NULL;
  }
  else
    thread->routines++;

  return error;
}


/*
  Code after AS: the body of an anonymous sub, which gets the arguments in @_
  as a routine of a module without a prototype does. As find_udf_routine()
  gives it, the routine is [code, prototype], with the types after them as
  for find(). It is compiled in package main, guarded as
  find() is, so a BEGIN block can not hurt the server either.
*/
static int perl_udf_compile(MYSQL_THD thd, MYSQL_PSM_ROUTINE *phandle,
                            const char *body, size_t body_length,
                            const struct st_mysql_psm_param *params,
                            int param_count,
                            const struct st_mysql_psm_using *libs __attribute__((unused)),
                            int lib_count __attribute__((unused)))
{
  static const char name[]= "AS";
  st_perl_thread *thread= acquire_perl(thd);
  int exited;

  if (!thread)
    return ENOMEM;

  Keep_notes notes(thread);
  forget_error(thread);
  if (!(*phandle= (MYSQL_PSM_ROUTINE) malloc(sizeof(**phandle) +
                                             sizeof(name))))
  {
    report_error("out of memory");
    return ENOMEM;
  }
  memcpy((*phandle)->name, name, sizeof(name));
  (*phandle)->name_length= sizeof(name) - 1;

  MYSQL_PSM_ROUTINE handle= *phandle;
  {
    dTHXa(thread->interp);
    Enter_perl enter(thread);

    handle->routine= Nullsv;
    exited= run_guarded(aTHX_ thread, false, [&]()
    {
      dSP;
      ENTER;SAVETMPS;
      SV *code= sv_2mortal(newSVpvs("package main; [sub {\n#line 1 \"AS\"\n"));
      sv_catpvn(code, body, body_length);
      sv_catpvs(code, "\n}, undef]");
      SvUTF8_on(code);
      eval_sv(code, G_SCALAR);
      SPAGAIN;
      SV *result= POPs;
      PUTBACK;
      if (SvROK(result) && SvTYPE(SvRV(result)) == SVt_PVAV)
        handle->routine= routine_with_types(aTHX_ result, params,
                                            param_count);
      else if (!thread->leaving)
        save_error(aTHX_ thread);
      FREETMPS;LEAVE;
    });
  }

  if (exited)
    thread->spoiled= true;
  if (!exited && handle->routine)
  {
    thread->routines++;
    return 0;
  }
  report_perl_error(thread, exited);
  free(handle);
  *phandle= NULL;
  return ESRCH;
}


static int perl_udf_release(MYSQL_THD thd, MYSQL_PSM_ROUTINE handle)
{
  st_perl_thread *thread= THDVAR(thd, thread);
  {
    Enter_perl enter(thread);
    dTHXa(thread->interp);
    run_guarded(aTHX_ thread, true, [&]() { SvREFCNT_dec(handle->routine); });
  }
  thread->routines--;
  free(handle);
  return 0;
}


static int perl_udf_execute(MYSQL_PSM_ROUTINE handle,
                            MYSQL_PSM_CONTEXT context)
{
  st_perl_thread *thread= THDVAR(context->thd, thread);
  MYSQL_PSM_CONTEXT outer_context= thread->context;
  bool done= false;
  int exited;

  if (perl_is_spoiled(thread))
    return EINVAL;

  Keep_notes notes(thread);
  dTHXa(thread->interp);
  Enter_perl enter(thread);
  const auto modules= HvUSEDKEYS(GvHVn(PL_incgv));

  thread->context= context;
  forget_error(thread);

  exited= run_guarded(aTHX_ thread, false, [&]()
  {
    SV *sv_context, *result;
    dSP;

    ENTER;SAVETMPS;
    PUSHMARK(SP);

    sv_context= sv_newmortal();
    sv_setref_iv(sv_context, "MySQLUDF", PTR2IV(context));

    XPUSHs(sv_context);
    XPUSHs(handle->routine);
    PUTBACK;

    call_sv(thread->exec_routine, G_EVAL | G_SCALAR);

    SPAGAIN;
    result= POPs;
    PUTBACK;
    /* It returns 1. Not $@, an error can be an object which says it is false */
    if (!(done= SvOK(result)) && !thread->leaving)
      save_error(aTHX_ thread);
    FREETMPS;LEAVE;
  });

  if (exited && HvUSEDKEYS(GvHVn(PL_incgv)) != modules)
    thread->spoiled= true;
  thread->context= outer_context;
  if (!exited && done)
    return 0;
  report_perl_error(thread, exited);
  return EINVAL;
}


/* The server can change or use the locale, and an inner routine frees it */

static void perl_udf_sql_hook(MYSQL_THD thd, enum enum_mysql_psm_sql_event event)
{
  st_perl_thread *thread= THDVAR(thd, thread);

  if (!thread || !thread->depth)
    return;
  switch (event) {
  case MYSQL_PSM_SQL_BEFORE:
    thread->locale= uselocale(thread->server_locale);
    break;
  case MYSQL_PSM_SQL_AFTER:
    uselocale(thread->locale);
    break;
  case MYSQL_PSM_SQL_IN_USE:
    {
      dTHXa(thread->interp);
      croak("A calling routine is using this connection");
    }
  }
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
  perl_exit_operation= PL_ppaddr[OP_EXIT];
  PL_ppaddr[OP_EXIT]= exit_operation;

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
  PL_runops= run_operations;
  error= 0;

err:
  free(paths);
  return error;
}


static struct st_mysql_psmlanguage perl_udf_descriptor=
{
  MariaDB_PSM_INTERFACE_VERSION,
  NULL,
  PSM_FLAGS_FENCE_SUPPORTED,
  perl_udf_find,
  perl_udf_compile,
  NULL,
  perl_udf_release,
  perl_udf_execute,
  perl_udf_close_session,
  perl_udf_sql_hook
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

#
# Perl calls this in the new interpreter when a routine starts a thread. The
# thread does not belong to the session and can live longer.
#
void
CLONE( ... )
    CODE:
	{
	  MY_CXT_CLONE;
	  PERL_UNUSED_VAR(items);
	  MY_CXT.thread= NULL;
	  PL_runops= Perl_runops_standard;
	  sv_setiv(get_sv("MySQLUDF::child_thread", GV_ADD), 1);
	}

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
MySQLCallback::store_unsigned( int idx, UV value )
    C_ARGS: aTHX_ idx, value

int
MySQLCallback::val_null( int idx )
    C_ARGS: aTHX_ idx

SV *
MySQLCallback::val_string( int idx )
    C_ARGS: aTHX_ idx

long long
MySQLCallback::val_integer( int idx )

UV
MySQLCallback::val_unsigned( int idx )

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
