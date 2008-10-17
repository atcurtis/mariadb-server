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
#include <mysql/plugin.h>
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

struct psm_java_context /* one context per thread */
{
  int nesting_level;
  int ref_count;
  MYSQL_THD thd;
  Jvm *jvm;
  Java_context *java_context;
};

struct st_mysql_psmroutine /* each function handle per thread*/
{
  psm_java_context *context;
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
    char options_filename[FN_REFLEN+1];
    fn_format(options_filename, jvm_options_file, mysql_data_home, "",
	          MYF(MY_UNPACK_FILENAME));
    Jvm_singleton::set_default_jvm_options(options_filename);
    jvm= Jvm_singleton::get();
  }
  if (!jvm)
    return 1;
  Java_context *java_context= jvm->attach();

  jni_version= java_context->get_version();
  
  udf_module= java_context->new_java_object("com/mysql/udf/UDFModule");
  if (!udf_module) goto err;
  
  {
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


static int java_udf_find(MYSQL_PSM_ROUTINE *handle,
                           const char *name, int name_length)
{
  *handle= (MYSQL_PSM_ROUTINE) malloc(sizeof(struct st_mysql_psmroutine));
  bzero(*handle, sizeof(struct st_mysql_psmroutine));
 
  Jvm *jvm= Jvm_singleton::get();
  Java_context *java_context= jvm->attach();
  (*handle)->jo_function_descriptor= java_context->call_object_method(
		  udf_module, "find", "com/mysql/udf/FunctionDescriptor", 
		  name); /* make 'name' utf8 from system charset */
  delete java_context;
  
  if ( !(*handle)->jo_function_descriptor ) goto err;
  
  return 0;

err:
  free (*handle);
  (*handle)= NULL;
  return -1;
}

static int java_udf_execute(MYSQL_PSM_ROUTINE handle,
                              MYSQL_PSM_CONTEXT psm_context)
{
  psm_java_context *context;
  int error= -1;
  
  if (!(context= THDVAR(psm_context->thd, context)))
  {
    context= new psm_java_context;
	THDVAR(psm_context->thd, context)= context;
    context->thd= psm_context->thd;
    context->jvm= Jvm_singleton::get();
    context->nesting_level= 1;
    context->ref_count= 1;
    context->java_context= context->jvm->attach();
  }
  else
  {
    context->nesting_level++;
    context->ref_count++;
  }
  handle->context= context;
  
  if (!handle->invoker)
  {
    Jobject_wrapper jw_function_descriptor(context->java_context,
                                           handle->jo_function_descriptor);
    jobject jo_callback= context->java_context->new_java_object(
                          "com/mysql/udf/NativeUDFCallback", 
			  (unsigned long) psm_context);
    if (!jo_callback)
	  goto err;
    Jobject_wrapper jw_callback(context->java_context, jo_callback);
    jw_callback.set_class_name("com/mysql/udf/UDFCallback");
    
    handle->invoker= context->java_context->new_java_object(
                         "com/mysql/udf/Invoker",
                         &jw_function_descriptor, 
                         &jw_callback);
    if (!handle->invoker)
	  goto err;
    context->java_context->call_void_method(handle->invoker, "init");
    context->java_context->delete_global_reference(jo_callback);  
  }

  context->java_context->call_void_method(handle->invoker, "exec");
  context->nesting_level--; 
  error= 0;

err:
  if (context->ref_count != 1)
  {
    context->ref_count--;
    handle->context= NULL;
  }
  
  return error;
}

static int java_udf_release(MYSQL_PSM_ROUTINE handle)
{
  Java_context *java_context= handle->context ?
	  handle->context->java_context : Jvm_singleton::get()->attach();

  java_context->delete_global_reference(handle->invoker);
  java_context->delete_global_reference(handle->jo_function_descriptor);
 
  if (!handle->context)
    delete java_context;
  else
  if (!(--handle->context->ref_count))
  {
    delete java_context;
    THDVAR(handle->context->thd, context)= NULL;
    delete handle->context;
  }
  
  free(handle);
  return 0;
};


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
  {"jvm_version", "", SHOW_CHAR},
  {0,0,SHOW_UNDEF}
};

/*
  Plugin system variables.
*/

static MYSQL_SYSVAR_STR(config_file, jvm_options_file,
  PLUGIN_VAR_READONLY, "Configuration file for Java virtual machine",
  NULL, NULL, "jvm_options.cnf");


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

