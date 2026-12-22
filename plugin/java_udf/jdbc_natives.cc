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

#include <my_global.h>
#include <mysql.h>
#include <mysql_version.h>
#include <mysql/plugin_psm.h>
#include <string>
#include "native_jvm.h"
#include "java_call.h"
#include "jdbc_natives.h"

#define JDBC "org/mariadb/psm/jdbc/"

static thread_local Java_call *jdbc_call;

Jdbc_routine_scope::Jdbc_routine_scope(Java_call *call)
  :m_saved(jdbc_call)
{
  jdbc_call= call;
}

Jdbc_routine_scope::~Jdbc_routine_scope()
{
  jdbc_call= m_saved;
}

/* The context of the routine running on this thread, or NULL */
static MYSQL_PSM_CONTEXT routine_context()
{
  return jdbc_call ? jdbc_call->context : NULL;
}

static jlong JNICALL jdbc_connection_id(JNIEnv *, jobject)
{
  MYSQL_PSM_CONTEXT context= routine_context();
  return context ? (jlong) context->connection_id : -1;
}

/* What Connector/J takes for MariaDB, as the server says it in a greeting */
static jstring JNICALL jdbc_version(JNIEnv *env, jobject)
{
  return env->NewStringUTF("5.5.5-" MYSQL_SERVER_VERSION);
}

static jint JNICALL jdbc_status(JNIEnv *, jobject)
{
  MYSQL_PSM_CONTEXT context= routine_context();
  return context ? (jint) context->cb->session_status(context) : -1;
}

static jlong JNICALL jdbc_open(JNIEnv *, jobject, jlong flags, jint collation)
{
  MYSQL_PSM_CONTEXT context= routine_context();
  MYSQL_PSM_SQL sql;
  if (!context ||
      context->cb->sql_open(context, (unsigned long long) flags,
                            (unsigned int) collation, &sql))
    return -1;
  return (jlong) sql;
}

static jbyteArray JNICALL jdbc_command(JNIEnv *env, jobject, jlong sql,
                                       jbyteArray packet)
{
  MYSQL_PSM_CONTEXT context= routine_context();
  if (!context || !packet)
    return NULL;
  jsize length= env->GetArrayLength(packet);
  std::string bytes((size_t) length, '\0');
  env->GetByteArrayRegion(packet, 0, length, (jbyte *) &bytes[0]);
  const unsigned char *reply;
  size_t reply_length;
  if (context->cb->sql_command(context, (MYSQL_PSM_SQL) sql,
                               (const unsigned char *) bytes.data(),
                               bytes.size(), &reply, &reply_length))
    return NULL;
  /* The reply is valid until the next command: copied now */
  jbyteArray result= env->NewByteArray((jsize) reply_length);
  if (result && reply_length)
    env->SetByteArrayRegion(result, 0, (jsize) reply_length,
                            (const jbyte *) reply);
  return result;
}

static void JNICALL jdbc_close(JNIEnv *, jobject, jlong sql)
{
  MYSQL_PSM_CONTEXT context= routine_context();
  if (context)
    context->cb->sql_close(context, (MYSQL_PSM_SQL) sql);
}

static const JNINativeMethod jdbc_methods[]=
{
  { const_cast<char*>("connectionId"), const_cast<char*>("()J"),
    (void *) jdbc_connection_id },
  { const_cast<char*>("version"), const_cast<char*>("()Ljava/lang/String;"),
    (void *) jdbc_version },
  { const_cast<char*>("status"), const_cast<char*>("()I"),
    (void *) jdbc_status },
  { const_cast<char*>("open"), const_cast<char*>("(JI)J"),
    (void *) jdbc_open },
  { const_cast<char*>("command"), const_cast<char*>("(J[B)[B"),
    (void *) jdbc_command },
  { const_cast<char*>("close"), const_cast<char*>("(J)V"),
    (void *) jdbc_close }
};

bool jdbc_register_natives(JNIEnv *env)
{
  jclass session, driver;
  jmethodID do_register;
  if (!(session= env->FindClass(JDBC "NativeSession")) ||
      env->RegisterNatives(session, jdbc_methods,
                           array_elements(jdbc_methods)) != JNI_OK ||
      !(driver= env->FindClass(JDBC "DefaultDriver")) ||
      !(do_register= env->GetStaticMethodID(driver, "register", "()V")))
    return true;
  env->CallStaticVoidMethod(driver, do_register);
  return env->ExceptionCheck();
}
