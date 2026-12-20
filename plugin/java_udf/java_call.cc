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
   Foundation, Inc., 31 Milk Street, # 960789, Boston, MA 02196  USA */

#include <my_global.h>
#include <pthread.h>
#include <signal.h>
#include <time.h>
#include <jvmti.h>
#include <mysql/plugin.h>
#include "java_call.h"

/* How often to look for killed sessions, and when to try it again */
static const uint LOOK_INTERVAL= 100, STOP_INTERVAL= 1000;

static jvmtiEnv *jvmti;
static jthrowable killed_error;         // com.mysql.udf.KilledError

static pthread_mutex_t calls_mutex= PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t calls_cond= PTHREAD_COND_INITIALIZER;
static Java_call *calls;


static ulonglong milliseconds()
{
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (ulonglong) now.tv_sec * 1000 + now.tv_nsec / 1000000;
}


Java_call::Java_call(const Native_jvm &jvm, MYSQL_THD thd,
                     MYSQL_PSM_CONTEXT context_arg, bool is_cleanup)
 :m_thread(jvm), m_thd(thd), m_java_thread(NULL), m_next_stop(0),
  m_stopped(false), m_next(NULL), m_prev(NULL), context(context_arg),
  failed(false)
{
  jthread thread;
  if (!env() || jvmti->GetCurrentThread(&thread) != JVMTI_ERROR_NONE)
    return;
  m_java_thread= env()->NewGlobalRef(thread);
  env()->DeleteLocalRef(thread);
  if (!m_java_thread)
    return;
  if (is_cleanup)
    m_next_stop= milliseconds() + STOP_INTERVAL;

  pthread_mutex_lock(&calls_mutex);
  if ((m_next= calls))
    m_next->m_prev= &m_next;
  else
    pthread_cond_signal(&calls_cond);
  m_prev= &calls;
  calls= this;
  pthread_mutex_unlock(&calls_mutex);
}


bool Java_call::end()
{
  if (!m_java_thread)
    return m_stopped;

  pthread_mutex_lock(&calls_mutex);
  if ((*m_prev= m_next))
    m_next->m_prev= m_prev;
  pthread_mutex_unlock(&calls_mutex);

  env()->DeleteGlobalRef(m_java_thread);
  m_java_thread= NULL;

  if (m_stopped)
  {
    /*
      The error may have been sent after the routine had returned. It comes out
      of the next call into Java, so make one which does not matter.
    */
    env()->ExceptionClear();
    jclass system= env()->FindClass("java/lang/System");
    jmethodID nano_time= system ?
      env()->GetStaticMethodID(system, "nanoTime", "()J") : NULL;
    if (nano_time)
      env()->CallStaticLongMethod(system, nano_time);
    env()->ExceptionClear();
  }
  return m_stopped;
}


Java_call::~Java_call()
{
  end();
}


/* One look at the calls, with the mutex locked */

void watch_calls(JNIEnv *env)
{
  ulonglong now= milliseconds();
  for (Java_call *call= calls; call; call= call->m_next)
  {
    if (now < call->m_next_stop ||
        thd_kill_level(call->m_thd) == THD_IS_NOT_KILLED)
      continue;
    /* The routine can catch it, so this may happen more than once */
    if (jvmti->StopThread(call->m_java_thread, killed_error) ==
        JVMTI_ERROR_NONE)
      call->m_stopped= true;
    call->m_next_stop= now + STOP_INTERVAL;
  }
}


static void *watch_thread(void *arg)
{
  const Native_jvm *jvm= static_cast<const Native_jvm*>(arg);
  Java_thread thread(*jvm);

  if (!thread.env())
    return NULL;
  pthread_mutex_lock(&calls_mutex);
  for (;;)
  {
    while (!calls)
      pthread_cond_wait(&calls_cond, &calls_mutex);
    pthread_mutex_unlock(&calls_mutex);
    struct timespec interval= { 0, LOOK_INTERVAL * 1000000L };
    nanosleep(&interval, NULL);
    pthread_mutex_lock(&calls_mutex);
    watch_calls(thread.env());
  }
  return NULL;
}


/* Instead of the native methods of java.lang.Shutdown */

static void JNICALL refuse_exit(JNIEnv *env)
{
  if (jclass exception= env->FindClass("java/lang/SecurityException"))
    env->ThrowNew(exception, "A routine can not end the server");
}

static void JNICALL before_halt(JNIEnv *env, jclass) { refuse_exit(env); }
static void JNICALL halt0(JNIEnv *env, jclass, jint) { refuse_exit(env); }

static const JNINativeMethod shutdown_methods[]=
{
  /* Before the shutdown hooks run, and instead of the exit */
  { const_cast<char*>("beforeHalt"), const_cast<char*>("()V"),
    (void *) before_halt },
  { const_cast<char*>("halt0"), const_cast<char*>("(I)V"), (void *) halt0 }
};


bool init_java_calls(JNIEnv *env, const Native_jvm &jvm)
{
  jvmtiCapabilities capabilities;
  jclass shutdown, error;
  jmethodID new_error;
  jobject local;
  pthread_attr_t attr;
  pthread_t thread;
  sigset_t all, old;

  if (!(shutdown= env->FindClass("java/lang/Shutdown")) ||
      env->RegisterNatives(shutdown, shutdown_methods,
                           array_elements(shutdown_methods)) != JNI_OK ||
      !(error= env->FindClass("com/mysql/udf/KilledError")) ||
      !(new_error= env->GetMethodID(error, "<init>", "()V")) ||
      !(local= env->NewObject(error, new_error)) ||
      !(killed_error= (jthrowable) env->NewGlobalRef(local)))
    return true;

  memset(&capabilities, 0, sizeof(capabilities));
  capabilities.can_signal_thread= 1;
  if (jvm.vm()->GetEnv((void **) &jvmti, JVMTI_VERSION_11) != JNI_OK ||
      jvmti->AddCapabilities(&capabilities) != JVMTI_ERROR_NONE)
    return true;

  /* The thread is never ended. The signals are for those of the server. */
  sigfillset(&all);
  pthread_sigmask(SIG_SETMASK, &all, &old);
  pthread_attr_init(&attr);
  pthread_attr_setstacksize(&attr, 1024 * 1024);
  pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
  int res= pthread_create(&thread, &attr, watch_thread,
                          const_cast<Native_jvm*>(&jvm));
  pthread_attr_destroy(&attr);
  pthread_sigmask(SIG_SETMASK, &old, NULL);
  return res != 0;
}
