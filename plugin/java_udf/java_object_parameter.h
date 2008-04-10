#ifndef _JAVA_OBJECT_PARAMETER_
#define _JAVA_OBJECT_PARAMETER_

#include <jni.h>

class Java_object_parameter
{
public:
  Java_object_parameter();
  virtual ~Java_object_parameter();
  
  virtual const char *java_parameter_class()= 0;
  virtual jobject as_java_object()= 0;
};

#endif /* _JAVA_OBJECT_PARAMETER_ */
