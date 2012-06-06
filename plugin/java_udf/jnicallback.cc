#include <my_global.h>
#include <stdlib.h>
#include <m_ctype.h>
#include <m_string.h>
#include <mysql.h>
#include <mysql/plugin_psm.h>
#include "jnicallback.h"
#include "jniutils.h"

/*
 * Class:     com_mysql_udf_NativeUDFCallback
 * Method:    get_argument_count
 * Signature: (J)I
 */
JNIEXPORT jint JNICALL Java_com_mysql_udf_NativeUDFCallback_get_1argument_1count
  (JNIEnv *jenv, jclass jcls, jlong that)
{
  MYSQL_PSM_CONTEXT context= (MYSQL_PSM_CONTEXT) that;
  return context->arg_count;
}

/*
 * Class:     com_mysql_udf_NativeUDFCallback
 * Method:    get_argument_type
 * Signature: (JI)I
 */
JNIEXPORT jint JNICALL Java_com_mysql_udf_NativeUDFCallback_get_1argument_1type
  (JNIEnv *jenv, jclass jcls, jlong that, jint arg_index)
{
  MYSQL_PSM_CONTEXT context= (MYSQL_PSM_CONTEXT) that;
  int field_type, length;
  void *ptr;

  context->field_ptr(arg_index, &field_type, &ptr, &length);
  return field_type;
}

/*
 * Class:     com_mysql_udf_NativeUDFCallback
 * Method:    is_argument_null
 * Signature: (JI)Z
 */
JNIEXPORT jboolean JNICALL Java_com_mysql_udf_NativeUDFCallback_is_1argument_1null
  (JNIEnv *jenv, jclass jcls, jlong that, jint arg_index)
{
  MYSQL_PSM_CONTEXT context= (MYSQL_PSM_CONTEXT) that;
  return context->val_null(arg_index);
}

/*
 * Class:     com_mysql_udf_NativeUDFCallback
 * Method:    set_null_argument
 * Signature: (JI)V
 */
JNIEXPORT void JNICALL Java_com_mysql_udf_NativeUDFCallback_set_1null_1argument
  (JNIEnv *jenv, jclass jcls, jlong that, jint arg_index)
{
  MYSQL_PSM_CONTEXT context= (MYSQL_PSM_CONTEXT) that;
  context->store_null(arg_index);
}

/*
 * Class:     com_mysql_udf_NativeUDFCallback
 * Method:    get_long_argument
 * Signature: (JI)J
 */
JNIEXPORT jlong JNICALL Java_com_mysql_udf_NativeUDFCallback_get_1long_1argument
  (JNIEnv *jenv, jclass jcls, jlong that, jint arg_index)
{
  MYSQL_PSM_CONTEXT context= (MYSQL_PSM_CONTEXT) that;
  return context->val_integer(arg_index);
}

/*
 * Class:     com_mysql_udf_NativeUDFCallback
 * Method:    set_long_argument
 * Signature: (JIJ)V
 */
JNIEXPORT void JNICALL Java_com_mysql_udf_NativeUDFCallback_set_1long_1argument
  (JNIEnv *jenv, jclass jcls, jlong that, jint arg_index, jlong val)
{
  MYSQL_PSM_CONTEXT context= (MYSQL_PSM_CONTEXT) that;
  context->store_integer(arg_index, val, 0);
}

/*
 * Class:     com_mysql_udf_NativeUDFCallback
 * Method:    get_string_argument
 * Signature: (JI)Ljava/lang/String;
 */
JNIEXPORT jstring JNICALL Java_com_mysql_udf_NativeUDFCallback_get_1string_1argument
  (JNIEnv *jenv, jclass jcls, jlong that, jint arg_index)
{
  MYSQL_PSM_CONTEXT context= (MYSQL_PSM_CONTEXT) that;
  int field_type, length;
  void *ptr;
  const char *str;
  jstring jstr;
  CHARSET_INFO* cs;

  context->field_ptr(arg_index, &field_type, &ptr, &length);
  length= ( length + 64 ) & ~63; /* round up temp size */
  
  for (;;)
  {
    int temp_length= length;
    char *temp_ptr= (char *) malloc(length);
    str= context->val_string(arg_index, temp_ptr, &length, &cs);
    if (length >= temp_length)
    {
      length= ( length + 64 ) & ~63; /* round up temp size */
      free(temp_ptr);
      continue;
    }

    jstr= make_jstring(jenv, str, length, cs);
    free(temp_ptr);
    return jstr;
  }
}

/*
 * Class:     com_mysql_udf_NativeUDFCallback
 * Method:    set_string_argument
 * Signature: (JILjava/lang/String;)V
 */
JNIEXPORT void JNICALL Java_com_mysql_udf_NativeUDFCallback_set_1string_1argument
  (JNIEnv *jenv, jclass jcls, jlong that, jint arg_index, jstring val)
{
  MYSQL_PSM_CONTEXT context= (MYSQL_PSM_CONTEXT) that;

  const char *str= jenv->GetStringUTFChars(val, 0);

  context->store_string(arg_index, str, strlen(str), 
                        &my_charset_utf8_general_ci);

  jenv->ReleaseStringUTFChars(val, str);
}

/*
 * Class:     com_mysql_udf_NativeUDFCallback
 * Method:    get_double_argument
 * Signature: (JI)D
 */
JNIEXPORT jdouble JNICALL Java_com_mysql_udf_NativeUDFCallback_get_1double_1argument
  (JNIEnv *jenv, jclass jcls, jlong that, jint arg_index)
{
  MYSQL_PSM_CONTEXT context= (MYSQL_PSM_CONTEXT) that;
  return context->val_double(arg_index);
}

/*
 * Class:     com_mysql_udf_NativeUDFCallback
 * Method:    set_double_argument
 * Signature: (JID)V
 */
JNIEXPORT void JNICALL Java_com_mysql_udf_NativeUDFCallback_set_1double_1argument
  (JNIEnv *jenv, jclass jcls, jlong that, jint arg_index, jdouble val)
{
  MYSQL_PSM_CONTEXT context= (MYSQL_PSM_CONTEXT) that;
  context->store_double(arg_index, val, 53 /* PRECISION_FOR_DOUBLE */);
}

/*
 * Class:     com_mysql_udf_NativeUDFCallback
 * Method:    get_big_decimal_argument
 * Signature: (JI)Ljava/math/BigDecimal;
 */
JNIEXPORT jstring JNICALL Java_com_mysql_udf_NativeUDFCallback_get_1big_1decimal_1argument
  (JNIEnv *jenv, jclass jcls, jlong that, jint arg_index)
{
  return Java_com_mysql_udf_NativeUDFCallback_get_1string_1argument(jenv, jcls,
                                                              that, arg_index);
}

/*
 * Class:     com_mysql_udf_NativeUDFCallback
 * Method:    set_big_decimal_argument
 * Signature: (JILjava/math/BigDecimal;)V
 */
JNIEXPORT void JNICALL Java_com_mysql_udf_NativeUDFCallback_set_1big_1decimal_1argument
  (JNIEnv *jenv, jclass jcls, jlong that, jint arg_index, jstring val)
{
  MYSQL_PSM_CONTEXT context= (MYSQL_PSM_CONTEXT) that;
  const char *str= jenv->GetStringUTFChars(val, 0);
  context->store_string(arg_index, str, strlen(str), 
                               &my_charset_utf8_general_ci);
  jenv->ReleaseStringUTFChars(val, str);
}

/*
 * Class:     com_mysql_udf_NativeUDFCallback
 * Method:    row_field
 * Signature: (JLjava/lang/String;III)I
 */
JNIEXPORT jint JNICALL Java_com_mysql_udf_NativeUDFCallback_row_1field
  (JNIEnv *jenv, jclass jcls, jlong that, jstring col_name, jint field_type, 
   jint display_width, jint precision)
{
  MYSQL_PSM_CONTEXT context= (MYSQL_PSM_CONTEXT) that;
  const char *str= jenv->GetStringUTFChars(col_name, 0);
  int rv= context->row_field(str, field_type, display_width, 
                              precision);
  jenv->ReleaseStringUTFChars(col_name, str);

  return rv;
}

/*
 * Class:     com_mysql_udf_NativeUDFCallback
 * Method:    row_prepare
 * Signature: (J)I
 */
JNIEXPORT jint JNICALL Java_com_mysql_udf_NativeUDFCallback_row_1prepare
  (JNIEnv *jenv, jclass jcls, jlong that)
{
  MYSQL_PSM_CONTEXT context= (MYSQL_PSM_CONTEXT) that;
  return context->row_prepare();
}

/*
 * Class:     com_mysql_udf_NativeUDFCallback
 * Method:    row_send
 * Signature: (J)I
 */
JNIEXPORT jint JNICALL Java_com_mysql_udf_NativeUDFCallback_row_1send
  (JNIEnv *jenv, jclass jcls, jlong that)
{
  MYSQL_PSM_CONTEXT context= (MYSQL_PSM_CONTEXT) that;
  return context->row_send();
}

/*
 * Class:     com_mysql_udf_NativeUDFCallback
 * Method:    row_send_eof
 * Signature: (J)I
 */
JNIEXPORT jint JNICALL Java_com_mysql_udf_NativeUDFCallback_row_1send_1eof
  (JNIEnv *jenv, jclass jcls, jlong that)
{
  MYSQL_PSM_CONTEXT context= (MYSQL_PSM_CONTEXT) that;
  return context->row_send_eof();
}

