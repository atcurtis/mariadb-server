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

#ifndef NATIVE_JVM_INCLUDED
#define NATIVE_JVM_INCLUDED

#include <jni.h>

/*
  The Java virtual machine of the process. There can be only one, and it can
  not be started again after it has ended, so it stays until the process ends.
*/

class Native_jvm
{
  JavaVM *m_jvm;
  bool m_is_foreign;
public:
  Native_jvm() : m_jvm(NULL), m_is_foreign(false) { }

  /*
    Use the virtual machine which the process has already, or start one with
    the options of a file, one in each line. Returns true for an error, which
    is written to message.
  */
  bool start(const char *library, const char *options_file, char *message,
             size_t message_size);
  bool is_running() const { return m_jvm != NULL; }
  /* It was started by something else, with other options */
  bool is_foreign() const { return m_is_foreign; }
  JavaVM *vm() const { return m_jvm; }
};


/*
  Makes the current thread known to the virtual machine, as long as the object
  exists. Not longer, because the virtual machine protects pages at the end of
  the stack of such a thread, where the server may want to go.
*/

class Java_thread
{
  JavaVM *m_jvm;
  JNIEnv *m_env;
  bool m_attached, m_has_frame;
public:
  explicit Java_thread(const Native_jvm &jvm);
  ~Java_thread();
  /* NULL if it was not possible, for example with too little stack left */
  JNIEnv *env() const { return m_env; }
};

#endif /* NATIVE_JVM_INCLUDED */
