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
#include <string>
#include "java_call.h"
#include "jnicallback.h"

#define BINARY_CHARSET_NUMBER 63

static inline Java_call *get_call(jlong that)
{ return reinterpret_cast<Java_call*>(that); }


/* The routine must not go on after a callback has failed */

static void check(JNIEnv *env, Java_call *call, int error)
{
  if (!error)
    return;
  call->failed= true;
  if (env->ExceptionCheck())
    return;
  if (jclass exception= env->FindClass("com/mysql/udf/UDFException"))
    env->ThrowNew(exception, "The server has refused this");
}


/*
  JNI has functions for UTF-8, but they know another one, with two bytes for NUL
  and six for a character outside of the BMP. So strings go over in UTF-16.
*/

jstring new_java_string(JNIEnv *env, const char *str, size_t length,
                        const struct charset_info_st *cs)
{
  const uchar *pos= (const uchar *) str, *end= pos + length;
  std::basic_string<jchar> text;

  text.reserve(length / cs->mbminlen);
  while (pos < end)
  {
    my_wc_t wc;
    int res= my_ci_mb_wc(cs, &wc, pos, end);
    if (res > 0)
      pos+= res;
    else
    {
      wc= '?';
      pos+= res < 0 && res > MY_CS_TOOSMALL ? -res : (int) cs->mbminlen;
    }
    if (wc > 0xFFFF)
    {
      text+= (jchar) (0xD800 + ((wc - 0x10000) >> 10));
      text+= (jchar) (0xDC00 + ((wc - 0x10000) & 0x3FF));
    }
    else
      text+= (jchar) wc;
  }
  return env->NewString(text.data(), (jsize) text.length());
}


/* The server's functions for utf8mb4 have no name which a plugin could use */

jstring new_java_string_utf8(JNIEnv *env, const char *str, size_t length)
{
  jclass string= env->FindClass("java/lang/String");
  jmethodID make= string ? env->GetMethodID(string, "<init>",
                                            "([BLjava/lang/String;)V") : NULL;
  jbyteArray bytes= make ? env->NewByteArray((jsize) length) : NULL;
  jstring charset= bytes ? env->NewStringUTF("UTF-8") : NULL;
  if (!charset)
    return NULL;
  env->SetByteArrayRegion(bytes, 0, (jsize) length, (const jbyte *) str);
  return (jstring) env->NewObject(string, make, bytes, charset);
}


/* To utf8mb4. Returns true with an exception for an error */

bool get_utf8_text(JNIEnv *env, jstring value, std::string *text)
{
  if (!value)
    return false;
  jsize length= env->GetStringLength(value);
  const jchar *str= env->GetStringChars(value, NULL);
  if (!str)
    return true;
  text->reserve(length);
  for (jsize i= 0; i < length; i++)
  {
    uint wc= str[i];
    if (wc >= 0xD800 && wc <= 0xDFFF)
    {
      if (wc < 0xDC00 && i + 1 < length &&
          str[i + 1] >= 0xDC00 && str[i + 1] <= 0xDFFF)
        wc= 0x10000 + ((wc - 0xD800) << 10) + (str[++i] - 0xDC00);
      else
        wc= '?';
    }
    if (wc < 0x80)
      *text+= (char) wc;
    else
    {
      if (wc < 0x800)
        *text+= (char) (0xC0 | (wc >> 6));
      else
      {
        if (wc < 0x10000)
          *text+= (char) (0xE0 | (wc >> 12));
        else
        {
          *text+= (char) (0xF0 | (wc >> 18));
          *text+= (char) (0x80 | ((wc >> 12) & 0x3F));
        }
        *text+= (char) (0x80 | ((wc >> 6) & 0x3F));
      }
      *text+= (char) (0x80 | (wc & 0x3F));
    }
  }
  env->ReleaseStringChars(value, str);
  return false;
}


static jint JNICALL get_argument_count(JNIEnv *env, jclass, jlong that)
{ return (jint) get_call(that)->context->arg_count; }

static jint JNICALL get_argument_type(JNIEnv *env, jclass, jlong that,
                                      jint idx)
{
  Java_call *call= get_call(that);
  int type= call->context->cb->param_type(call->context, idx);
  check(env, call, type < 0);
  return type;
}

static jboolean JNICALL is_argument_null(JNIEnv *env, jclass, jlong that,
                                         jint idx)
{
  Java_call *call= get_call(that);
  int res= call->context->cb->val_null(call->context, idx);
  check(env, call, res < 0);
  return res > 0;
}

static void JNICALL set_null_argument(JNIEnv *env, jclass, jlong that,
                                      jint idx)
{
  Java_call *call= get_call(that);
  check(env, call, call->context->cb->store_null(call->context, idx));
}

static jlong JNICALL get_long_argument(JNIEnv *env, jclass, jlong that,
                                       jint idx)
{
  Java_call *call= get_call(that);
  return call->context->cb->val_integer(call->context, idx);
}

static void JNICALL set_long_argument(JNIEnv *env, jclass, jlong that,
                                      jint idx, jlong value)
{
  Java_call *call= get_call(that);
  check(env, call, call->context->cb->store_integer(call->context, idx, value,
                                                    0));
}

static jstring JNICALL get_string_argument(JNIEnv *env, jclass, jlong that,
                                           jint idx)
{
  Java_call *call= get_call(that);
  const struct charset_info_st *cs;
  size_t length;
  const char *str= call->context->cb->val_string(call->context, idx, &length,
                                                 &cs);
  return str ? new_java_string(env, str, length, cs) : NULL;
}

static void JNICALL set_string_argument(JNIEnv *env, jclass, jlong that,
                                        jint idx, jstring value)
{
  Java_call *call= get_call(that);
  std::string text;
  if (!get_utf8_text(env, value, &text))
    check(env, call, call->context->cb->store_string(call->context, idx,
                                                     text.data(),
                                                     text.length(), NULL));
}

static jboolean JNICALL is_function(JNIEnv *env, jclass, jlong that)
{ return get_call(that)->context->is_function != 0; }

static jboolean JNICALL is_argument_binary(JNIEnv *env, jclass, jlong that,
                                           jint idx)
{
  Java_call *call= get_call(that);
  const struct charset_info_st *cs;
  size_t length;
  return call->context->cb->val_string(call->context, idx, &length, &cs) &&
         cs->number == BINARY_CHARSET_NUMBER;
}

static jbyteArray JNICALL get_bytes_argument(JNIEnv *env, jclass, jlong that,
                                             jint idx)
{
  Java_call *call= get_call(that);
  const struct charset_info_st *cs;
  size_t length;
  const char *str= call->context->cb->val_string(call->context, idx, &length,
                                                 &cs);
  jbyteArray bytes= str ? env->NewByteArray((jsize) length) : NULL;
  if (bytes)
    env->SetByteArrayRegion(bytes, 0, (jsize) length, (const jbyte *) str);
  return bytes;
}

static void JNICALL set_bytes_argument(JNIEnv *env, jclass, jlong that,
                                       jint idx, jbyteArray value)
{
  Java_call *call= get_call(that);
  jsize length= env->GetArrayLength(value);
  jbyte *bytes= env->GetByteArrayElements(value, NULL);
  if (!bytes)
    return;
  /* As from Perl: for a text each byte is a character of latin1 */
  int error= call->context->cb->store_string(call->context, idx,
                                             (const char *) bytes, length,
                                             call->context->latin1);
  env->ReleaseByteArrayElements(value, bytes, JNI_ABORT);
  check(env, call, error);
}

static jdouble JNICALL get_double_argument(JNIEnv *env, jclass, jlong that,
                                           jint idx)
{
  Java_call *call= get_call(that);
  return call->context->cb->val_double(call->context, idx);
}

static void JNICALL set_double_argument(JNIEnv *env, jclass, jlong that,
                                        jint idx, jdouble value)
{
  Java_call *call= get_call(that);
  check(env, call, call->context->cb->store_double(call->context, idx, value,
                                                   -1));
}

static jint JNICALL row_field(JNIEnv *env, jclass, jlong that, jstring name,
                              jint field_type, jint width, jint precision)
{
  Java_call *call= get_call(that);
  std::string text;
  if (get_utf8_text(env, name, &text))
    return 1;
  int error= call->context->cb->row_field(call->context, text.c_str(),
                                          field_type, width, precision);
  check(env, call, error);
  return error;
}

static jint JNICALL row_prepare(JNIEnv *env, jclass, jlong that)
{
  Java_call *call= get_call(that);
  int error= call->context->cb->row_prepare(call->context);
  check(env, call, error);
  return error;
}

static jint JNICALL row_send(JNIEnv *env, jclass, jlong that)
{
  Java_call *call= get_call(that);
  int error= call->context->cb->row_send(call->context);
  check(env, call, error);
  return error;
}

static jint JNICALL row_send_eof(JNIEnv *env, jclass, jlong that)
{
  Java_call *call= get_call(that);
  int error= call->context->cb->row_send_eof(call->context);
  check(env, call, error);
  return error;
}


#define NATIVE(NAME, SIGNATURE) \
  { const_cast<char*>(#NAME), const_cast<char*>(SIGNATURE), (void *) NAME }

static const JNINativeMethod native_methods[]=
{
  NATIVE(is_function, "(J)Z"),
  NATIVE(get_argument_count, "(J)I"),
  NATIVE(get_argument_type, "(JI)I"),
  NATIVE(is_argument_null, "(JI)Z"),
  NATIVE(set_null_argument, "(JI)V"),
  NATIVE(get_long_argument, "(JI)J"),
  NATIVE(set_long_argument, "(JIJ)V"),
  NATIVE(get_string_argument, "(JI)Ljava/lang/String;"),
  NATIVE(set_string_argument, "(JILjava/lang/String;)V"),
  NATIVE(is_argument_binary, "(JI)Z"),
  NATIVE(get_bytes_argument, "(JI)[B"),
  NATIVE(set_bytes_argument, "(JI[B)V"),
  NATIVE(get_double_argument, "(JI)D"),
  NATIVE(set_double_argument, "(JID)V"),
  NATIVE(row_field, "(JLjava/lang/String;III)I"),
  NATIVE(row_prepare, "(J)I"),
  NATIVE(row_send, "(J)I"),
  NATIVE(row_send_eof, "(J)I")
};


bool register_callbacks(JNIEnv *env, jclass callback_class)
{
  return env->RegisterNatives(callback_class, native_methods,
                              array_elements(native_methods)) != JNI_OK;
}
