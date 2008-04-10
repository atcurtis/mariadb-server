#ifndef _NATIVE_JVM_H_
#define _NATIVE_JVM_H_

#include "jvm_interface.h"
#include "java_context.h"
#include <jni.h>

class Native_jvm : public Jvm 
{

public:
  Native_jvm(const char *vm_options_file);
  ~Native_jvm();

  Java_context *attach();
  void detach();
  void destroy_jvm();

private:
  JavaVM *_jvm;

  JavaVMInitArgs *new_vm_args(const char *vm_options_file);
  int trim_right(char *str);
  bool is_white_space(char c); 
};

#endif //_NATIVE_JVM_H_
