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

#include <my_global.h>
#include <stdlib.h>
#include <m_ctype.h>
#include <m_string.h>
#include <my_sys.h>
#include <mysql.h>
#include <mysql/plugin_psm.h>
#include "java_context.h"
#include "jvm_singleton.h"
#include "jvm_interface.h"
#include "jobject_wrapper.h"
#include "jnicallback.h"
#include "jnilinkage.h"
#include "jniutils.h"

#if !defined(__attribute__) && (defined(__cplusplus) || !defined(__GNUC__)  || __GNUC__ == 2 && __GNUC_MINOR__ < 8)
#define __attribute__(A)
#endif

class psm_java_context /* one context per thread */
{
public:
  int nesting_level;
  int ref_count;
  MYSQL_THD const thd;
  Jvm * const jvm;
  Java_context * const java_context;

  psm_java_context(MYSQL_THD thd);
  ~psm_java_context();
};

struct st_mysql_psmroutine /* each function handle per thread*/
{
  jobject jo_function_descriptor; /* java FunctionDescriptor */
  jobject invoker; /* java Invoker */
};


static MYSQL_THDVAR_OPAQUE(context, struct psm_java_context);
	
static jobject udf_module;

static char *jvm_options_file;

static int jni_version;


/*
  Initialize the plugin at server start or plugin installation.

  SYNOPSIS
    java_udf_plugin_init()

  DESCRIPTION
    Does nothing.

  RETURN VALUE
    0                    success
    1                    failure (could not instantiate JVM)
    2                    failure (could not instantiate java UDFModule class)
*/

static int java_udf_plugin_init(void *arg __attribute__((unused)))
{
  Jvm *jvm= Jvm_singleton::check();
  if (!jvm)
  {
    static char options_filename[FN_REFLEN+1];
    fn_format(options_filename, jvm_options_file, "", "",
	          MYF(MY_UNPACK_FILENAME));
    Jvm_singleton::set_default_jvm_options(options_filename);
    jvm= Jvm_singleton::get();
  }
  if (!jvm)
    return 1;
  Java_context *java_context= jvm->attach();
  {
    Java_local_frame frame(java_context, 64);

  jni_version= java_context->get_version();
  
  jobject module= java_context->new_java_object("com/mysql/udf/UDFModule");
  if (!module || !(udf_module= java_context->to_global_reference(module)))
    goto err;
  
  jclass jc_udf_callback= java_context->get_java_class(
                                         "com/mysql/udf/NativeUDFCallback");
  if (!jc_udf_callback) goto err;
  
  if (java_context->register_natives(jc_udf_callback, native_methods, 
                                     native_methods_count)) goto err;
  }
  
  delete java_context;
 
  return 0;
err:
  Jvm_singleton::set(NULL);
  delete jvm;
  return 2;
}


/*
  Terminate the plugin at server shutdown or plugin deinstallation.

  SYNOPSIS
    java_udf_plugin_deinit()
    Does nothing.

  RETURN VALUE
    0                    success
    1                    failure (cannot happen)

*/

static int java_udf_plugin_deinit(void *arg __attribute__((unused)))
{
  Jvm *jvm= Jvm_singleton::check();  
  if (!jvm)
    return 1;  
  Java_context *java_context= jvm->attach();
  java_context->delete_global_reference(udf_module);
  delete java_context;
  delete jvm;
  Jvm_singleton::set(NULL);
  return 0;
}


static int java_udf_find(MYSQL_THD thd, MYSQL_PSM_ROUTINE *handle,
                           const char *name, int name_length)
{
  psm_java_context *context= THDVAR(thd, context);
  Java_context *java_context= NULL;
  int error= -1;

  if ((*handle= (MYSQL_PSM_ROUTINE) malloc(sizeof(struct st_mysql_psmroutine))))
  {
    bzero(*handle, sizeof(struct st_mysql_psmroutine));

    Java_local_frame frame(context ? context->java_context : 
                           (java_context= Jvm_singleton::get()->attach()), 64);

    if (jobject descriptor= frame->call_object_method(
		    udf_module, "find", "com/mysql/udf/FunctionDescriptor", 
		    name)) /* make 'name' utf8 from system charset */
    {
      if (((*handle)->jo_function_descriptor= frame->to_global_reference(descriptor)))
        error= 0;
    }

  }
  delete java_context;

  if (error && !context->ref_count)
    delete context;
  
  if (error)
  {
    free (*handle);
    (*handle)= NULL;
  }
  return error;
}

static int java_udf_execute(MYSQL_PSM_ROUTINE handle,
                              MYSQL_PSM_CONTEXT psm_context)
{
  psm_java_context *context;
  jobject jo_callback, invoker;
  int error= -1;
  
  if (!(context= THDVAR(psm_context->thd, context)))
    context= new psm_java_context(psm_context->thd);

  context->ref_count++;
  
  Java_local_frame frame(context->java_context, 64);

  if (!(jo_callback= frame->new_java_object(
                        "com/mysql/udf/NativeUDFCallback", 
			(unsigned long) psm_context)))
	goto err;
  
  if (!handle->invoker)
  {
    jobject descriptor= frame->to_local_reference(handle->jo_function_descriptor);
    Jobject_wrapper jw_function_descriptor(context->java_context, descriptor);
    Jobject_wrapper jw_callback(context->java_context, jo_callback);
    jw_callback.set_class_name("com/mysql/udf/UDFCallback");
    
    if (!(invoker= frame->new_java_object(
                         "com/mysql/udf/Invoker",
                         &jw_function_descriptor, 
                         &jw_callback)))
      goto err;

    if (!(handle->invoker= frame->to_global_reference(invoker)))
      goto err;
    frame->call_void_method(invoker, "init");
  }
  else
  {
    Jobject_wrapper jw_callback(context->java_context, jo_callback);
    jw_callback.set_class_name("com/mysql/udf/UDFCallback");
    invoker= frame->to_local_reference(handle->invoker);
    frame->call_void_method(invoker, "reset", &jw_callback);
  }

  context->nesting_level++;
  frame->call_void_method(invoker, "exec");
  context->nesting_level--; 
  error= 0;

  if (0)
  {
    frame->call_void_method(handle->invoker, "fini");
    frame->delete_global_reference(handle->invoker);
    handle->invoker= NULL;
  }
  
err:
  if (context->ref_count > 1)
    context->ref_count--;
  
  return error;
}

static int java_udf_release(MYSQL_THD thd, MYSQL_PSM_ROUTINE handle)
{
  psm_java_context *context= THDVAR(thd, context);
  Java_context *java_context= context ?
	  context->java_context : Jvm_singleton::get()->attach();

  if (handle->invoker)
  {
    java_context->call_void_method(handle->invoker, "fini");
    java_context->delete_global_reference(handle->invoker);
  }
  java_context->delete_global_reference(handle->jo_function_descriptor);
 
  if (!context)
    delete java_context;
  else
  if (!--context->ref_count)
    delete context;
  
  free(handle);
  return 0;
};


psm_java_context::psm_java_context(MYSQL_THD thd_arg)
    : nesting_level(0), ref_count(0), thd(thd_arg),
      jvm(Jvm_singleton::get()), java_context(jvm->attach())
{
  THDVAR(thd, context)= this;
}


psm_java_context::~psm_java_context()
{
  THDVAR(thd, context)= NULL;
  delete java_context;
}


/*
  Plugin type-specific descriptor
*/

static struct st_mysql_psmlanguage java_udf_descriptor=
{
  MYSQL_PSM_LANGUAGE_INTERFACE_VERSION, /* interface version      */
  java_udf_find,                  /* function resolution function */
  java_udf_release,               /* function release function   */
  java_udf_execute                /* execute function */
};

/*
  Plugin status variables for SHOW STATUS
*/

static struct st_mysql_show_var simple_status[]=
{
  {"jni_version", (char*) &jni_version, SHOW_INT},
  {"jvm_version", (char*) "", SHOW_CHAR},
  {0,0,SHOW_UNDEF}
};

/*
  Plugin system variables.
*/

static MYSQL_SYSVAR_STR(config_file, jvm_options_file,
  PLUGIN_VAR_READONLY, "Configuration file for Java virtual machine",
  NULL, NULL, DEFAULT_JVM_OPTIONS_FILE);


static struct st_mysql_sys_var* system_variables[]= {
  MYSQL_SYSVAR(context),
  MYSQL_SYSVAR(config_file),
  NULL
};

/*
  Plugin library descriptor
*/

mysql_declare_plugin(ftexample)
{
  MYSQL_PSMLANGUAGE_PLUGIN, /* type                            */
  &java_udf_descriptor,     /* descriptor                      */
  "Java",                   /* name                            */
  "MySQL AB",               /* author                          */
  "Java UDF Demo",          /* description                     */
  PLUGIN_LICENSE_GPL,
  java_udf_plugin_init,     /* init function (when loaded)     */
  java_udf_plugin_deinit,   /* deinit function (when unloaded) */
  0x0001,                   /* version                         */
  simple_status,            /* status variables                */
  system_variables,         /* system variables                */
  NULL
}
mysql_declare_plugin_end;

