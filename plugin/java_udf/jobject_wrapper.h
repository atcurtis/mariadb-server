#ifndef _JOBJECT_WRAPPER_H_
#define _JOBJECT_WRAPPER_H_

#include "java_context.h"
#include <jni.h>

class Jobject_wrapper : public Java_object_parameter
{
public:
	Jobject_wrapper(Java_context *java, jobject jobj);
	virtual ~Jobject_wrapper();
	
  
  // functions inherited from Java_object_parameter
  const char *java_parameter_class();
  jobject as_java_object();
  void set_class_name(const char *);

private:
  Java_context *_java; 
  jobject _jobj;
  char _class_name[256];

};

#endif /*_JOBJECT_WRAPPER_H_*/
