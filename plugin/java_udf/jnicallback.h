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

#ifndef JNICALLBACK_INCLUDED
#define JNICALLBACK_INCLUDED

#include <jni.h>
#include <mysql/plugin_psm.h>
#include <string>

/* A running routine. Its address is the "that" of NativeUDFCallback */

struct Java_call
{
  MYSQL_PSM_CONTEXT context;
  bool failed;                  // a callback, so the session has the error
};

/* The native methods of com.mysql.udf.NativeUDFCallback */
bool register_callbacks(JNIEnv *env, jclass callback_class);

/* Returns NULL with an exception for an error */
jstring new_java_string(JNIEnv *env, const char *str, size_t length,
                        const struct charset_info_st *cs);
jstring new_java_string_utf8(JNIEnv *env, const char *str, size_t length);

/* Returns true with an exception for an error */
bool get_utf8_text(JNIEnv *env, jstring value, std::string *text);

#endif /* JNICALLBACK_INCLUDED */
