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
#include <my_pthread.h>
#include <locale.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>
#include "native_jvm.h"

typedef jint (JNICALL *Create_vm)(JavaVM **, void **, void *);
typedef jint (JNICALL *Get_vms)(JavaVM **, jsize, jsize *);

/*
  The thread which starts the virtual machine becomes its main thread, and
  needs more stack than a session has.
*/

struct Start_arguments
{
  Create_vm create;
  std::vector<std::string> options;
  JavaVM *jvm;
  jint result;
};


static void *start_thread(void *arg)
{
  Start_arguments *start= static_cast<Start_arguments*>(arg);
  JNIEnv* env;
  JavaVMInitArgs vm_args;
  std::vector<JavaVMOption> options(start->options.size());

  for (size_t i= 0; i < options.size(); i++)
  {
    options[i].optionString= const_cast<char*>(start->options[i].c_str());
    options[i].extraInfo= NULL;
  }
  /* Its threads inherit this: the signals are for those of the server */
  sigset_t all;
  sigfillset(&all);
  pthread_sigmask(SIG_SETMASK, &all, NULL);

  vm_args.version= JNI_VERSION_1_8;
  vm_args.options= options.data();
  vm_args.nOptions= (jint) options.size();
  vm_args.ignoreUnrecognized= JNI_FALSE;

  /* Java sets the locale of the process to that of the environment */
  const char *current= setlocale(LC_ALL, NULL);
  std::string locale(current ? current : "C");
  start->result= start->create(&start->jvm, (void **) &env, &vm_args);
  setlocale(LC_ALL, locale.c_str());
  if (start->result == JNI_OK)
    start->jvm->DetachCurrentThread();
  return NULL;
}


static bool read_options(const char *file_name,
                         std::vector<std::string> *options)
{
  FILE *file= fopen(file_name, "r");
  std::string line;
  int c;

  if (!file)
    return true;
  do
  {
    c= getc(file);
    if (c != EOF && c != '\n')
    {
      line+= (char) c;
      continue;
    }
    size_t end= line.find_last_not_of(" \t\r");
    line.resize(end == std::string::npos ? 0 : end + 1);
    if (!line.empty())
      options->push_back(line);
    line.clear();
  } while (c != EOF);
  bool error= ferror(file);
  fclose(file);
  return error;
}


bool Native_jvm::start(const char *library, const char *options_file,
                       char *message, size_t message_size)
{
  Start_arguments start;
  Get_vms get_vms;
  jsize count= 0;
  pthread_attr_t attr;
  pthread_t thread;
  void *handle;

  if (!(handle= dlopen(library, RTLD_NOW)))
  {
    snprintf(message, message_size, "%s", dlerror());
    return true;
  }
  get_vms= (Get_vms) dlsym(handle, "JNI_GetCreatedJavaVMs");
  start.create= (Create_vm) dlsym(handle, "JNI_CreateJavaVM");
  if (!get_vms || !start.create)
  {
    snprintf(message, message_size, "%s is not a Java virtual machine",
             library);
    dlclose(handle);
    return true;
  }

  if (get_vms(&m_jvm, 1, &count) == JNI_OK && count)
  {
    m_is_foreign= true;
    return false;
  }
  m_jvm= NULL;

  /* It warns of the replaced methods of java.lang.Shutdown */
  start.options.push_back("-Xlog:jni+resolve=error");
  if (read_options(options_file, &start.options))
  {
    snprintf(message, message_size, "can not read java_config_file '%s'",
             options_file);
    return true;
  }
  /* The signals belong to the server */
  start.options.push_back("-Xrs");

  pthread_attr_init(&attr);
  pthread_attr_setstacksize(&attr, 1024 * 1024);
  start.result= JNI_ERR;
  int error= pthread_create(&thread, &attr, start_thread, &start);
  pthread_attr_destroy(&attr);
  if (!error)
    pthread_join(thread, NULL);
  if (error || start.result != JNI_OK)
  {
    snprintf(message, message_size, "the virtual machine did not start with "
             "the options in '%s', error %d", options_file,
             error ? error : (int) start.result);
    return true;
  }
  m_jvm= start.jvm;
  return false;
}


Java_thread::Java_thread(const Native_jvm &jvm)
 :m_jvm(jvm.vm()), m_env(NULL), m_attached(false), m_has_frame(false)
{
  if (m_jvm->GetEnv((void **) &m_env, JNI_VERSION_1_8) == JNI_OK)
  {
    /* The CONNECT engine leaves its thread like this, maybe with an error */
    m_env->ExceptionClear();
    /* Only detaching frees local references, so do it here */
    if (m_env->PushLocalFrame(16) == JNI_OK)
      m_has_frame= true;
    else
    {
      m_env->ExceptionClear();
      m_env= NULL;
    }
    return;
  }
  m_env= NULL;
  if (m_jvm->AttachCurrentThreadAsDaemon((void **) &m_env, NULL) == JNI_OK)
    m_attached= true;
  else
    m_env= NULL;
}


Java_thread::~Java_thread()
{
  if (m_has_frame)
    m_env->PopLocalFrame(NULL);
  if (m_attached)
    m_jvm->DetachCurrentThread();
}
