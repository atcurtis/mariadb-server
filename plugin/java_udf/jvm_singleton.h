#ifndef _JVM_SINGLETON_H_
#define _JVM_SINGLETON_H_

#include <pthread.h>

class Jvm;

class Jvm_singleton 
{
	
public:
  static Jvm *get();
  static Jvm *check();
  static void set(Jvm *newJvm);
  static void set_default_jvm_options(char *vm_options_file);

private:
  static Jvm *_instance;
  static pthread_mutex_t _jvm_mutex;
  static char *_vm_options_file;
  
  static void set_inner(Jvm *newJvm);
};

#endif // _JVM_SINGLETON_H_
