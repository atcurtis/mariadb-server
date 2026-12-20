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

#ifndef JAVA_CALL_INCLUDED
#define JAVA_CALL_INCLUDED

#include <jni.h>
#include <mysql/plugin_psm.h>
#include "native_jvm.h"

/*
  Something which a session has Java do. The thread of the session is attached
  to the virtual machine as long as the object exists, and a routine which does
  not end is stopped if the session is killed.
*/

class Java_call
{
  Java_thread m_thread;
  MYSQL_THD m_thd;
  jobject m_java_thread;        // NULL if it is not watched
  ulonglong m_next_stop;        // milliseconds
  bool m_stopped;
  Java_call *m_next, **m_prev;

  friend void watch_calls(JNIEnv *env);
public:
  MYSQL_PSM_CONTEXT context;    // NULL if no routine is running
  bool failed;                  // a callback, so the session has the error

  /* A cleanup gets some time also in a session which was killed */
  Java_call(const Native_jvm &jvm, MYSQL_THD thd, MYSQL_PSM_CONTEXT context,
            bool is_cleanup= false);
  ~Java_call();

  /* NULL if the thread could not be attached */
  JNIEnv *env() const { return m_thread.env(); }
  /* From now on it is not stopped any more. Returns true if it was. */
  bool end();
};

/*
  Forbid Java to end the process, and start the thread which watches the calls.
  Returns true for an error, maybe with an exception.
*/
bool init_java_calls(JNIEnv *env, const Native_jvm &jvm);

#endif /* JAVA_CALL_INCLUDED */
