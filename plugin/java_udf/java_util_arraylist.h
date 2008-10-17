#ifndef JAVA_UTIL_ARRAYLIST_H_
#define JAVA_UTIL_ARRAYLIST_H_
#include <jni.h>
#include "java_context.h"
#include "java_object_parameter.h"

class Java_util_arraylist : public Java_object_parameter
{
public:
  Java_util_arraylist(Java_context *java);
  virtual ~Java_util_arraylist();
  
  void add(const char *str);

  virtual const char *java_parameter_class();
  virtual jobject as_java_object();

private:
  Java_context *_java;
  jobject _instance;
};

#endif /*JAVA_UTIL_ARRAYLIST_H_*/
