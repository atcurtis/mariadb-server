/* Copyright (C) 2007 MySQL AB
   Copyright (c) 2026 Antony T Curtis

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
#include <m_ctype.h>
#include <my_sys.h>
#include <mysqld_error.h>
#include <mysql.h>
#include <mysql/plugin_psm.h>
#include <mutex>
#include <string>
#include <unistd.h>
#include "native_jvm.h"
#include "java_call.h"
#include "jnicallback.h"
#include "jdbc_natives.h"

#define UDF "com/mysql/udf/"
#define LIBRARY "org/mariadb/psm/library/"

struct st_mysql_psmroutine
{
  jobject descriptor;           // FunctionDescriptor
  jobject invoker;              // Invoker, NULL until the first call
};

static char *java_library;
static char *java_config_file;
static char *java_class_path_dirs;
static char java_vm_version[64];

static Native_jvm jvm;

/* What the plugin uses of the Java part. All stays until the process ends */
static struct
{
  jobject module;
  jmethodID find;
  jclass callback;
  jmethodID new_callback;
  jclass invoker;
  jmethodID new_invoker, init, reset, exec, fini;
  jclass exception;
  jmethodID describe, to_string;
  jclass libraries;
  jmethodID init_libraries, load_library, library_notes, has_library,
            shutdown_libraries;
  jclass loaders;
  jmethodID release_loader, loader_of;
  jclass string;
} java;


/* Text of the exception which was thrown, and it is gone */

static std::string get_exception(JNIEnv *env)
{
  jthrowable exception= env->ExceptionOccurred();
  std::string message;

  if (exception)
  {
    jstring text= NULL;
    env->ExceptionClear();
    if (java.describe)
      text= (jstring) env->CallStaticObjectMethod(java.exception,
                                                  java.describe, exception);
    else if (java.to_string)
      text= (jstring) env->CallObjectMethod(exception, java.to_string);
    if (env->ExceptionCheck())
      env->ExceptionClear();
    else if (text && get_utf8_text(env, text, &message))
      env->ExceptionClear();
  }
  /* The server wants no line end there */
  message.resize(message.find_last_not_of(" \t\r\n") + 1);
  if (message.empty())
    message= "unknown error";
  return message;
}


static void report_error(const char *message)
{
  my_printf_error(ER_ERROR_WHEN_EXECUTING_COMMAND, "Java: %s", MYF(0),
                  message);
}


static jclass find_class(JNIEnv *env, const char *name)
{
  jclass local= env->FindClass(name);
  return local ? (jclass) env->NewGlobalRef(local) : NULL;
}


/*
  Where the libraries are kept, where their jars may be, from the server's
  psm_cache_dir and psm_library_dir and java_class_path_dirs; in the
  server, the copies a process gone left are removed. Returns true with an
  exception for an error.
*/

static bool init_libraries(JNIEnv *env)
{
  const char *dirs[]= { psm_cache_dir(), psm_library_dir(),
                        java_class_path_dirs };
  jstring text[3];

  for (int i= 0; i < 3; i++)
    if (!(text[i]= new_java_string_utf8(env, dirs[i], strlen(dirs[i]))))
      return true;
  env->CallStaticVoidMethod(java.libraries, java.init_libraries, text[0],
                            text[1], text[2], (jboolean) psm_in_fence());
  return env->ExceptionCheck();
}


/* Returns true with an exception if something is not there */

static bool find_java_part(JNIEnv *env)
{
  jclass object, module;
  jmethodID new_module;
  jobject local;

  return
    !(object= env->FindClass("java/lang/Object")) ||
    !(java.to_string= env->GetMethodID(object, "toString",
                                       "()Ljava/lang/String;")) ||
    !(java.exception= find_class(env, UDF "UDFException")) ||
    !(java.describe= env->GetStaticMethodID(java.exception, "describe",
                                            "(Ljava/lang/Throwable;)"
                                            "Ljava/lang/String;")) ||
    !(java.callback= find_class(env, UDF "NativeUDFCallback")) ||
    !(java.new_callback= env->GetMethodID(java.callback, "<init>", "(J)V")) ||
    register_callbacks(env, java.callback) ||
    !(java.invoker= find_class(env, UDF "Invoker")) ||
    !(java.new_invoker= env->GetMethodID(java.invoker, "<init>",
                                         "(L" UDF "FunctionDescriptor;"
                                         "L" UDF "UDFCallback;)V")) ||
    !(java.init= env->GetMethodID(java.invoker, "init", "()V")) ||
    !(java.reset= env->GetMethodID(java.invoker, "reset",
                                   "(L" UDF "UDFCallback;)V")) ||
    !(java.exec= env->GetMethodID(java.invoker, "exec", "()V")) ||
    !(java.fini= env->GetMethodID(java.invoker, "fini", "()V")) ||
    !(java.libraries= find_class(env, LIBRARY "Libraries")) ||
    !(java.init_libraries= env->GetStaticMethodID(java.libraries, "init",
                                                  "(Ljava/lang/String;"
                                                  "Ljava/lang/String;"
                                                  "Ljava/lang/String;Z)V")) ||
    !(java.shutdown_libraries= env->GetStaticMethodID(java.libraries,
                                                      "shutdown", "()V")) ||
    !(java.load_library= env->GetStaticMethodID(java.libraries, "load",
                                                "(ILjava/lang/String;"
                                                "Ljava/lang/String;Z"
                                                "Ljava/lang/String;"
                                                "Ljava/lang/String;)"
                                                "Ljava/lang/String;")) ||
    !(java.library_notes= env->GetStaticMethodID(java.libraries, "notes",
                                                 "()[Ljava/lang/String;")) ||
    !(module= env->FindClass(UDF "UDFModule")) ||
    !(java.find= env->GetMethodID(module, "find", "(Ljava/lang/String;"
                                  "[Ljava/lang/String;)"
                                  "L" UDF "FunctionDescriptor;")) ||
    !(java.string= find_class(env, "java/lang/String")) ||
    !(java.has_library= env->GetStaticMethodID(java.libraries, "has",
                                               "(Ljava/lang/String;"
                                               "Ljava/lang/String;"
                                               "Ljava/lang/String;)Z")) ||
    !(java.loaders= find_class(env, LIBRARY "LibraryLoaders")) ||
    !(java.release_loader= env->GetStaticMethodID(java.loaders, "release",
                                                  "(Ljava/lang/ClassLoader;)V"))
    ||
    !(java.loader_of= env->GetMethodID(env->FindClass(UDF "FunctionDescriptor"),
                                       "loader",
                                       "()Ljava/lang/ClassLoader;")) ||
    !(new_module= env->GetMethodID(module, "<init>", "()V")) ||
    !(local= env->NewObject(module, new_module)) ||
    init_java_calls(env, jvm) ||
    jdbc_register_natives(env) ||
    init_libraries(env) ||
    !(java.module= env->NewGlobalRef(local));
}


static void find_version(JNIEnv *env)
{
  jclass system= env->FindClass("java/lang/System");
  jmethodID get= system ?
    env->GetStaticMethodID(system, "getProperty",
                           "(Ljava/lang/String;)Ljava/lang/String;") : NULL;
  jstring name= get ? env->NewStringUTF("java.vm.version") : NULL;
  jstring value= name ?
    (jstring) env->CallStaticObjectMethod(system, get, name) : NULL;
  std::string text;

  env->ExceptionClear();
  if (value && !get_utf8_text(env, value, &text))
    snprintf(java_vm_version, sizeof(java_vm_version), "%s", text.c_str());
}


/*
  The virtual machine and the classes of this plugin, once in the process:
  the first lookup starts them, so that a server whose Java routines all run
  fenced has none. Returns true for an error, which is reported.
*/
static std::mutex start_mutex;

static bool java_start()
{
  char message[FN_REFLEN + 200];
  std::lock_guard<std::mutex> lock(start_mutex);

  if (java.module)
    return false;
  /* This library stays in memory, and so does the virtual machine */
  if (!jvm.is_running() &&
      jvm.start(java_library, java_config_file, message, sizeof(message)))
  {
    my_printf_error(ER_CANT_INITIALIZE_UDF, "Java: %s", MYF(0), message);
    return true;
  }
  if (jvm.is_foreign())
    my_printf_error(ER_CANT_INITIALIZE_UDF, "Java: another plugin has started "
                    "the virtual machine, so java_config_file is not used",
                    MYF(ME_WARNING));

  Java_thread thread(jvm);
  JNIEnv *env= thread.env();
  if (!env)
  {
    my_printf_error(ER_CANT_INITIALIZE_UDF, "Java: can not attach a thread",
                    MYF(0));
    return true;
  }
  if (find_java_part(env))
  {
    my_printf_error(ER_CANT_INITIALIZE_UDF, "Java: %s", MYF(0),
                    get_exception(env).c_str());
    return true;
  }
  find_version(env);
  return false;
}


/*
  A fence process starts the virtual machine now, as it runs only Java. The
  server starts it at the first lookup, and checks now only what it can
  without it: that the files named by java_library and java_config_file are
  there.
*/
static int java_udf_init(void *arg __attribute__((unused)))
{
  if (psm_in_fence())
    return java_start();
  if (strchr(java_library, '/') && access(java_library, R_OK))
  {
    my_printf_error(ER_CANT_INITIALIZE_UDF, "Java: can not read java_library "
                    "'%s'", MYF(0), java_library);
    return 1;
  }
  if (access(java_config_file, R_OK))
  {
    my_printf_error(ER_CANT_INITIALIZE_UDF, "Java: can not read "
                    "java_config_file '%s'", MYF(0), java_config_file);
    return 1;
  }
  return 0;
}


/*
  The copies of libraries this process holds are let go, so that others
  can remove them; the virtual machine itself stays, as at any time.
*/
static int java_udf_deinit(void *arg __attribute__((unused)))
{
  if (!jvm.is_running() || !java.libraries)
    return 0;
  Java_thread thread(jvm);
  if (JNIEnv *env= thread.env())
  {
    env->CallStaticVoidMethod(java.libraries, java.shutdown_libraries);
    if (env->ExceptionCheck())
      env->ExceptionClear();
  }
  return 0;
}


static int java_udf_release(MYSQL_THD thd, MYSQL_PSM_ROUTINE handle)
{
  Java_call call(jvm, thd, NULL, true);
  if (JNIEnv *env= call.env())
  {
    if (handle->invoker)
    {
      env->CallVoidMethod(handle->invoker, java.fini);
      env->ExceptionClear();
      env->DeleteGlobalRef(handle->invoker);
    }
    jobject loader= env->CallObjectMethod(handle->descriptor, java.loader_of);
    if (!env->ExceptionCheck())
      env->CallStaticVoidMethod(java.loaders, java.release_loader, loader);
    env->ExceptionClear();
    env->DeleteGlobalRef(handle->descriptor);
  }
  delete handle;
  return 0;
}


/*
  A library of USING without a copy of its version, as when the cache was
  emptied or the copy is of an older definition, is asked of the server and
  loaded. Returns true for an error, which is reported, or with
  an exception.
*/
static bool library_loaded(JNIEnv *env, MYSQL_THD thd,
                           const struct st_mysql_psm_using *lib,
                           jstring db, jstring name)
{
  struct st_mysql_psm_library library;
  jstring body, version, failure;
  std::string message;

  if (!(version= new_java_string_utf8(env, lib->version,
                                      lib->version_length)))
    return true;
  jboolean has= env->CallStaticBooleanMethod(java.libraries,
                                             java.has_library, db, name,
                                             version);
  if (env->ExceptionCheck())
    return true;
  if (has)
    return false;
  switch (psm_library(thd, lib->db, lib->db_length, lib->name,
                      lib->name_length, &library)) {
  case 0:
    break;
  case 1:
    my_printf_error(ER_ERROR_WHEN_EXECUTING_COMMAND,
                    "Java: LIBRARY %.*s.%.*s does not exist", MYF(0),
                    (int) lib->db_length, lib->db, (int) lib->name_length,
                    lib->name);
    return true;
  default:
    return true;
  }
  if (!(body= new_java_string_utf8(env, library.body,
                                   library.body_length)) ||
      !(version= new_java_string_utf8(env, library.version,
                                      library.version_length)))
    return true;
  failure= (jstring) env->CallStaticObjectMethod(java.libraries,
                                                 java.load_library,
                                                 (jint) PSM_LIBRARY_OPTIMIZE,
                                                 db, name,
                                                 (jboolean) library.external,
                                                 body, version);
  if (env->ExceptionCheck() || !failure)
    return env->ExceptionCheck();
  if (get_utf8_text(env, failure, &message))
    return true;
  report_error(message.c_str());
  return true;
}


/*
  The libraries of USING, in order, as db + "\0" + name + "\0" + version,
  each loaded here.
  NULL for an error, which is reported, or with an exception.
*/
static jobjectArray library_keys(JNIEnv *env, MYSQL_THD thd,
                                 const struct st_mysql_psm_using *libs,
                                 int lib_count)
{
  jobjectArray keys= env->NewObjectArray(lib_count, java.string, NULL);
  std::string key;

  for (int i= 0; keys && i < lib_count; i++)
  {
    const struct st_mysql_psm_using *lib= libs + i;
    jstring db= new_java_string_utf8(env, lib->db, lib->db_length);
    jstring name= db ? new_java_string_utf8(env, lib->name,
                                            lib->name_length) : NULL;
    if (!name || library_loaded(env, thd, lib, db, name))
      return NULL;
    key.assign(lib->db, lib->db_length);
    key.push_back('\0');
    key.append(lib->name, lib->name_length);
    key.push_back('\0');
    key.append(lib->version, lib->version_length);
    jstring text= new_java_string_utf8(env, key.data(), key.size());
    if (!text)
      return NULL;
    env->SetObjectArrayElement(keys, i, text);
    env->DeleteLocalRef(db);
    env->DeleteLocalRef(name);
    env->DeleteLocalRef(text);
  }
  return keys;
}


static int java_udf_find(MYSQL_THD thd, MYSQL_PSM_ROUTINE *handle,
                         const char *name, size_t name_length,
                         const struct st_mysql_psm_param *params __attribute__((unused)),
                         int param_count __attribute__((unused)),
                         const struct st_mysql_psm_using *libs,
                         int lib_count)
{
  if (java_start())
    return -1;
  Java_call call(jvm, thd, NULL);
  JNIEnv *env= call.env();
  jstring text;
  jobjectArray keys;
  jobject descriptor= NULL;

  if (!env)
  {
    report_error("can not attach the thread");
    return -1;
  }
  if (!(keys= library_keys(env, thd, libs, lib_count)))
  {
    if (env->ExceptionCheck())
    {
      std::string message= get_exception(env);
      if (!call.end())
        report_error(message.c_str());
    }
    return -1;
  }
  /* The name is in utf8mb4, whose functions a plugin can not use */
  if ((text= new_java_string_utf8(env, name, name_length)))
    descriptor= env->CallObjectMethod(java.module, java.find, text, keys);
  if (env->ExceptionCheck() || !descriptor ||
      !(descriptor= env->NewGlobalRef(descriptor)))
  {
    /* The text comes from the routine, so it must be possible to stop that */
    std::string message= get_exception(env);
    if (!call.end())
      report_error(message.c_str());
    return -1;
  }
  *handle= new st_mysql_psmroutine;
  (*handle)->descriptor= descriptor;
  (*handle)->invoker= NULL;
  return 0;
}


/* The warnings of the load which succeeded, for OPTIMIZE LIBRARY's rows */

static void report_notes(JNIEnv *env)
{
  jobjectArray notes= (jobjectArray)
    env->CallStaticObjectMethod(java.libraries, java.library_notes);
  jsize count= notes && !env->ExceptionCheck() ?
    env->GetArrayLength(notes) : 0;
  std::string text;

  for (jsize i= 0; i < count; i++)
  {
    jstring note= (jstring) env->GetObjectArrayElement(notes, i);
    if (note && !get_utf8_text(env, note, &text))
      my_printf_error(ER_UNKNOWN_ERROR, "Java: %s", MYF(ME_WARNING),
                      text.c_str());
    if (note)
      env->DeleteLocalRef(note);
  }
  env->ExceptionClear();
}


/*
  load_library(): the jar of an EXTERNAL NAME, which the server gives by its
  full path, and the jars its Class-Path names are copied into the library's
  tree, or the tree goes. A failed load leaves the tree as it was.
*/
static int java_udf_load_library(MYSQL_THD thd, enum enum_psm_library_op op,
                                 const struct st_mysql_psm_library *library)
{
  if (java_start())
    return 1;
  /* A drop gets some time also in a session which was killed */
  Java_call call(jvm, thd, NULL, op == PSM_LIBRARY_DROP);
  JNIEnv *env= call.env();
  jstring db, name, body, version, failure= NULL;
  std::string message;

  if (!env)
  {
    report_error("can not attach the thread");
    return 1;
  }
  if ((db= new_java_string_utf8(env, library->db, library->db_length)) &&
      (name= new_java_string_utf8(env, library->name,
                                  library->name_length)) &&
      (body= new_java_string_utf8(env, library->body,
                                  library->body_length)) &&
      (version= new_java_string_utf8(env, library->version,
                                     library->version_length)))
    failure= (jstring) env->CallStaticObjectMethod(java.libraries,
                                                   java.load_library,
                                                   (jint) op, db, name,
                                                   (jboolean) library->external,
                                                   body, version);
  if (env->ExceptionCheck())
    message= get_exception(env);
  else if (failure && get_utf8_text(env, failure, &message))
    message= get_exception(env);
  else if (!failure)
  {
    report_notes(env);
    return call.end();
  }
  if (!call.end())
    report_error(message.c_str());
  return 1;
}


/* Returns true with an exception for an error */

static bool call_routine(JNIEnv *env, MYSQL_PSM_ROUTINE handle,
                         Java_call *call)
{
  jobject callback= env->NewObject(java.callback, java.new_callback,
                                   (jlong) (intptr) call);
  if (!callback)
    return true;
  if (!handle->invoker)
  {
    jobject invoker= env->NewObject(java.invoker, java.new_invoker,
                                    handle->descriptor, callback);
    if (env->ExceptionCheck() || !invoker)
      return true;
    env->CallVoidMethod(invoker, java.init);
    if (env->ExceptionCheck() ||
        !(handle->invoker= env->NewGlobalRef(invoker)))
      return true;
  }
  else
    env->CallVoidMethod(handle->invoker, java.reset, callback);
  if (!env->ExceptionCheck())
    env->CallVoidMethod(handle->invoker, java.exec);
  return env->ExceptionCheck();
}


static int java_udf_execute(MYSQL_PSM_ROUTINE handle,
                            MYSQL_PSM_CONTEXT context)
{
  Java_call call(jvm, context->thd, context);
  JNIEnv *env= call.env();
  if (!env)
  {
    report_error("can not attach the thread");
    return 1;
  }
  bool error;
  {
    /* Its SQL, through jdbc:default:connection, is on this thread */
    Jdbc_routine_scope routine(&call);
    error= call_routine(env, handle, &call);
  }
  std::string message;
  /* The text comes from the routine, so it must be possible to stop that */
  if (error && !call.failed)
    message= get_exception(env);
  /* The server reports it if the session was killed */
  if (!call.end() && error && !call.failed)
    report_error(message.c_str());
  env->ExceptionClear();
  return error || call.failed;
}


/*
  Plugin type-specific descriptor
*/

static struct st_mysql_psmlanguage java_udf_descriptor=
{
  MariaDB_PSM_INTERFACE_VERSION,    /* interface version            */
  NULL,                             /* language: the plugin's name  */
  PSM_FLAGS_FENCE_SUPPORTED,        /* psm_flags                    */
  java_udf_find,                    /* function resolution function */
  NULL,                             /* compile: no javac inside     */
  java_udf_load_library,            /* load_library                 */
  java_udf_release,                 /* function release function   */
  java_udf_execute,                 /* execute function */
  NULL,                             /* close session function       */
  NULL                              /* SQL hook                     */
};

static struct st_mysql_show_var java_udf_status[]=
{
  {"java_vm_version", (char*) java_vm_version, SHOW_CHAR},
  {0,0,SHOW_UNDEF}
};

static MYSQL_SYSVAR_STR(library, java_library, PLUGIN_VAR_READONLY,
  "The library with the Java virtual machine, libjvm",
  NULL, NULL, DEFAULT_JAVA_LIBRARY);

static MYSQL_SYSVAR_STR(config_file, java_config_file, PLUGIN_VAR_READONLY,
  "File with the options of the Java virtual machine, one in each line",
  NULL, NULL, DEFAULT_JVM_OPTIONS_FILE);

static MYSQL_SYSVAR_STR(class_path_dirs, java_class_path_dirs,
  PLUGIN_VAR_READONLY,
  "Directories, separated by ':', outside psm_library_dir in which a jar "
  "named by the Class-Path of a library's jar may be. The entry names the "
  "jar there: the directories are not searched",
  NULL, NULL, "");

static struct st_mysql_sys_var *java_udf_variables[]=
{
  MYSQL_SYSVAR(library),
  MYSQL_SYSVAR(config_file),
  MYSQL_SYSVAR(class_path_dirs),
  NULL
};

/*
  Plugin library descriptor
*/

maria_declare_plugin(java)
{
  MariaDB_PSM_PLUGIN,       /* type                            */
  &java_udf_descriptor,     /* descriptor                      */
  "Java",                   /* name                            */
  "Antony T Curtis, Eric Herman", /* author                    */
  "Java External Routines", /* description                     */
  PLUGIN_LICENSE_GPL,
  java_udf_init,            /* init function (when loaded)     */
  java_udf_deinit,          /* deinit function (when unloaded) */
  0x0100,                   /* version                         */
  java_udf_status,          /* status variables                */
  java_udf_variables,       /* system variables                */
  "1.0",
  MariaDB_PLUGIN_MATURITY_EXPERIMENTAL
}
maria_declare_plugin_end;
