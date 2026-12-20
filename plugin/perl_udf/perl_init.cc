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

#include <signal.h>

/*
  These methods are here so that the MySQL SAFE_MUTEX macros do 
  not interfere with the Perl initialization/termination macros
*/

void perl_udf_shutdown(PerlInterpreter *interp)
{
  int ret;
  pid_t pid= getpid();
  dTHXa(interp);
  dJMPENV;

  PL_perl_destruct_level= 1;
  /* A destructor can call exit(). Rather lose some memory then. */
  JMPENV_PUSH(ret);
  if (!ret)
    perl_destruct(interp);
  JMPENV_POP;
  /* A child process of a destructor must not go on as a copy of the server */
  if (getpid() != pid)
    _exit(0);
  /*
    Perl frees nothing while a thread of the routine is running. It has one
    flag for the whole process to remember that, which would stop the cleanup
    of all other interpreters too.
  */
  if (!ret && !PL_defstash)
  {
    PL_veto_cleanup= FALSE;
    perl_free(interp);
  }
}


/*
  Once in the life of the server, also if the plugin is installed again. So
  there is no PERL_SYS_TERM().
*/

void perl_udf_sys_init()
{
  int argc= 0;
  char *args[]= { NULL }, **argv= args, **env= NULL;
  struct sigaction sigfpe;

  /* Perl ignores SIGFPE, but the server has its own handler */
  sigaction(SIGFPE, NULL, &sigfpe);
  PERL_SYS_INIT3(&argc, &argv, &env);
  sigaction(SIGFPE, &sigfpe, NULL);
}

/*
  Returns with the new interpreter as the context of the thread, or NULL.
*/

PerlInterpreter *perl_udf_startup()
{
  int argc= 3;
  char *embedding[]= { (char*)"", (char*)"-le", (char*)"0", NULL };
  PerlInterpreter *interp= perl_alloc();

  if (!interp)
    return NULL;

  dTHXa(interp);
  PERL_SET_CONTEXT(aTHX);
  perl_construct(interp);

  PL_perl_destruct_level= 1;
  PL_origalen= 1;       /* an assignment to $0 must not write into embedding */

  if (perl_parse(interp, xs_init, argc, embedding, NULL) || perl_run(interp))
  {
    perl_udf_shutdown(interp);
    return NULL;
  }
  PL_exit_flags|= PERL_EXIT_DESTRUCT_END;

  return interp;
}
