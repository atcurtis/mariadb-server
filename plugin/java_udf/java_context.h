#ifndef _JAVA_CONTEXT_H_
#define _JAVA_CONTEXT_H_

#include <jni.h> 
#include "jbyte_array.h"
#include "java_object_parameter.h"

class Java_context 
{
  friend class Java_local_frame;

public:
  Java_context(JNIEnv *jenv);
  ~Java_context();

  int get_version();

  jobject new_java_object(const char *class_name);
  jobject new_java_object(const char *class_name, const char *arg0);
  jobject new_java_object(const char *class_name, Java_object_parameter *arg0); 
  jobject new_java_object(const char *class_name,
                          Java_object_parameter *arg0, 
                          const char *arg1, 
                          const char *arg2); 
  jobject new_java_object(const char *class_name,
                          Java_object_parameter *arg0, 
                          Java_object_parameter *arg1, 
                          const char *arg2); 
  jobject new_java_object(const char *class_name,
                          Java_object_parameter *arg0, 
                          char *argv1[], 
                          int argc1,
                          const char *arg2); 
  jobject new_java_object(const char *class_name,
                          const char *arg0, 
                          const char *arg1, 
                          const char *arg2, 
                          const char *arg3);
  jobject new_java_object(const char *class_name, long long arg0);
  jobject new_java_object(const char *class_name, 
                          Java_object_parameter *arg0,
                          long long arg1);
  jobject new_java_object(const char *class_name,
                          Java_object_parameter *arg0, 
                          Java_object_parameter *arg1); 

  jobject new_java_long(long long arg0);


  void call_void_method(jobject jobj, const char *method);
  void call_void_method(jobject jobj, const char *method, const char *arg0);
  void call_void_method(jobject jobj, const char *method, 
                        Java_object_parameter *arg0);
  void call_void_method(jobject jobj, const char *method, 
                        bool arg0, 
                        const char *arg1, 
                        const char *arg2,
                        Java_object_parameter *arg3);
  void call_void_method(jobject jobj, const char *method, 
                        char *argv[], int argc);

  jobject call_object_method(jobject jobj, const char *method);
  jobject call_object_method(jobject jobj, 
                             const char *method, 
                             const char *return_class_name);
  jobject call_object_method(jobject jobj, 
                             const char *method, 
                             const char *return_class_name,
                             const char *arg0);
  jobject call_object_method(jobject jobj, 
                             const char *method, 
                             const char *return_class_name, 
                             char arg0,
                             char arg1);
  jobject call_object_method_object_param(jobject jobj, 
                             const char *method, 
                             const char *arg0);
                                                     
  jobject call_object_method_obj(jobject jobj, 
                             const char *method,
                             const char *arg0);

  int call_int_method(jobject jobj, const char *method);
  int call_int_method(jobject jobj, const char *method, const char *arg0);

  bool call_boolean_method(jobject jobj, const char *method);
  bool call_boolean_method_obj(jobject jobj, 
                             const char *method,
                             const char *arg0);


  Jbyte_array *call_byte_array_method(jobject jobj, 
                                      const char *method, 
                                      const char *arg0);
  Jbyte_array *call_byte_array_method(jobject jobj, 
                                      const char *method, 
                                      int arg0);

  void call_void_method_converting_string_to_bytes(jobject jobj, 
                                                   const char *method, 
                                                   int arg0, 
                                                   const char *arg1);
    
  void if_java_exception_occurred_describe();
  
  
  jobject get_static_instance_field(const char *class_name, 
                                    const char *field_name);
                                    
  jobject get_static_object_field(const char *class_name, 
                                  const char *field_name, 
                                  const char *field_class_name);
                                  
  void call_string_method(jobject jobj, 
                          const char *method_name, 
                          char *buf, 
                          int buf_size);

  void to_string(jobject jobj, char *buf, int buf_size);
  void get_class_name(jobject jobj, char *buf, int buf_size);
  void delete_global_reference(jobject jobj);
  jobject to_global_reference(jobject lref);
  jobject to_local_reference(jobject gref);

  
  jclass get_java_class(const char *class_name);
  bool register_natives(jclass cls, const JNINativeMethod *methods, int count);
private:
  JNIEnv *env;
  void find_class_name(jclass cls, char *buf, int buf_size);
  jmethodID get_method_id(jclass cls,
                          const char *method_name, 
                          const char *signature);
  jobject new_java_object(const char *class_name, 
                          const char *signature,
                          jvalue *args);
  void call_void_method_a(jobject obj,
                          const char *method_name,
                          const char *signature,
                          jvalue *args);
  jint call_int_method_a(jobject obj,
                         const char *method_name,
                         const char *signature,
                         jvalue *args);
  jobject call_object_method_a(jobject obj,
                               const char *method_name,
                               const char *signature,
                               jvalue *args);
  jboolean call_boolean_method_a(jobject obj,
                                 const char *method_name,
                                 const char *signature,
                                 jvalue *args);
  Jbyte_array *call_byte_array_method_a(jobject obj,
                                        const char *method_name,
                                        const char *signature,
                                        jvalue *args);

  jstring to_jstring(const char *str);
  jbyteArray to_java_byte_array(const char *str);
  jsize get_array_length(jarray jarr);
  jbyte *get_byte_array_elements(jbyteArray jbarr);
  void object_name_to_jni_type(char *buf, const char *class_name);
  int position_of_null(const char *str);
  jfieldID get_static_field_id(jclass cls, 
                               const char *class_name, 
                               const char *field_name, 
                               const char *field_signature);
  jobjectArray to_string_array(char *argv[], int argc);
};


class Java_local_frame
{
  Java_context * const context;
  Java_local_frame(const Java_local_frame &);
  Java_local_frame &operator=(const Java_local_frame &);
public:
  inline Java_local_frame(Java_context * context_arg, int local)
    : context(context_arg), rv(NULL)
  {
    context->env->PushLocalFrame(local);
  }
  
  inline ~Java_local_frame()
  {
    context->env->PopLocalFrame(rv);
  }
  
  inline Java_context * operator -> () const
  {
    return context;
  }
  
  jobject rv;
};

#endif //_JAVA_CONTEXT_H_
