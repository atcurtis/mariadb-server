#ifndef _JVM_INTERFACE_H_
#define _JVM_INTERFACE_H_

class Java_context;

// This is an "pure" interface class for JVM objects
// The default implementation is NativeJVM
// but we wish to make "mock" JVMs for testing
class Jvm 
{
	
public:
  // constructors
  Jvm();
  virtual ~Jvm();

  // methods
  virtual Java_context *attach()= 0;
  virtual void detach()= 0;
  virtual void destroy_jvm()= 0;
};

#endif //_JVM_INTERFACE_H_
