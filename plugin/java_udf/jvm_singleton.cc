#include "jvm_singleton.h"
#include "jvm_interface.h"
#include "native_jvm.h"
#include <jni.h>

// Should this be a "smart" mutex:  
// Should it unlock if an exception causes the stack to unwind past 
// the aquisition of the mutex?  
// This is trivial in Java, but I'll have to look into how to do 
// this in C++ ....

Jvm *Jvm_singleton::_instance= NULL;
pthread_mutex_t Jvm_singleton::_jvm_mutex= PTHREAD_MUTEX_INITIALIZER;
char *Jvm_singleton::_vm_options_file= NULL;

Jvm *Jvm_singleton::get() 
{
  pthread_mutex_lock(&_jvm_mutex);
  
  if ( _instance == NULL) 
  {
	Native_jvm *new_jvm= new Native_jvm(_vm_options_file);
	set_inner(new_jvm);
  }

  pthread_mutex_unlock(&_jvm_mutex);
  
  return _instance;
}


Jvm *Jvm_singleton::check()
{
  Jvm *jvm;
  pthread_mutex_lock(&_jvm_mutex);
  jvm= _instance;
  pthread_mutex_unlock(&_jvm_mutex);
  return jvm;
}

void Jvm_singleton::set(Jvm *new_jvm) 
{
  pthread_mutex_lock(&_jvm_mutex);
	
  set_inner(new_jvm);

  pthread_mutex_unlock(&_jvm_mutex);
}


void Jvm_singleton::set_default_jvm_options(char *vm_options_file)
{
  _vm_options_file= vm_options_file;
}


void Jvm_singleton::set_inner(Jvm *new_jvm) {
  _instance= new_jvm;
}

