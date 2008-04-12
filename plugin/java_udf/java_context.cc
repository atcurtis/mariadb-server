#include "jvm_interface.h"
#include "java_context.h"
#include "jvm_singleton.h"
#include <stdio.h>
#include <jni.h>
#include <string.h>

#if 1
#define JNI_DBUG_ENTER(a1)
#define JNI_DBUG_RETURN(a0, a1) return(a1)
#define JNI_DBUG_VOID_RETURN(a0) return
#define JNI_DBUG_PRINT(a0, a1)
# else
#define JNI_DBUG_ENTER(a1) fprintf(stderr, "entering: ");fprintf(stderr, a1);fprintf(stderr, "\n");
#define JNI_DBUG_RETURN(a0, a1) fprintf(stderr, "leaving %s\n", a0); return(a1)
#define JNI_DBUG_VOID_RETURN(a0) fprintf(stderr, "leaving %s\n", a0); return
#define JNI_DBUG_PRINT(a0, a1) fprintf(stderr, a0, a1); fprintf(stderr, "\n");
#endif

// JNI Signatures
const char *JNI_VOID= "V";
const char *JNI_INT= "I";
const char *JNI_LONG= "J";
const char *JNI_BOOL= "Z";
const char *JNI_OBJECT= "Ljava/lang/Object;";
const char *JNI_STRING= "Ljava/lang/String;";

const char *FOUR_STRINGS_RETURN_VOID= "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)V";
const char *STRING_RETURN_VOID= "(Ljava/lang/String;)V";
const char *EMPTY_RETURN_VOID= "()V";
const char *STRING_RETURN_INT= "(Ljava/lang/String;)I";
const char *EMPTY_RETURN_BOOL= "()Z";
const char *EMPTY_RETURN_INT= "()I";
const char *EMPTY_RETURN_OBJECT= "()Ljava/lang/Object;";
const char *OBJECT_RETURN_OBJECT= "(Ljava/lang/Object;)Ljava/lang/Object;";
const char *OBJECT_RETURN_BOOL= "(Ljava/lang/Object;)Z";
const char *EMPTY_RETURN_STRING= "()Ljava/lang/String;";
const char *STRING_RETURN_BYTE_ARRAY= "(Ljava/lang/String;)[B";
const char *INT_RETURN_BYTE_ARRAY= "(I)[B";
const char *INT_BYTE_ARRAY_RETURN_VOID= "(I[B)V";
const char *STRING_RETURN_STRING= "(Ljava/lang/String;)Ljava/lang/String;";
const char *LONG_RETURN_VOID= "(J)V";


Java_context::Java_context(JNIEnv *jenv) 
{
  env= jenv;
}

Java_context::~Java_context() 
{
  Jvm *jvm= Jvm_singleton::check();
  if (jvm)
    jvm->detach();
}

int Java_context::get_version()
{
  JNI_DBUG_ENTER("Java_context::get_version");
  int version= (int) env->GetVersion();
  JNI_DBUG_RETURN("Java_context::get_version", version);
}

jstring Java_context::to_jstring(const char *str) 
{
  JNI_DBUG_ENTER("Java_context::to_jstring");
  if (str == NULL)
  {
    JNI_DBUG_RETURN("Java_context::to_jstring", NULL);
  }
  
  // if we can specify unicode, then NewStringUTF will probably be wrong.    
  jstring ljstr= env->NewStringUTF(str);
  if (ljstr == NULL) 
  {
    fprintf(stderr, 
      "Out of memory? Unable to allocate 'jstring' from chars: \"%s\"\n", str);
    JNI_DBUG_RETURN("Java_context::to_jstring", NULL);
  }
  jstring jstr= (jstring)to_global_reference(ljstr);
  
  JNI_DBUG_RETURN("Java_context::to_jstring", jstr);
}


jbyteArray Java_context::to_java_byte_array(const char *str) 
{
  JNI_DBUG_ENTER("Java_context::to_java_byte_array");
  int size= position_of_null(str);
  jbyteArray lar= env->NewByteArray(size);
  if (lar == NULL)
  {
    fprintf(stderr,
      "Out of memory? Unable to allocate 'jbyteArray' of size: %d\n", size);
    JNI_DBUG_RETURN("Java_context::to_java_byte_array", NULL);
  }
  jbyteArray ar= (jbyteArray) to_global_reference(lar);
  if (ar == NULL)
    fprintf(stderr, "The 'jbyteArray' is NULL");
  else
    env->SetByteArrayRegion(ar, 0, size, (jbyte*) str);
  JNI_DBUG_RETURN("Java_context::to_java_byte_array", ar);
}


jobject Java_context::new_java_object(const char *class_name) 
{
  JNI_DBUG_ENTER("Java_context::new_java_object no args");
  JNI_DBUG_PRINT("class_name=%s", class_name);
  
  jvalue args[0];

  jobject rv= new_java_object(class_name, EMPTY_RETURN_VOID, args);
  JNI_DBUG_RETURN("Java_context::new_java_object no args", rv);
}


jobject Java_context::new_java_object(const char *class_name, 
                                      const char *arg0) 
{
  JNI_DBUG_ENTER("Java_context::new_java_object string arg");
  JNI_DBUG_PRINT("class_name=%s", class_name);
  JNI_DBUG_PRINT("arg0=%s", arg0);
  
  jvalue args[1];
  args[0].l= to_jstring(arg0);

  JNI_DBUG_PRINT("calling new %s...", class_name);
  JNI_DBUG_PRINT(" with args %s", arg0);
  jobject rv= new_java_object(class_name, STRING_RETURN_VOID, args);
  delete_global_reference(args[0].l);
  JNI_DBUG_PRINT("new java object %p\n ", rv);
  JNI_DBUG_RETURN("Java_context::new_java_object string arg", rv);
}


jobject Java_context::new_java_object(const char *class_name,
                          Java_object_parameter *arg0, 
                          char *argv1[],
                          int argc1, 
                          const char *arg2)
{
  JNI_DBUG_ENTER("Java_context::new_java_object args: obj, string[] str");
  JNI_DBUG_PRINT("This function will cause a seg fault%s", "");
  
  jobject js0= (arg0 == NULL) ? NULL : arg0->as_java_object();
  jstring js2= to_jstring(arg2);
  jobjectArray jsa= to_string_array(argv1, argc1);
  jvalue args[3];
  args[0].l= js0;
  args[1].l= jsa;
  args[2].l= js2;
  
  const char *field_class_name= arg0->java_parameter_class(); 
  
  char method_signature[256];
  method_signature[0]= '\0';
  strcat(method_signature, "(");
  object_name_to_jni_type(method_signature, field_class_name);

  strcat(method_signature, "[");
  strcat(method_signature, JNI_STRING);

  strcat(method_signature, JNI_STRING);
  strcat(method_signature, ")");
  strcat(method_signature, JNI_VOID);

  //fprintf(stderr, "method signature: %s\n", method_signature);
  
  jobject rv= new_java_object(class_name, method_signature, args);
  
  delete_global_reference(js2);
  release_java_string_array(jsa, argc1);
  JNI_DBUG_RETURN("Java_context::new_java_object args: obj, string[] str", rv);
}


jobject Java_context::new_java_object(const char *class_name,
                          Java_object_parameter *arg0, 
                          const char *arg1, 
                          const char *arg2)
{
  JNI_DBUG_ENTER("Java_context::new_java_object: obj, str, str");
  JNI_DBUG_PRINT("class_name=%s", class_name);
  JNI_DBUG_PRINT("arg0=<%s>", 
     (arg0 == NULL) ? "(null)" : arg0->java_parameter_class());
  JNI_DBUG_PRINT("arg1=%s", arg1);
  JNI_DBUG_PRINT("arg2=%s", arg2);
  
  jobject ja0= (arg0 == NULL) ? NULL : arg0->as_java_object();
  jstring js1= to_jstring(arg1);
  jstring js2= to_jstring(arg2);

  jvalue args[3];
  args[0].l= ja0;
  args[1].l= js1;
  args[2].l= js2;
  
  const char *field_class_name= arg0->java_parameter_class(); 
  
  char method_signature[256];
  method_signature[0]= '\0';
  strcat(method_signature, "(");
  object_name_to_jni_type(method_signature, field_class_name);
  strcat(method_signature, JNI_STRING);
  strcat(method_signature, JNI_STRING);
  strcat(method_signature, ")");
  strcat(method_signature, JNI_VOID);

  //fprintf(stderr, "method signature: %s\n", method_signature);
  
  jobject rv= new_java_object(class_name, method_signature, args);
  delete_global_reference(js1);
  delete_global_reference(js2);
  JNI_DBUG_RETURN("Java_context::new_java_object: obj, str, str", rv);
}


jobject Java_context::new_java_object(const char *class_name,
                                 const char *arg0, 
                                 const char *arg1, 
                                 const char *arg2, 
                                 const char *arg3) 
{
  JNI_DBUG_ENTER("Java_context::new_java_object: str, str, str, str");
  JNI_DBUG_PRINT("class_name=%s", class_name);
  JNI_DBUG_PRINT("arg0=%s", arg0);
  JNI_DBUG_PRINT("arg1=%s", arg1);
  JNI_DBUG_PRINT("arg2=%s", arg2);
  JNI_DBUG_PRINT("arg3=%s", arg3);
  
  jvalue args[4];
  args[0].l= to_jstring(arg0);
  args[1].l= to_jstring(arg1);
  args[2].l= to_jstring(arg2);
  args[3].l= to_jstring(arg3);

  jobject rv= new_java_object(class_name, FOUR_STRINGS_RETURN_VOID, args);
  delete_global_reference(args[0].l);
  delete_global_reference(args[1].l);
  delete_global_reference(args[2].l);
  delete_global_reference(args[3].l);
  JNI_DBUG_RETURN("Java_context::new_java_object: str, str, str, str", rv);
}


jobject Java_context::new_java_object(const char *class_name, 
                                      Java_object_parameter *arg0)
{
  JNI_DBUG_ENTER("Java_context::new_java_object: arg: Java_object_parameter");
  JNI_DBUG_PRINT("class_name=%s", class_name);
  JNI_DBUG_PRINT("arg0 class=<%s>", 
    arg==NULL ? "(null)" : arg0->java_parameter_class());
  
  jobject ja0= (arg0 == NULL) ? NULL : arg0->as_java_object();

  jvalue args[1];
  args[0].l= ja0;
  
  const char *field_class_name= arg0->java_parameter_class(); 
  
  char method_signature[256];
  method_signature[0]= '\0';
  strcat(method_signature, "(");
  object_name_to_jni_type(method_signature, field_class_name);
  strcat(method_signature, ")");
  strcat(method_signature, JNI_VOID);

  //fprintf(stderr, "method signature: %s\n", method_signature);
  
  jobject rv= new_java_object(class_name, method_signature, args);
  JNI_DBUG_RETURN("Java_context::new_java_object: arg: Java_object_parameter", 
    rv);
} 


jobject Java_context::new_java_object(const char *class_name, long long arg0)
{
  JNI_DBUG_ENTER("Java_context::new_java_object: arg: Java_object_parameter");
  JNI_DBUG_PRINT("class_name=%s", class_name);
  JNI_DBUG_PRINT("long long =%l", arg0);
  jvalue args[1];
  args[0].j= arg0;
  
  jobject rv= new_java_object(class_name, LONG_RETURN_VOID, args);
  JNI_DBUG_RETURN("Java_context::new_java_object: arg: long long", rv);
} 


jobject Java_context::new_java_object(const char *class_name,
                          Java_object_parameter *arg0, 
                          Java_object_parameter *arg1, 
                          const char *arg2)
{
  JNI_DBUG_ENTER("Java_context::new_java_object args: obj, obj, str");
  JNI_DBUG_PRINT("class_name=%s", class_name);
  JNI_DBUG_PRINT("arg0=<%s>", 
                 (arg0 == NULL) ? "(null)" : arg0->java_parameter_class());
  JNI_DBUG_PRINT("arg1=%s", 
                 arg1==NULL ? "(null)" : arg1->java_parameter_class());
  JNI_DBUG_PRINT("arg2=%s", arg2);
  
  jobject ja0= (arg0 == NULL) ? NULL : arg0->as_java_object();
  jobject ja1= arg1==NULL ? NULL : arg1->as_java_object();
  jstring js2= to_jstring(arg2);

  jvalue args[3];
  args[0].l= ja0;
  args[1].l= ja1;
  args[2].l= js2;
  
  const char *field0_class_name= arg0->java_parameter_class(); 
  const char *field1_class_name= arg1->java_parameter_class(); 
  
  char method_signature[256];
  method_signature[0]= '\0';
  strcat(method_signature, "(");
  object_name_to_jni_type(method_signature, field0_class_name);
  object_name_to_jni_type(method_signature, field1_class_name);
  strcat(method_signature, JNI_STRING);
  strcat(method_signature, ")");
  strcat(method_signature, JNI_VOID);

  //fprintf(stderr, "method signature: %s\n", method_signature);
  
  jobject rv= new_java_object(class_name, method_signature, args);
  delete_global_reference(js2);
  JNI_DBUG_RETURN("Java_context::new_java_object args: obj, obj, str", rv);
}


jobject Java_context::new_java_object(const char *class_name,
                          Java_object_parameter *arg0, 
                          Java_object_parameter *arg1)
{
  JNI_DBUG_ENTER("Java_context::new_java_object args: obj, obj");
  JNI_DBUG_PRINT("class_name=%s", class_name);
  JNI_DBUG_PRINT("arg0=<%s>", 
                 (arg0 == NULL) ? "(null)" : arg0->java_parameter_class());
  JNI_DBUG_PRINT("arg1=%s", 
                 arg1==NULL ? "(null)" : arg1->java_parameter_class());
  
  jobject ja0= (arg0 == NULL) ? NULL : arg0->as_java_object();
  jobject ja1= arg1==NULL ? NULL : arg1->as_java_object();
  
  jvalue args[2];
  args[0].l= ja0;
  args[1].l= ja1;
  
  const char *field0_class_name= arg0->java_parameter_class(); 
  const char *field1_class_name= arg1->java_parameter_class(); 
  
  char method_signature[256];
  method_signature[0]= '\0';
  strcat(method_signature, "(");
  object_name_to_jni_type(method_signature, field0_class_name);
  object_name_to_jni_type(method_signature, field1_class_name);
  strcat(method_signature, ")");
  strcat(method_signature, JNI_VOID);

  //fprintf(stderr, "method signature: %s\n", method_signature);
  
  jobject rv= new_java_object(class_name, method_signature, args);
  JNI_DBUG_RETURN("Java_context::new_java_object args: obj, obj, str", rv);
}


jobject Java_context::new_java_object(const char *class_name,
                          Java_object_parameter *arg0, 
                          long long arg1)
{
  JNI_DBUG_ENTER("Java_context::new_java_object args: obj, obj");
  JNI_DBUG_PRINT("class_name=%s", class_name);
  JNI_DBUG_PRINT("arg0=<%s>", 
                 (arg0 == NULL) ? "(null)" : arg0->java_parameter_class());
  JNI_DBUG_PRINT("arg1=%d", arg1);
  
  jobject ja0= (arg0 == NULL) ? NULL : arg0->as_java_object();
  
  jvalue args[2];
  args[0].l= ja0;
  args[1].j= arg1;
  
  const char *field0_class_name= arg0->java_parameter_class(); 
  
  char method_signature[256];
  method_signature[0]= '\0';
  strcat(method_signature, "(");
  object_name_to_jni_type(method_signature, field0_class_name);
  strcat(method_signature, JNI_LONG);
  strcat(method_signature, ")");
  strcat(method_signature, JNI_VOID);

  //fprintf(stderr, "method signature: %s\n", method_signature);
  
  jobject rv= new_java_object(class_name, method_signature, args);
  JNI_DBUG_RETURN("Java_context::new_java_object args: obj, obj, str", rv);
}


jobject Java_context::new_java_long(long long arg0)
{
  JNI_DBUG_ENTER("Java_context::new_java_long");
  jvalue args[1];
  args[0].j= arg0;

  jobject rv= new_java_object("java/lang/Long", LONG_RETURN_VOID, args);
  JNI_DBUG_RETURN("Java_context::new_java_long", rv);
}
    

void Java_context::call_void_method(jobject jobj, const char *method,
                                    const char *arg0) 
{
  JNI_DBUG_ENTER("Java_context::call_void_method");
  jvalue args[1];
  args[0].l= to_jstring(arg0);
  call_void_method_a(jobj, method, STRING_RETURN_VOID, args);
  delete_global_reference(args[0].l);
  JNI_DBUG_VOID_RETURN("Java_context::call_void_method");
}
    

void Java_context::call_void_method(jobject jobj, const char *method) 
{ 
  JNI_DBUG_ENTER("Java_context::call_void_method");
  jvalue args[0];
  call_void_method_a(jobj, method, EMPTY_RETURN_VOID, args);
  JNI_DBUG_VOID_RETURN("Java_context::call_void_method");
}


int Java_context::call_int_method(jobject jobj, const char *method, 
                                  const char *arg0) 
{
  JNI_DBUG_ENTER("Java_context::call_int_method");
  JNI_DBUG_PRINT("arg0: %s", arg0);
  
  jvalue args[1];
  args[0].l= to_jstring(arg0);
  int rv= call_int_method_a(jobj, method, STRING_RETURN_INT, args);
  delete_global_reference(args[0].l);
  JNI_DBUG_RETURN("Java_context::call_int_method", rv);
}


bool Java_context::call_boolean_method(jobject jobj, const char *method) 
{
  JNI_DBUG_ENTER("Java_context::call_boolean_method");
  jvalue args[0];
  bool rv= (bool) call_boolean_method_a(jobj, method, EMPTY_RETURN_BOOL, args);
  JNI_DBUG_RETURN("Java_context::call_boolean_method", rv);
}


int Java_context::call_int_method(jobject jobj, const char *method) 
{
  JNI_DBUG_ENTER("Java_context::call_int_method");
  jvalue args[0];
  int rv= call_int_method_a(jobj, method, EMPTY_RETURN_INT, args);
  JNI_DBUG_RETURN("Java_context::call_int_method", rv);
}


Jbyte_array *Java_context::call_byte_array_method(jobject jobj, 
                                               const char *method, 
                                               const char *arg) 
{
  JNI_DBUG_ENTER("Java_context::call_byte_array_method");
  jvalue args[1];
  args[0].l= to_jstring(arg);

  Jbyte_array *rv= call_byte_array_method_a(
                     jobj, method, STRING_RETURN_BYTE_ARRAY, args);
  delete_global_reference(args[0].l);
  JNI_DBUG_RETURN("Java_context::call_byte_array_method", rv);
}


Jbyte_array *Java_context::call_byte_array_method(jobject jobj, 
                                               const char *method,
                                               int arg0) 
{
  JNI_DBUG_ENTER("Java_context::call_byte_array_method");
  jvalue args[1];
  args[0].i= arg0;

  Jbyte_array *rv= call_byte_array_method_a(
                     jobj, method, INT_RETURN_BYTE_ARRAY, args);
  JNI_DBUG_RETURN("Java_context::call_byte_array_method", rv);
}


void Java_context::call_void_method_converting_string_to_bytes(jobject jobj, 
                                 const char *method, int arg0, const char *arg1) 
{
  JNI_DBUG_ENTER("Java_context::call_void_method_converting_string_to_bytes");
  jvalue args[2];
  args[0].i= arg0;
  args[1].l= to_java_byte_array(arg1);

  call_void_method_a(jobj, method, INT_BYTE_ARRAY_RETURN_VOID, args);
  delete_global_reference(args[1].l);
  JNI_DBUG_VOID_RETURN(
    "Java_context::call_void_method_converting_string_to_bytes");
}


void Java_context::call_void_method(jobject jobj, const char *method, 
                                    Java_object_parameter *arg0)
{
  JNI_DBUG_ENTER("Java_context::call_void_method");
  jvalue args[1];
  args[0].l= arg0->as_java_object();
  
  const char *field_class_name= arg0->java_parameter_class(); 
  
  char method_signature[10 + strlen(field_class_name)];
  method_signature[0]= '\0';
  strcat(method_signature, "(");
  object_name_to_jni_type(method_signature, field_class_name);
  strcat(method_signature, ")");
  strcat(method_signature, JNI_VOID);

  call_void_method_a(jobj, method, method_signature, args);
  JNI_DBUG_VOID_RETURN("Java_context::call_void_method");
}


void Java_context::call_void_method(jobject jobj, const char *method, 
                                    bool arg0, 
                                    const char *arg1, 
                                    const char *arg2,
                                    Java_object_parameter *arg3)
{
  JNI_DBUG_ENTER("Java_context::call_void_method");
  jvalue args[4];
  args[0].z= arg0;
  args[1].l= to_jstring(arg1);
  args[2].l= to_jstring(arg2);
  args[3].l= arg3->as_java_object();
  
  char method_signature[1024];
  method_signature[0]= '\0';
  strcat(method_signature, "(");
  strcat(method_signature, JNI_BOOL);
  strcat(method_signature, JNI_STRING);
  strcat(method_signature, JNI_STRING);
  object_name_to_jni_type(method_signature, arg3->java_parameter_class());
  strcat(method_signature, ")");
  strcat(method_signature, JNI_VOID);

  call_void_method_a(jobj, method, method_signature, args);
  delete_global_reference(args[1].l);
  delete_global_reference(args[2].l);
  JNI_DBUG_VOID_RETURN("Java_context::call_void_method");
}


void Java_context::call_void_method(jobject jobj, const char *method, 
                                     char *argv[], int argc)
 {
  JNI_DBUG_ENTER("Java_context::call_void_method");
  jvalue args[1];
  jobjectArray jsa=  to_string_array(argv, argc);
  args[0].l= jsa;
  
  char method_signature[256];
  method_signature[0]= '\0';
  strcat(method_signature, "([");
  strcat(method_signature, JNI_STRING);
  strcat(method_signature, ")");
  strcat(method_signature, JNI_VOID);
 	
  call_void_method_a(jobj, method, method_signature, args);

  release_java_string_array(jsa, argc);
}
  

jobject Java_context::get_static_instance_field(const char *class_name, 
                                                const char *field_name)
{
  JNI_DBUG_ENTER("Java_context::get_static_instance_field");
  jobject rv=  get_static_object_field(class_name, field_name, class_name);
  JNI_DBUG_RETURN("Java_context::get_static_instance_field", rv);
}


jobject Java_context::get_static_object_field(const char *class_name, 
                                              const char *field_name, 
                                              const char *field_class)
{
  JNI_DBUG_ENTER("Java_context::get_static_object_field");
  char field_signature[strlen(field_class)+3];
  field_signature[0]= '\0';
  object_name_to_jni_type(field_signature, field_class);
  
  jclass cls= get_java_class(class_name);
  if (cls == NULL)
  {
    fprintf(stderr, "The 'jclass' is null for \"%s\"\n", class_name);
    JNI_DBUG_RETURN("Java_context::get_static_object_field", NULL);
  }

  jfieldID fieldID= get_static_field_id(cls, class_name, 
                                        field_name, field_signature);
  if (fieldID == NULL)
  {
    fprintf(stderr, 
           "The 'jfieldID' is NULL for class: %s field: %s type: %s\n", 
           class_name, field_name, field_class);
    JNI_DBUG_RETURN("Java_context::get_static_object_field", NULL);
  }  

  jobject lobj= env->GetStaticObjectField(cls, fieldID);
  env->DeleteLocalRef(cls);
  jobject rv= to_global_reference(lobj);
  JNI_DBUG_RETURN("Java_context::get_static_object_field", rv);
}


jobject Java_context::call_object_method(jobject jobj, const char *method)
{
  JNI_DBUG_ENTER("Java_context::call_object_method");
  jobject rv= call_object_method(jobj, method, "java/lang/Object");
  JNI_DBUG_RETURN("Java_context::call_object_method", rv);
}


jobject Java_context::call_object_method(jobject jobj, 
                                         const char *method, 
                                         const char *return_class_name)
{
  JNI_DBUG_ENTER("Java_context::call_object_method");
  char method_signature[256];
  method_signature[0]= '\0';
  strcat(method_signature, "()");
  object_name_to_jni_type(method_signature, return_class_name);

  jvalue args[0];
  jobject rv= call_object_method_a(jobj, method, method_signature, args);
  JNI_DBUG_RETURN("Java_context::call_object_method", rv);
}


jobject Java_context::call_object_method(jobject jobj, 
                             const char *method, 
                             const char *return_class_name,
                             const char *arg0)
{
  JNI_DBUG_ENTER("Java_context::call_object_method");
  JNI_DBUG_PRINT("method=%s", method);
  JNI_DBUG_PRINT("return_class_name=%s", return_class_name);
  JNI_DBUG_PRINT("arg0=%s", arg0);
  jvalue args[1];
  args[0].l= to_jstring(arg0);

  char method_signature[256];
  method_signature[0]= '\0';
  strcat(method_signature, "(");
  strcat(method_signature, JNI_STRING);
  strcat(method_signature, ")");
  object_name_to_jni_type(method_signature, return_class_name);

  JNI_DBUG_PRINT("method_signature=%s", method_signature);

  jobject rv= call_object_method_a(jobj, method, method_signature, args);

  delete_global_reference(args[0].l);
  JNI_DBUG_RETURN("Java_context::call_object_method", rv);
}


jobject Java_context::call_object_method_obj(jobject jobj, 
                             const char *method, 
                             const char *arg0)
{
  JNI_DBUG_ENTER("Java_context::call_object_method");
  JNI_DBUG_PRINT("method=%s", method);
  JNI_DBUG_PRINT("return_class_name=%s", return_class_name);
  JNI_DBUG_PRINT("arg0=%s", arg0);
  jvalue args[1];
  args[0].l= to_jstring(arg0);

  jobject rv= call_object_method_a(jobj, method, OBJECT_RETURN_OBJECT, args);

  delete_global_reference(args[0].l);
  JNI_DBUG_RETURN("Java_context::call_object_method", rv);
}


bool Java_context::call_boolean_method_obj(jobject jobj, 
                             const char *method, 
                             const char *arg0)
{
  JNI_DBUG_ENTER("Java_context::call_object_method");
  JNI_DBUG_PRINT("method=%s", method);
  JNI_DBUG_PRINT("arg0=%s", arg0);
  jvalue args[1];
  args[0].l= to_jstring(arg0);

  bool rv= (bool) call_boolean_method_a(jobj, method, OBJECT_RETURN_BOOL, args);

  delete_global_reference(args[0].l);
  JNI_DBUG_RETURN("Java_context::call_object_method", rv);
}


jobject Java_context::call_object_method(jobject jobj, 
                             const char *method, 
                             const char *return_class_name,
                             char arg0,
                             char arg1)
{
  JNI_DBUG_ENTER("Java_context::call_object_method");
  jvalue args[2];
  args[0].c= arg0;
  args[1].c= arg1;

  char method_signature[256];
  method_signature[0]= '\0';
  strcat(method_signature, "(CC)");
  object_name_to_jni_type(method_signature, return_class_name);

  jobject rv= call_object_method_a(jobj, method, method_signature, args);
  JNI_DBUG_RETURN("Java_context::call_object_method", rv);
}


jobject Java_context::call_object_method_object_param(jobject jobj, 
                             const char *method, 
                             const char *arg0)
{
  JNI_DBUG_ENTER("Java_context::call_object_method");
  jvalue args[1];
  args[0].l= to_jstring(arg0);

  char method_signature[256];
  method_signature[0]= '\0';
  strcat(method_signature, OBJECT_RETURN_OBJECT);

  jobject rv= call_object_method_a(jobj, method, method_signature, args);
  JNI_DBUG_RETURN("Java_context::call_object_method", rv);
}


void Java_context::to_string(jobject jobj, char *buf, int buf_size)
{
  JNI_DBUG_ENTER("Java_context::to_string");
  call_string_method(jobj, "toString", buf, buf_size);
  JNI_DBUG_VOID_RETURN("Java_context::to_string");
}


void Java_context::call_string_method(jobject jobj, char *method_name, 
                                      char *buf, int buf_size)
{
  JNI_DBUG_ENTER("Java_context::call_string_method");
  if (jobj == NULL)
  {
    fprintf(stderr, "'jobject' is NULL\n");
    JNI_DBUG_VOID_RETURN("Java_context::call_string_method");
  }
  jclass cls= env->GetObjectClass(jobj);
   
  jmethodID methodId= get_method_id(cls, method_name, EMPTY_RETURN_STRING);
  env->DeleteLocalRef(cls);
  jvalue args[0];
  if (methodId == NULL)
  {
    fprintf(stderr, "'jmethodID' is NULL for \"%s\"\n", method_name);
    JNI_DBUG_VOID_RETURN("Java_context::call_string_method");
  }  
  jstring jstr= (jstring) env->CallObjectMethodA(jobj, methodId, args);
  const char *str= env->GetStringUTFChars(jstr, 0);
  buf[0]= '\0';
  strncat(buf, str, buf_size-1);
  env->ReleaseStringUTFChars(jstr, str);
  JNI_DBUG_VOID_RETURN("Java_context::call_string_method");
}


void Java_context::get_class_name(jobject obj, char *buf, int buf_length) 
{
  JNI_DBUG_ENTER("Java_context::get_class_name");
  if (obj == NULL)
  {
    buf[0]= '\0';
  	strncat(buf, "(null)", buf_length);
    return;
  }
  jobject jobjclass= call_object_method(obj, "getClass", "java/lang/Class");
  jobject class_name= call_object_method(jobjclass, "getName", 
                                         "java/lang/String");
  jobject class_name_slash= call_object_method(class_name, "replace", 
                                               "java/lang/String", '.', '/');
  
  to_string(class_name_slash, buf, buf_length);
  JNI_DBUG_VOID_RETURN("Java_context::get_class_name");
}


void Java_context::delete_global_reference(jobject jobj)
{
  env->DeleteGlobalRef(jobj);
}


// private methods:

void Java_context::object_name_to_jni_type(char *buf, const char *class_name)
{
  JNI_DBUG_ENTER(
    "Java_context::object_name_to_jni_type class_name, signature, jargs");
  strcat(buf, "L");
  strcat(buf, class_name);
  strcat(buf, ";");
  // fprintf("in angle brackets: <%s>", buf);
  JNI_DBUG_VOID_RETURN("Java_context::object_name_to_jni_type");
}


jobject Java_context::new_java_object(const char *class_name, 
                                const char *signature,
                                jvalue *args) 
{
  jmethodID methodId;
  jobject lobj;
  JNI_DBUG_ENTER("Java_context::new_java_object class_name, signature, jargs");
  JNI_DBUG_PRINT("getting jclass <%s> ...", class_name);
  jclass cls= get_java_class(class_name);
  if (cls == NULL) goto err;
  JNI_DBUG_PRINT("getting jmethodID <init> with signature: %s ...", signature);
  methodId= get_method_id(cls, "<init>", signature);

  if (methodId == NULL)
  {
    fprintf(stderr, "jmethodID is NULL for constructor\n");
    env->DeleteLocalRef(cls);
    JNI_DBUG_RETURN("Java_context::new_java_object", NULL);
  }

  JNI_DBUG_PRINT("creating new object ...%s", "");
  
  lobj= env->NewObjectA(cls, methodId, args);
  env->DeleteLocalRef(cls);
  JNI_DBUG_PRINT("new object: %p", lobj);
  if (lobj == NULL) 
  {
    fprintf(stderr, "NULL returned. No object created.\n");
    fprintf(stderr, "jclass <%s> ...\n", class_name);
    fprintf(stderr, "jmethodID <init> with signature: %s ...\n", signature);
    if_java_exception_occurred_describe();
err:
    JNI_DBUG_RETURN(
      "ERROR: Java_context::new_java_object class_name, signature, jargs", 
      NULL);
  }
  jobject jobj= to_global_reference(lobj);
  JNI_DBUG_RETURN("Java_context::new_java_object class_name, signature, jargs", 
    jobj);
}                               	


jint Java_context::call_int_method_a(jobject jobj,
                               const char *method_name,
                               const char *signature,
                               jvalue *args) 
{
  JNI_DBUG_ENTER("Java_context::call_int_method_a");
  //fprintf(stderr,  "jobject jobj: %p", obj));
  JNI_DBUG_PRINT("method name: %s", method_name);
  JNI_DBUG_PRINT("method signature: %s", signature);
  
  // JNI_DBUG_PRINT("methodName: %s", methodName);
  // JNI_DBUG_PRINT("signature: %s", signature);
  if (jobj == NULL)
  {
    fprintf(stderr, "jobject is NULL\n");
    JNI_DBUG_RETURN("Java_context::call_int_method_a", 0);
  }

  jclass cls= env->GetObjectClass(jobj);
   
  jmethodID methodId= get_method_id(cls, method_name, signature);
  env->DeleteLocalRef(cls);
  if (methodId == NULL)
  {
    fprintf(stderr, "jmethodID is NULL for \"%s\"\n", method_name);
    JNI_DBUG_RETURN("Java_context::call_int_method_a", 0);
  }
  jint rv= env->CallIntMethodA(jobj, methodId, args);
  JNI_DBUG_RETURN("Java_context::call_int_method_a", rv);
}


jobject Java_context::call_object_method_a(jobject jobj,
                               const char *method_name,
                               const char *signature,
                               jvalue *args) 
{
  JNI_DBUG_ENTER("Java_context::call_object_method_a");
  JNI_DBUG_PRINT("jobject obj: %p", jobj);
  JNI_DBUG_PRINT("method name: %s", method_name);
  JNI_DBUG_PRINT("method signature: %s", signature);
  
  JNI_DBUG_PRINT("methodName: %s", method_name);
  JNI_DBUG_PRINT("signature: %s", signature);
  if (jobj == NULL)
  {
    fprintf(stderr, "jobject is NULL\n");
    JNI_DBUG_RETURN("Java_context::call_object_method_a", NULL);
  }

  jclass cls= env->GetObjectClass(jobj);
   
  jmethodID methodId= get_method_id(cls, method_name, signature);
  env->DeleteLocalRef(cls);

  if (methodId == NULL)
  {
    fprintf(stderr, "jmethodID is NULL for \"%s\"\n", method_name);
    JNI_DBUG_RETURN("Java_context::call_object_method_a", NULL);
  }

  jobject lobj= env->CallObjectMethodA(jobj, methodId, args);
  jobject rv= to_global_reference(lobj);
  JNI_DBUG_RETURN("Java_context::call_object_method_a", rv);
}


jboolean Java_context::call_boolean_method_a(jobject jobj,
                               const char *method_name,
                               const char *signature,
                               jvalue *args) 
{
  JNI_DBUG_ENTER("Java_context::call_boolean_method_a");
  if (jobj == NULL)
  {
    fprintf(stderr, "jobject is NULL\n");
    JNI_DBUG_RETURN("Java_context::call_boolean_method_a", false);
  }

  jclass cls= env->GetObjectClass(jobj);
   
  jmethodID methodId= get_method_id(cls, method_name, signature);

  if (methodId == NULL)
  {
    fprintf(stderr, "jmethodID is NULL for \"%s\"\n", method_name);
    JNI_DBUG_RETURN("Java_context::call_boolean_method_a", false);
  }

  env->DeleteLocalRef(cls);
  jboolean rv= env->CallBooleanMethodA(jobj, methodId, args);
  JNI_DBUG_RETURN("Java_context::call_boolean_method_a", rv);
}


void Java_context::call_void_method_a(jobject jobj,
                               const char *method_name,
                               const char *signature,
                               jvalue *args) 
{
  JNI_DBUG_ENTER("Java_context::call_void_method_a");
  if (jobj == NULL)
  {
    fprintf(stderr, "jobject is NULL\n");
    JNI_DBUG_VOID_RETURN("Java_context::call_void_method_a");
  }

  jclass cls= env->GetObjectClass(jobj);
  jmethodID methodId= get_method_id(cls, method_name, signature);
  env->DeleteLocalRef(cls);

  if (methodId == NULL)
  {
    fprintf(stderr, "jmethodID is NULL for \"%s\"\n", method_name);
    JNI_DBUG_VOID_RETURN("Java_context::call_void_method_a");
  }

  env->CallVoidMethodA(jobj, methodId, args);
  JNI_DBUG_VOID_RETURN("Java_context::call_void_method_a");
}



Jbyte_array *Java_context::call_byte_array_method_a(jobject jobj,
                               const char *method_name,
                               const char *signature,
                               jvalue *args) 
{
  JNI_DBUG_ENTER("Java_context::call_byte_array_method_a");
  if (jobj == NULL)
  {
    fprintf(stderr, "jobject is NULL\n");
    JNI_DBUG_RETURN("Java_context::call_byte_array_method_a", NULL);
  }
  jclass cls= env->GetObjectClass(jobj);
  jmethodID methodId= get_method_id(cls, method_name, signature);
  if (methodId == NULL)
  {
    fprintf(stderr, "jmethodID is NULL for \"%s\"\n", method_name);
    JNI_DBUG_RETURN("Java_context::call_byte_array_method_a", NULL);
  }
  jbyteArray jbarr= (jbyteArray) env->CallObjectMethodA(jobj, methodId, args);
  Jbyte_array *rv= new Jbyte_array(get_array_length(jbarr), 
                                   get_byte_array_elements(jbarr));
  env->DeleteLocalRef(cls);
  env->DeleteLocalRef(jbarr);
  JNI_DBUG_RETURN("Java_context::call_byte_array_method_a", rv);
}


jsize Java_context::get_array_length(jarray jarr) 
{
  JNI_DBUG_ENTER("Java_context::get_array_length");
  if (jarr == NULL) 
  {
    JNI_DBUG_RETURN("Java_context::get_array_length", -1);
  }

  jsize rv= env->GetArrayLength(jarr);
  JNI_DBUG_RETURN("Java_context::get_array_length", rv);
}


jbyte *Java_context::get_byte_array_elements(jbyteArray jbarr) 
{
  JNI_DBUG_ENTER("Java_context::get_byte_array_elements");
  if (jbarr == NULL)
  { 
    JNI_DBUG_RETURN("Java_context::get_byte_array_elements", NULL);
  }
  
  jboolean isCopy; 
  jbyte *rv= env->GetByteArrayElements(jbarr, &isCopy);
  JNI_DBUG_RETURN("Java_context::get_byte_array_elements", rv);
}


void Java_context::if_java_exception_occurred_describe() 
{
  JNI_DBUG_ENTER("Java_context::if_java_exception_occurred_describe");
  if (env->ExceptionOccurred())
    env->ExceptionDescribe();
  JNI_DBUG_VOID_RETURN("Java_context::if_java_exception_occurred_describe");
}


jclass Java_context::get_java_class(const char *class_name) 
{
  JNI_DBUG_ENTER("Java_context::get_java_class");
  jclass cls= env->FindClass(class_name);
  if (cls == NULL) 
  {
    fprintf(stderr, "Can't find class: %s", class_name);
    jclass jsys= env->FindClass("System");
    if (jsys == NULL) goto end;
    const char *sig= STRING_RETURN_STRING;
    jmethodID methodId= env->GetStaticMethodID(jsys, "getProperty", sig);
    jvalue args[1];
    args[0].l= to_jstring("java.class.path");
    jobject jstr= env->CallStaticObjectMethodA(jsys, methodId, args);
    env->DeleteLocalRef(jsys);
    delete_global_reference(args[0].l);
    char buf[2048];
    to_string(jstr, buf, 2048);
    env->DeleteLocalRef(jstr);
    fprintf(stderr, "Syste.getProperty(\"java.class.path\")=%s", buf);
    // throw(1);
  }
end:
  JNI_DBUG_PRINT("jclass= %p", cls);
  JNI_DBUG_RETURN("Java_context::get_java_class", cls);
}


void Java_context::find_class_name(jclass cls, char *buf, int buf_size)
{
  JNI_DBUG_ENTER("Java_context::find_class_name");
  buf[0]= '\0';
  JNI_DBUG_PRINT("jclass= %p", cls);
  jmethodID getName= env->GetMethodID(cls, "toString", EMPTY_RETURN_STRING);
  JNI_DBUG_PRINT("getName= %p", getName);
  jstring name= (jstring)env->CallObjectMethod(cls, getName);
  JNI_DBUG_PRINT("name= %p", name);
  const char *str= env->GetStringUTFChars(name, 0);
  buf[0]= '\0';
  strncat(buf, str, buf_size-1);
  JNI_DBUG_VOID_RETURN("Java_context::find_class_name");
}


jmethodID Java_context::get_method_id(jclass cls,
                                      const char *method_name, 
                                      const char *signature) 
{
  JNI_DBUG_ENTER("Java_context::get_method_id");
  jmethodID methodId= env->GetMethodID(cls, method_name, signature);
    
  if (methodId == NULL) 
  {
    fprintf(stderr, "Can't find method: %s\n", method_name);
    fprintf(stderr, " with signature: %s\n", signature);
    fprintf(stderr, " of class: %p\n", cls);
    int buf_size= 1024;
    char class_name[buf_size];
    find_class_name(cls, class_name, buf_size);
    fprintf(stderr, " of class named: %s\n", class_name);
    // throw(1);
  }
  JNI_DBUG_RETURN("Java_context::get_method_id", methodId);    
}


int Java_context::position_of_null(const char *str)
{
  JNI_DBUG_ENTER("Java_context::position_of_null");
  int i= 0;
  while (str[i] != '\0')
    i++;
  
  if (i > 512 || i < 0) 
  {
     fprintf(stderr, "this is an odd string:%s", str);
  }
  JNI_DBUG_RETURN("Java_context::position_of_null", i);
}


jfieldID Java_context::get_static_field_id(jclass cls,
                                           const char *class_name, 
                                           const char *field_name, 
                                           const char *sig)
{
  JNI_DBUG_ENTER("Java_context::get_static_field_id");
  jfieldID jfID= env->GetStaticFieldID(cls, field_name, sig);
  if (jfID == NULL) 
  {
    fprintf(stderr, "Can't find static field: %s\n", field_name);
    fprintf(stderr, " of class: %s\n", class_name);
    fprintf(stderr, " with signature: %s\n", sig);
    // throw(1);
  }
  
  JNI_DBUG_RETURN("Java_context::get_static_field_id", jfID);
}


jobject Java_context::to_global_reference(jobject lref)
{
  JNI_DBUG_ENTER("Java_context::to_global_reference");
  jobject gref= env->NewGlobalRef(lref);
  env->DeleteLocalRef(lref);
  JNI_DBUG_RETURN("Java_context::to_global_reference", gref);
}


jobjectArray Java_context::to_string_array(char *argv[], int argc)
{
  JNI_DBUG_ENTER("Java_context::to_string_array");
  jobjectArray jsa;
  jclass strcls= env->FindClass("java/lang/String");
  jsa= env->NewObjectArray(argc, strcls, NULL);
  for(int i= 0; i< argc; i++)
  {
    jstring js1= to_jstring(argv[i]);
    env->SetObjectArrayElement(jsa, i, js1);
  }
  JNI_DBUG_RETURN("Java_context::to_string_array", jsa);
}


void Java_context::release_java_string_array(jobjectArray jsa, int argc)
{
  JNI_DBUG_ENTER("Java_context::release_java_string_array");
  for(int i= 0; i< argc; i++)
  {
    delete_global_reference(env->GetObjectArrayElement(jsa, i));
  }
  env->DeleteLocalRef(jsa);
  JNI_DBUG_VOID_RETURN("Java_context::release_java_string_array");
}

bool Java_context::register_natives(jclass cls, const JNINativeMethod *methods, int count)
{
  JNI_DBUG_ENTER("Java_context::register_natives");
  bool fail= false;
  if (env->RegisterNatives(cls, methods, count))
    fail= true;
  JNI_DBUG_RETURN("Java_context::register_natives", fail);
}
/* END java_context.cc */
