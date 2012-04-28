/* Copyright (C) 2007 MySQL AB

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
