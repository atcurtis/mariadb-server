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

#ifndef QUICKJS_UDF_INCLUDED
#define QUICKJS_UDF_INCLUDED

#include <my_global.h>
#include <mysql/plugin_psm.h>
#include <quickjs/quickjs.h>

/*
  What a session keeps: one runtime, for all the routines it calls. The
  routines of a statement each have a context of their own in it.
*/
struct js_session
{
  JSRuntime *rt;
  MYSQL_THD thd;
  /* The running execute(), NULL between calls; an inner call saves it */
  MYSQL_PSM_CONTEXT context;
  /* Calls of compile() and execute() which are running, one in another */
  int depth;
};

/* A compiled routine: the code after AS, in a context of its own */
struct st_mysql_psmroutine
{
  struct js_session *session;
  JSContext *ctx;
  JSValue function;             /* async (parameters) => [result, OUTs] */
  int param_count;
  int *out_params;              /* the OUT and INOUT ones, in order */
  int out_count;
  char *unsigned_params;        /* 1 for an UNSIGNED integer type */
};

/* The context of the running execute(), for the native functions */
MYSQL_PSM_CONTEXT js_current(JSContext *ctx);

/*
  Turn the exception of ctx, or the value a promise was rejected with, into
  the error of the session. It frees the value.
*/
void js_report(JSContext *ctx, MYSQL_PSM_CONTEXT context, JSValue exception);

#endif
