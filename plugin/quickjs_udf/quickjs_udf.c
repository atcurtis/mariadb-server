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
  The plugin QuickJS: the language JavaScript, on QuickJS. The plugin has
  the name of the engine and gives the language's, so another engine can be
  a plugin for JavaScript too.

  A session has one runtime, made at its first routine and freed in
  close_session(). Each compiled routine, a handle, has a context of its
  own in that runtime, with the prelude's objects in it. A handle lasts as
  long as the server keeps it, the statement of the client, so the globals
  of a routine are shared by its calls in that statement and no longer.
*/

#include "quickjs_udf.h"
#include <my_sys.h>
#include <m_ctype.h>
#include <mysql_com.h>
#include <mysqld_error.h>
#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "prelude.h"

/* The stack the server keeps for itself below the routine's */
#define STACK_MARGIN (64 * 1024)

enum js_log_level { LOG_NOTE, LOG_WARNING, LOG_ERROR };

/* The prelude compiled once, read into each new context */
static uint8_t *prelude_bytecode;
static size_t prelude_size;


static MYSQL_THDVAR_ULONGLONG(memory_limit, PLUGIN_VAR_RQCMDARG,
  "The most memory, in bytes, the JavaScript routines of a session may "
  "use together, 0 for no limit",
  NULL, NULL, 64ULL << 20, 0, ULONGLONG_MAX, 1);

static MYSQL_THDVAR_ULONGLONG(stack_size, PLUGIN_VAR_RQCMDARG,
  "The most stack, in bytes, JavaScript may use; never more than the "
  "server's thread stack leaves",
  NULL, NULL, 1ULL << 20, 16 * 1024, ULONGLONG_MAX, 1024);

static MYSQL_THDVAR_OPAQUE(session, struct js_session);


static struct js_session *session_of(JSContext *ctx)
{
  return (struct js_session *) JS_GetRuntimeOpaque(JS_GetRuntime(ctx));
}


MYSQL_PSM_CONTEXT js_current(JSContext *ctx)
{
  return session_of(ctx)->context;
}


static int report(const char *message)
{
  my_printf_error(ER_ERROR_WHEN_EXECUTING_COMMAND, "JavaScript: %s", MYF(0),
                  message);
  return -1;
}


/* One entry in the server's error log, for the console */
static void js_log(struct js_session *session, enum js_log_level level,
                   const char *text, size_t length)
{
  static const myf flags[]= { ME_NOTE, ME_WARNING, 0 };
  MYSQL_PSM_CONTEXT context= session->context;
  const char *name= context ? context->routine_name : "";

  /* The log adds the end of the line */
  while (length && (text[length - 1] == '\n' || text[length - 1] == '\r'))
    length--;
  my_printf_error(ER_UNKNOWN_ERROR, "JavaScript: %llu%s%s: %.*s",
                  MYF(ME_ERROR_LOG_ONLY | flags[level]),
                  context ? context->connection_id : 0ULL,
                  *name ? " " : "", name, (int) length, text);
}


/* A property as a string, NULL if there is none; free with JS_FreeCString */
static const char *property_text(JSContext *ctx, JSValueConst object,
                                 const char *name)
{
  JSValue value= JS_GetPropertyStr(ctx, object, name);
  const char *text= NULL;
  if (JS_IsException(value))
    JS_FreeValue(ctx, JS_GetException(ctx));
  else if (!JS_IsUndefined(value) && !JS_IsNull(value) &&
           !(text= JS_ToCString(ctx, value)))
    JS_FreeValue(ctx, JS_GetException(ctx));
  JS_FreeValue(ctx, value);
  return text;
}


/* An instance of the prelude's SqlError, while a routine runs */
static int is_sql_error(JSContext *ctx, JSValueConst value)
{
  struct js_context *data= (struct js_context *) JS_GetContextOpaque(ctx);
  JSValue ctor;
  int is;
  if (!data || !session_of(ctx)->context)
    return 0;
  ctor= JS_GetPropertyStr(ctx, data->internal, "SqlError");
  is= JS_IsInstanceOf(ctx, value, ctor);
  JS_FreeValue(ctx, ctor);
  if (is < 0)
  {
    JS_FreeValue(ctx, JS_GetException(ctx));
    return 0;
  }
  return is;
}


/*
  An error at CREATE gives the line in the code, which is the line in what
  is compiled: the wrapper adds nothing before the code's first line.
*/
static void report_exception(JSContext *ctx, JSValue exception,
                             int compiling, int code_lines)
{
  struct js_session *session= session_of(ctx);

  /*
    The server reports a KILL itself, and the interruption is its doing; a
    callback has set its error already
  */
  if (thd_kill_level(session->thd) != THD_IS_NOT_KILLED ||
      session->server_error)
  {
    session->server_error= 0;
    JS_FreeValue(ctx, exception);
    return;
  }

  if (!compiling && is_sql_error(ctx, exception))
  {
    const char *state= property_text(ctx, exception, "sqlState");
    const char *message= property_text(ctx, exception, "message");
    uint32_t code= 0;
    JSValue value= JS_GetPropertyStr(ctx, exception, "code");
    if (JS_ToUint32(ctx, &code, value))
      JS_FreeValue(ctx, JS_GetException(ctx));
    JS_FreeValue(ctx, value);
    /*
      The constructor checked them, but the routine can change or delete
      them after, or make one without the constructor: what SIGNAL gives
      without them
    */
    if (code < 1 || code > 65535)
      code= 1644;
    session->context->cb->set_error(session->context, code,
                                    state && strlen(state) == 5 ? state
                                                                : "45000",
                                    message ? message : "");
    JS_FreeCString(ctx, state);
    JS_FreeCString(ctx, message);
  }
  else if (JS_IsError(ctx, exception))
  {
    const char *name= property_text(ctx, exception, "name");
    const char *message= property_text(ctx, exception, "message");
    int line= 0;

    if (compiling && name && !strcmp(name, "SyntaxError"))
    {
      JSValue value= JS_GetPropertyStr(ctx, exception, "lineNumber");
      if (JS_IsNumber(value) && JS_ToInt32(ctx, &line, value))
        line= 0;
      JS_FreeValue(ctx, value);
    }
    if (line > code_lines)
      my_printf_error(ER_ERROR_WHEN_EXECUTING_COMMAND,
                      "JavaScript: %s: %s at the end of the code", MYF(0),
                      name, message ? message : "");
    else if (line > 0)
      my_printf_error(ER_ERROR_WHEN_EXECUTING_COMMAND,
                      "JavaScript: %s: %s at line %d", MYF(0),
                      name ? name : "Error", message ? message : "", line);
    else
      my_printf_error(ER_ERROR_WHEN_EXECUTING_COMMAND,
                      "JavaScript: %s: %s", MYF(0),
                      name ? name : "Error", message ? message : "");
    if (!compiling)
    {
      const char *stack= property_text(ctx, exception, "stack");
      if (stack && *stack)
      {
        char text[MYSQL_ERRMSG_SIZE];
        int length= snprintf(text, sizeof(text), "Uncaught %s: %s\n%s",
                             name ? name : "Error", message ? message : "",
                             stack);
        js_log(session, LOG_ERROR, text,
               length < (int) sizeof(text) ? (size_t) length :
                                             sizeof(text) - 1);
      }
      JS_FreeCString(ctx, stack);
    }
    JS_FreeCString(ctx, name);
    JS_FreeCString(ctx, message);
  }
  else
  {
    const char *text= JS_ToCString(ctx, exception);
    if (!text)
      JS_FreeValue(ctx, JS_GetException(ctx));
    my_printf_error(ER_ERROR_WHEN_EXECUTING_COMMAND,
                    "JavaScript: uncaught exception: %s", MYF(0),
                    text ? text : "a value without a text");
    JS_FreeCString(ctx, text);
  }
  JS_FreeValue(ctx, exception);
}


void js_report(JSContext *ctx, MYSQL_PSM_CONTEXT context
                 __attribute__((unused)),
               JSValue exception)
{
  report_exception(ctx, exception, 0, 0);
}


/* The native functions of the prelude */

/* log(level, text) */
static JSValue native_log(JSContext *ctx,
                          JSValueConst this_val __attribute__((unused)),
                          int argc, JSValueConst *argv)
{
  int level;
  size_t length;
  const char *text;

  if (argc < 2 || JS_ToInt32(ctx, &level, argv[0]))
    return JS_EXCEPTION;
  if (level < LOG_NOTE || level > LOG_ERROR)
    level= LOG_ERROR;
  if (!(text= JS_ToCStringLen(ctx, &length, argv[1])))
    return JS_EXCEPTION;
  js_log(session_of(ctx), (enum js_log_level) level, text, length);
  JS_FreeCString(ctx, text);
  return JS_UNDEFINED;
}

static const JSCFunctionListEntry natives[]=
{
  JS_CFUNC_DEF("log", 2, native_log)
};


/* A new context with the prelude run in it; NULL with the error reported */
static JSContext *new_context(struct js_session *session)
{
  JSContext *ctx= JS_NewContext(session->rt);
  JSValue function, prelude, native, result;
  struct js_context *data;

  if (!ctx)
  {
    report("out of memory");
    return NULL;
  }
  function= JS_ReadObject(ctx, prelude_bytecode, prelude_size,
                          JS_READ_OBJ_BYTECODE);
  if (JS_IsException(function))
    goto err;
  prelude= JS_EvalFunction(ctx, function);
  if (JS_IsException(prelude))
    goto err;
  native= JS_NewObject(ctx);
  if (JS_IsException(native))
  {
    JS_FreeValue(ctx, prelude);
    goto err;
  }
  JS_SetPropertyFunctionList(ctx, native, natives,
                             (int) (sizeof(natives) / sizeof(natives[0])));
  js_sql_natives(ctx, native);
  result= JS_Call(ctx, prelude, JS_UNDEFINED, 1, (JSValueConst *) &native);
  JS_FreeValue(ctx, native);
  JS_FreeValue(ctx, prelude);
  if (JS_IsException(result))
    goto err;
  if (!(data= (struct js_context *) malloc(sizeof(*data))))
  {
    JS_FreeValue(ctx, result);
    JS_FreeContext(ctx);
    report("out of memory");
    return NULL;
  }
  data->internal= result;
  JS_SetContextOpaque(ctx, data);
  return ctx;

err:
  report_exception(ctx, JS_GetException(ctx), 0, 0);
  JS_FreeContext(ctx);
  return NULL;
}


/* A context of new_context(), with what it keeps */
static void free_context(JSContext *ctx)
{
  struct js_context *data= (struct js_context *) JS_GetContextOpaque(ctx);
  if (data)
  {
    JS_FreeValue(ctx, data->internal);
    free(data);
  }
  JS_FreeContext(ctx);
}


static int interrupt(JSRuntime *rt __attribute__((unused)), void *opaque)
{
  struct js_session *session= (struct js_session *) opaque;
  return thd_kill_level(session->thd) != THD_IS_NOT_KILLED;
}


static struct js_session *get_session(MYSQL_THD thd)
{
  struct js_session *session= THDVAR(thd, session);

  if (session)
    return session;
  if (!(session= (struct js_session *) calloc(1, sizeof(*session))) ||
      !(session->rt= JS_NewRuntime()) || js_sql_runtime(session->rt))
  {
    if (session && session->rt)
      JS_FreeRuntime(session->rt);
    free(session);
    report("out of memory");
    return NULL;
  }
  session->thd= thd;
  JS_SetRuntimeOpaque(session->rt, session);
  JS_SetInterruptHandler(session->rt, interrupt, session);
  js_library_loader(session->rt, session);
  THDVAR(thd, session)= session;
  return session;
}


/*
  The stack JavaScript may use from here, as the variable says but less if
  the thread has less left.
*/
static size_t stack_size(MYSQL_THD thd)
{
  size_t wanted= (size_t) THDVAR(thd, stack_size);
#ifdef __GLIBC__
  pthread_attr_t attr;
  void *low;
  size_t size;
  char here;

  if (!pthread_getattr_np(pthread_self(), &attr))
  {
    if (!pthread_attr_getstack(&attr, &low, &size) && &here > (char *) low)
    {
      size_t left= (size_t) (&here - (char *) low);
      left= left > STACK_MARGIN ? left - STACK_MARGIN : 1;
      if (wanted > left)
        wanted= left;
    }
    pthread_attr_destroy(&attr);
  }
#endif
  return wanted;
}


size_t js_stack_size(MYSQL_THD thd)
{
  return stack_size(thd);
}


/*
  Around compile() and execute(). The outermost one sets the limits: the
  thread can be another than at the last statement, and the variables can
  have changed. An inner one shares the stack of the outer.
*/
static void enter(struct js_session *session, MYSQL_PSM_CONTEXT context,
                  MYSQL_PSM_CONTEXT *outer)
{
  *outer= session->context;
  session->context= context;
  if (!session->depth++)
  {
    unsigned long long limit= THDVAR(session->thd, memory_limit);
    JS_SetMemoryLimit(session->rt, limit ? (size_t) limit : (size_t) -1);
    JS_UpdateStackTop(session->rt);
    JS_SetMaxStackSize(session->rt, stack_size(session->thd));
  }
}

static void leave(struct js_session *session, MYSQL_PSM_CONTEXT outer)
{
  /* The libraries' copies are read: others may let them go */
  if (!--session->depth)
    js_store_release(session);
  session->context= outer;
}


static void free_routine(MYSQL_PSM_ROUTINE routine)
{
  if (routine->ctx)
  {
    JS_FreeValue(routine->ctx, routine->function);
    free_context(routine->ctx);
    /* What the context had in cycles is not freed by counting */
    JS_RunGC(routine->session->rt);
  }
  free(routine->out_params);
  free(routine->types);
  free(routine);
}


/*
  A parameter, or an alias of USING (what says which), is a variable of
  JavaScript by its name. Characters of ASCII
  other than letters, digits, _ and $ can not be in a name, so a name can
  not end the parameter list early; whether the rest makes a name, and not
  a reserved word, QuickJS tells.
*/
static int check_name(JSContext *ctx, const struct st_mysql_psm_param *param,
                      const char *what)
{
  static const char prefix[]= "(async function (", suffix[]= ") { })";
  char *source;
  size_t i, length;
  JSValue result;

  for (i= 0; i < param->name_length; i++)
  {
    unsigned char c= (unsigned char) param->name[i];
    if (c < 0x80 && !(c == '_' || c == '$' || (c >= '0' && c <= '9') ||
                      (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')))
      break;
  }
  if (param->name_length && i == param->name_length &&
      !(param->name_length == 7 && !memcmp(param->name, "mariadb", 7)) &&
      !(param->name_length == 7 && !memcmp(param->name, "console", 7)) &&
      !(param->name_length == 5 && !memcmp(param->name, "mysql", 5)))
  {
    length= sizeof(prefix) - 1 + param->name_length + sizeof(suffix) - 1;
    if (!(source= (char *) malloc(length + 1)))
      return report("out of memory");
    memcpy(source, prefix, sizeof(prefix) - 1);
    memcpy(source + sizeof(prefix) - 1, param->name, param->name_length);
    memcpy(source + sizeof(prefix) - 1 + param->name_length, suffix,
           sizeof(suffix));
    result= JS_Eval(ctx, source, length, "AS",
                    JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_STRICT |
                    JS_EVAL_FLAG_COMPILE_ONLY);
    free(source);
    if (!JS_IsException(result))
    {
      JS_FreeValue(ctx, result);
      return 0;
    }
    JS_FreeValue(ctx, JS_GetException(ctx));
  }
  my_printf_error(ER_ERROR_WHEN_EXECUTING_COMMAND,
                  "JavaScript: the %s `%.*s` can not be a variable "
                  "of JavaScript", MYF(0), what,
                  (int) param->name_length, param->name);
  return -1;
}


static int code_lines(const char *body, size_t length)
{
  int lines= 1;
  while (length--)
    lines+= *body++ == '\n';
  return lines;
}


static void append(char **pos, const char *text, size_t length)
{
  memcpy(*pos, text, length);
  *pos+= length;
}


/* The longest name of a library's module, library:<db>/<name> */
#define MODULE_NAME_LENGTH (sizeof("library:") + 2 * NAME_LEN * 5 + 2)

/* The name of a library in the routine's code: its alias, else its name */
static void alias_of(const struct st_mysql_psm_using *lib,
                     struct st_mysql_psm_param *alias)
{
  memset(alias, 0, sizeof(*alias));
  alias->name= lib->alias_length ? lib->alias : lib->name;
  alias->name_length= lib->alias_length ? lib->alias_length : lib->name_length;
}


/*
  The libraries of USING: each name a routine knows one by must be a
  variable of JavaScript and no other parameter's or library's, and each
  library is loaded, with what it imports, but not run. A library without
  a tree is asked of the server now, as it may be only while compiling.
  modules gets the names of their modules. Non-zero after an error it
  reports.
*/
static int check_libraries(JSContext *ctx,
                           const struct st_mysql_psm_param *params,
                           int param_count,
                           const struct st_mysql_psm_using *libs,
                           int lib_count, char (*modules)[MODULE_NAME_LENGTH])
{
  char *source, *pos;
  JSValue module;
  int i, j, failed;

  for (i= 0; i < lib_count; i++)
  {
    struct st_mysql_psm_param alias, before;
    alias_of(&libs[i], &alias);
    if (check_name(ctx, &alias, "USING name"))
      return -1;
    for (j= 0; j < param_count + i; j++)
    {
      const struct st_mysql_psm_param *other= &before;
      if (j < param_count)
        other= &params[j];
      else
        alias_of(&libs[j - param_count], &before);
      if (other->name_length == alias.name_length &&
          !memcmp(other->name, alias.name, alias.name_length))
      {
        my_printf_error(ER_ERROR_WHEN_EXECUTING_COMMAND,
                        "JavaScript: the name `%.*s` in USING is also the "
                        "name of a %s", MYF(0), (int) alias.name_length,
                        alias.name, j < param_count ? "parameter" :
                                                      "library before it");
        return -1;
      }
    }
    if (js_library_module(&libs[i], modules[i], MODULE_NAME_LENGTH))
      return report("the name of a library is too long");
  }
  if (lib_count <= 0)
    return 0;

  /* import "library:..."; for each, as a module which is never run */
  if (!(source= pos= (char *) malloc((size_t) lib_count *
                                     (MODULE_NAME_LENGTH + 12) + 1)))
    return report("out of memory");
  for (i= 0; i < lib_count; i++)
  {
    append(&pos, "import \"", 8);
    append(&pos, modules[i], strlen(modules[i]));
    append(&pos, "\";\n", 3);
  }
  *pos= 0;
  module= JS_Eval(ctx, source, (size_t) (pos - source), "USING",
                  JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
  free(source);
  failed= JS_IsException(module) || JS_ResolveModule(ctx, module) < 0;
  if (failed)
    report_exception(ctx, JS_GetException(ctx), 1, 0);
  JS_FreeValue(ctx, module);
  return failed ? -1 : 0;
}


/*
  The code is the body of an async function, called by one which has the
  parameters as its own and returns the result with the OUT and INOUT
  values, each awaited, so a promise in one is resolved as the result is:

    (async function (a, b, c) { return [await (async function () {BODY
    })(), await b, await c]; })

  all of the head on the code's first line.
*/
static int js_compile(MYSQL_THD thd, MYSQL_PSM_ROUTINE *phandle,
                      const char *body, size_t body_length,
                      const struct st_mysql_psm_param *params,
                      int param_count,
                      const struct st_mysql_psm_using *libs,
                      int lib_count)
{
  static const char head[]= "(async function (";
  static const char head2[]= ") { return [await (async function () {";
  static const char tail[]= "\n})()";
  static const char tail2[]= "]; })";
  static const char imports[]= " const ";
  static const char import1[]= " = await import(\"";
  static const char import2[]= "\")";
  struct js_session *session= get_session(thd);
  MYSQL_PSM_ROUTINE routine;
  MYSQL_PSM_CONTEXT outer;
  const struct st_mysql_psm_using *outer_libs;
  int outer_lib_count;
  JSValue compiled;
  char *source= NULL, *pos, (*modules)[MODULE_NAME_LENGTH]= NULL;
  size_t length;
  int i, error= -1;

  *phandle= NULL;
  if (!session)
    return ENOMEM;
  if (lib_count &&
      !(modules= (char (*)[MODULE_NAME_LENGTH])
        malloc((size_t) lib_count * sizeof(*modules))))
    return report("out of memory");
  if (!(routine= (MYSQL_PSM_ROUTINE) calloc(1, sizeof(*routine))) ||
      !(routine->out_params= (int *) calloc(param_count + 1, sizeof(int))) ||
      !(routine->types= (struct js_type *)
        calloc(param_count + 1, sizeof(struct js_type))))
  {
    if (routine)
      free(routine->out_params);
    free(routine);
    return report("out of memory");
  }
  routine->session= session;
  routine->function= JS_UNDEFINED;

  length= sizeof(head) + sizeof(head2) + sizeof(tail) + sizeof(tail2) +
          body_length + sizeof(imports);
  for (i= 0; i < lib_count; i++)
  {
    struct st_mysql_psm_param alias;
    alias_of(&libs[i], &alias);
    length+= alias.name_length + sizeof(import1) + sizeof(import2) +
             MODULE_NAME_LENGTH + 2;
  }
  for (i= 0; i < param_count; i++)
  {
    if (params[i].mode == MYSQL_PSM_PARAM_RETURN)
    {
      js_type_of(params[i].type, params[i].type_length, &routine->result);
      continue;
    }
    routine->param_count= i + 1;
    length+= 2 * (params[i].name_length + 2) + sizeof(" await") - 1;
  }

  enter(session, session->context, &outer);
  session->compiling++;
  outer_libs= session->libs;
  outer_lib_count= session->lib_count;
  session->libs= libs;
  session->lib_count= lib_count;
  if (!(routine->ctx= new_context(session)))
    goto end;

  for (i= 0; i < routine->param_count; i++)
    if (check_name(routine->ctx, &params[i], "parameter"))
      goto end;
  if (check_libraries(routine->ctx, params, routine->param_count, libs,
                      lib_count, modules))
    goto end;

  if (!(source= pos= (char *) malloc(length + 1)))
  {
    report("out of memory");
    goto end;
  }
  append(&pos, head, sizeof(head) - 1);
  for (i= 0; i < routine->param_count; i++)
  {
    if (i)
      append(&pos, ", ", 2);
    append(&pos, params[i].name, params[i].name_length);
    js_type_of(params[i].type, params[i].type_length, &routine->types[i]);
  }
  /*
    ") {", then the libraries, which the first call evaluates and the
    calls after get as they are, then "return [...": on the first line
  */
  append(&pos, head2, 3);
  for (i= 0; i < lib_count; i++)
  {
    struct st_mysql_psm_param alias;
    alias_of(&libs[i], &alias);
    append(&pos, i ? ", " : imports, i ? 2 : sizeof(imports) - 1);
    append(&pos, alias.name, alias.name_length);
    append(&pos, import1, sizeof(import1) - 1);
    append(&pos, modules[i], strlen(modules[i]));
    append(&pos, import2, sizeof(import2) - 1);
  }
  if (lib_count)
    append(&pos, ";", 1);
  append(&pos, head2 + 3, sizeof(head2) - 4);
  append(&pos, body, body_length);
  append(&pos, tail, sizeof(tail) - 1);
  for (i= 0; i < routine->param_count; i++)
  {
    if (params[i].mode != MYSQL_PSM_PARAM_OUT &&
        params[i].mode != MYSQL_PSM_PARAM_INOUT)
      continue;
    routine->out_params[routine->out_count++]= i;
    append(&pos, ", await ", 8);
    append(&pos, params[i].name, params[i].name_length);
  }
  append(&pos, tail2, sizeof(tail2) - 1);
  *pos= 0;

  compiled= JS_Eval(routine->ctx, source, (size_t) (pos - source), "AS",
                    JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_STRICT |
                    JS_EVAL_FLAG_COMPILE_ONLY);
  if (JS_IsException(compiled))
  {
    report_exception(routine->ctx, JS_GetException(routine->ctx), 1,
                     code_lines(body, body_length));
    goto end;
  }
  /* This only makes the function: the code runs when it is called */
  routine->function= JS_EvalFunction(routine->ctx, compiled);
  if (JS_IsException(routine->function))
  {
    routine->function= JS_UNDEFINED;
    report_exception(routine->ctx, JS_GetException(routine->ctx), 1,
                     code_lines(body, body_length));
    goto end;
  }
  if (!JS_IsFunction(routine->ctx, routine->function))
  {
    report("the code is not the body of a function");
    goto end;
  }
  error= 0;

end:
  free(source);
  free(modules);
  if (error)
    free_routine(routine);
  else
    *phandle= routine;
  session->libs= outer_libs;
  session->lib_count= outer_lib_count;
  session->compiling--;
  leave(session, outer);
  return error;
}


/* There is no EXTERNAL NAME for JavaScript, the code goes after AS */
static int js_find(MYSQL_THD thd __attribute__((unused)),
                   MYSQL_PSM_ROUTINE *phandle,
                   const char *name __attribute__((unused)),
                   size_t name_length __attribute__((unused)),
                   const struct st_mysql_psm_param *params
                     __attribute__((unused)),
                   int param_count __attribute__((unused)),
                   const struct st_mysql_psm_using *libs __attribute__((unused)),
                   int lib_count __attribute__((unused)))
{
  *phandle= NULL;
  report("a routine has its code after AS, not an EXTERNAL NAME");
  return ENOENT;
}


static int js_release(MYSQL_THD thd __attribute__((unused)),
                      MYSQL_PSM_ROUTINE routine)
{
  free_routine(routine);
  return 0;
}


/*
  Element n of the routine's result into parameter idx, -1 for the result;
  non-zero with the error set
*/
static int store(JSContext *ctx, MYSQL_PSM_CONTEXT context, int idx,
                 const struct js_type *type, JSValueConst result, uint32_t n)
{
  JSValue value= JS_GetPropertyUint32(ctx, result, n);
  int failed= JS_IsException(value) ||
              js_to_param(ctx, context, idx, type, value) != 0;
  /* An error of the server is set already */
  if (failed && JS_HasException(ctx))
    report_exception(ctx, JS_GetException(ctx), 0, 0);
  JS_FreeValue(ctx, value);
  return failed;
}


/*
  Run the jobs until there are none: the promises the code leaves running
  come to their end, before execute() returns. The first error is reported.
*/
static int run_jobs(struct js_session *session, int failed)
{
  for (;;)
  {
    JSContext *ctx;
    int res= JS_ExecutePendingJob(session->rt, &ctx);
    if (!res)
      return failed;
    if (res < 0)
    {
      if (failed)
        JS_FreeValue(ctx, JS_GetException(ctx));
      else
        report_exception(ctx, JS_GetException(ctx), 0, 0);
      failed= 1;
    }
  }
}


static int js_execute(MYSQL_PSM_ROUTINE routine, MYSQL_PSM_CONTEXT context)
{
  struct js_session *session= routine->session;
  JSContext *ctx= routine->ctx;
  JSValue *args, promise= JS_UNDEFINED, result= JS_UNDEFINED;
  MYSQL_PSM_CONTEXT outer;
  /* An inner call, through SQL, has a connection of its own */
  struct st_mysql *outer_mysql= session->mysql;
  int i, argc= routine->param_count, failed= 0;

  if (!(args= (JSValue *) calloc(argc + 1, sizeof(JSValue))))
    return report("out of memory");
  enter(session, context, &outer);
  session->mysql= NULL;
  session->calls++;

  /*
    The jobs are the runtime's, so this call would run the promises its
    caller left waiting, in this routine's context and with its rights
  */
  if (session->depth > 1 && JS_IsJobPending(session->rt))
  {
    report("a routine called while its caller has promises waiting to run");
    argc= 0;
    failed= 1;
    goto end;
  }

  for (i= 0; i < argc; i++)
  {
    args[i]= js_argument(ctx, context, i, &routine->types[i],
                         &js_default_options);
    if (JS_IsException(args[i]))
    {
      /* An error of the server is set already */
      if (JS_HasException(ctx))
        report_exception(ctx, JS_GetException(ctx), 0, 0);
      argc= i;
      failed= 1;
      goto end;
    }
  }

  promise= JS_Call(ctx, routine->function, JS_UNDEFINED, argc,
                   (JSValueConst *) args);
  if (JS_IsException(promise))
  {
    promise= JS_UNDEFINED;
    report_exception(ctx, JS_GetException(ctx), 0, 0);
    failed= 1;
  }
  failed= run_jobs(session, failed);
  if (failed)
    goto end;

  switch (JS_PromiseState(ctx, promise)) {
  case JS_PROMISE_FULFILLED:
    result= JS_PromiseResult(ctx, promise);
    if (context->is_function)
      failed= store(ctx, context, -1, &routine->result, result, 0);
    for (i= 0; !failed && i < routine->out_count; i++)
      failed= store(ctx, context, routine->out_params[i],
                    &routine->types[routine->out_params[i]], result, i + 1);
    break;
  case JS_PROMISE_REJECTED:
    report_exception(ctx, JS_PromiseResult(ctx, promise), 0, 0);
    failed= 1;
    break;
  default:
    report("the code waits for a promise which is never settled");
    failed= 1;
  }

end:
  for (i= 0; i < argc; i++)
    JS_FreeValue(ctx, args[i]);
  free(args);
  JS_FreeValue(ctx, promise);
  JS_FreeValue(ctx, result);
  /* An error a callback set, which the code caught, still fails the call */
  if (session->server_error)
  {
    session->server_error= 0;
    failed= 1;
  }
  js_sql_close(session);
  session->mysql= outer_mysql;
  leave(session, outer);
  return failed ? -1 : 0;
}


static void js_close_session(MYSQL_THD thd)
{
  struct js_session *session= THDVAR(thd, session);
  if (session)
  {
    THDVAR(thd, session)= NULL;
    JS_FreeRuntime(session->rt);
    free(session);
  }
}


/* The prelude is compiled once, in a runtime of its own */
static int js_plugin_init(void *arg __attribute__((unused)))
{
  JSRuntime *rt;
  JSContext *ctx;
  JSValue compiled;
  uint8_t *code;
  size_t size;
  int error= -1;

  js_sql_init();
  js_store_init();
  rt= JS_NewRuntime();
  ctx= rt ? JS_NewContext(rt) : NULL;
  if (!ctx)
  {
    my_printf_error(ER_CANT_INITIALIZE_UDF, "JavaScript: out of memory",
                    MYF(0));
    goto end;
  }
  compiled= JS_Eval(ctx, prelude_source, sizeof(prelude_source) - 1,
                    "prelude.js", JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_STRICT |
                    JS_EVAL_FLAG_COMPILE_ONLY);
  if (JS_IsException(compiled))
  {
    JSValue exception= JS_GetException(ctx);
    const char *text= JS_ToCString(ctx, exception);
    my_printf_error(ER_CANT_INITIALIZE_UDF,
                    "JavaScript: the prelude does not compile: %s", MYF(0),
                    text ? text : "");
    JS_FreeCString(ctx, text);
    JS_FreeValue(ctx, exception);
    goto end;
  }
  code= JS_WriteObject(ctx, &size, compiled, JS_WRITE_OBJ_BYTECODE);
  JS_FreeValue(ctx, compiled);
  if (code && (prelude_bytecode= (uint8_t *) malloc(size)))
  {
    memcpy(prelude_bytecode, code, size);
    prelude_size= size;
    error= 0;
  }
  else
    my_printf_error(ER_CANT_INITIALIZE_UDF, "JavaScript: out of memory",
                    MYF(0));
  js_free(ctx, code);

end:
  if (ctx)
    JS_FreeContext(ctx);
  if (rt)
    JS_FreeRuntime(rt);
  return error;
}


static int js_plugin_deinit(void *arg __attribute__((unused)))
{
  js_store_deinit();
  free(prelude_bytecode);
  prelude_bytecode= NULL;
  prelude_size= 0;
  return 0;
}


static struct st_mysql_psmlanguage js_descriptor=
{
  MariaDB_PSM_INTERFACE_VERSION,
  "JavaScript",
  PSM_FLAGS_FENCE_SUPPORTED,
  js_find,
  js_compile,
  js_load_library,
  js_release,
  js_execute,
  js_close_session,
  NULL
};


static struct st_mysql_sys_var *js_variables[]=
{
  MYSQL_SYSVAR(memory_limit),
  MYSQL_SYSVAR(stack_size),
  MYSQL_SYSVAR(session),
  NULL
};


maria_declare_plugin(psm_quickjs)
{
  MariaDB_PSM_PLUGIN,
  &js_descriptor,
  "QuickJS",
  "Antony T Curtis",
  "JavaScript External Language, on QuickJS",
  PLUGIN_LICENSE_GPL,
  js_plugin_init,
  js_plugin_deinit,
  0x0001,
  NULL,
  js_variables,
  "0.1",
  MariaDB_PLUGIN_MATURITY_EXPERIMENTAL
}
maria_declare_plugin_end;
