#ifndef _JBYTE_ARRAY_H_
#define _JBYTE_ARRAY_H_

#include <jni.h>

class Jbyte_array 
{

public:
  /** 
   * grep -i jbyte jni_md.h
   * typedef signed char jbyte;
   */ 
  Jbyte_array(jsize len, jbyte *body);
  ~Jbyte_array();

  int length();
  char get(int index);
  bool is_null();
  char *to_chars(char *buf, int buf_size);
    
private:
  jsize  _len;
  jbyte *_body;

};
#endif //_JBYTE_ARRAY_H_
