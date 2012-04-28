#include "jbyte_array.h"
#include <jni.h>
#include <string.h>

Jbyte_array::Jbyte_array(jsize len, jbyte *body) 
{
  _len= len;
  _body= body;
}

Jbyte_array::~Jbyte_array() 
{
}

int Jbyte_array::length() 
{
  return _len;
}

char Jbyte_array::get(int index) 
{
  if (is_null() || index < 0 || index >= _len)
    return 0;
  return _body[index];
}

bool Jbyte_array::is_null() 
{
  return (_body == NULL);
}

char *Jbyte_array::to_chars(char *buf, int buf_size) 
{
  buf[0]= '\0';
  if (is_null())
  {
    strncat(buf, "<NULL>", buf_size-1);
    return buf;
  }

  for(int i= 0; i < length() && i < (buf_size - 1); i++) 
    buf[i]= (char) get(i);
  buf[length()]= '\0';
  return buf;
}
