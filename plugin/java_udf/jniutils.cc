#include <my_global.h>
#include "jniutils.h"

jstring make_jstring(JNIEnv * jenv, const char *src_str, uint src_length, 
		CHARSET_INFO *src_cs)
{
  CHARSET_INFO *tgt_cs= &my_charset_utf8_general_ci;
  char * tgt_str;
  uint tgt_len;
  uint add_len;
  jstring result;
  uint dummy; /* let us ignore any errors */

  add_len= src_length / src_cs->mbminlen * tgt_cs->mbmaxlen;
  tgt_str= (char *) malloc(add_len+1);

  tgt_len= copy_and_convert(tgt_str, add_len, tgt_cs,
		             src_str, src_length, src_cs, &dummy);

  tgt_str[tgt_len]= 0;
  result= jenv->NewStringUTF(tgt_str);
  free(tgt_str);
  
  return result;
}
