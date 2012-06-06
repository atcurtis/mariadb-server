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

/*
  These methods are here so that the MySQL SAFE_MUTEX macros do 
  not interfere with the Perl initialization/termination macros
*/

void perl_udf_shutdown(PerlInterpreter *interp)
{
  pTHX;
  PERL_SET_CONTEXT(aTHX= interp);
  PL_perl_destruct_level= 0;
  perl_destruct(interp);
  perl_free(interp);
  PERL_SYS_TERM();
}

PerlInterpreter *perl_udf_startup(PerlInterpreter *interp)
{
  int argc= 3;
  char *embedding[]= { (char*)"", (char*)"-le", (char*)"0" };
  char **argv= embedding, **env=NULL;
  dTHX;

  if (!interp)
  {
    PERL_SYS_INIT3(&argc, &argv, &env);  

    if (!(interp= perl_alloc()))
      return 0;

    aTHX= interp;
    PERL_SET_CONTEXT(aTHX);
    perl_construct(interp);

    PL_perl_destruct_level= 2;
  }
  
  perl_parse(interp, xs_init, argc, argv, env);
  PL_exit_flags|= PERL_EXIT_DESTRUCT_END;
  
  perl_run(interp);
  
  return interp;
}
