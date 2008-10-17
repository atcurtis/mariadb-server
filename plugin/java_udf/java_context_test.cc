#include "java_context.h"
#include "test_utils.h"
#include "jvm_singleton.h"
#include "jvm_interface.h"
#include "jobject_wrapper.h"
#include <jni.h>
#include <stdio.h>
#include <string.h>
  
const char *TEST_OBJECT_CLASS_NAME= "com/mysql/jnitest/TestObject";

class Test_object : public Java_object_parameter
{
public:
  Test_object(Java_context *java, const char *arg0) : Java_object_parameter()
  {
    _java= java;
    _jobj= _java->new_java_object(TEST_OBJECT_CLASS_NAME, arg0);	
  }
  
  ~Test_object()
  {
  	Jvm *jvm= Jvm_singleton::get();
  	Java_context *java= jvm->attach();
    java->delete_global_reference(_jobj);
    jvm->detach();	
  }
  const char *java_parameter_class()
  {
    return TEST_OBJECT_CLASS_NAME;
  }
  jobject as_java_object()
  {
    return _jobj;
  }
  
private:
  Java_context *_java;
  jobject _jobj;
};

void test_new_java_object() 
{
  printf(".");
  Jvm *jvm= Jvm_singleton::get();
  Java_context *java= jvm->attach();
  jobject jobj1= java->new_java_object(TEST_OBJECT_CLASS_NAME);
  
  assert_not_NULL(jobj1, TEST_OBJECT_CLASS_NAME);
  jvm->detach();
}

void test_new_java_object_string_arg() 
{
  printf(".");
  Jvm *jvm= Jvm_singleton::get();
  Java_context *java= jvm->attach();
  
  char *arg0= "foo";

  jobject jobj1= java->new_java_object(TEST_OBJECT_CLASS_NAME, arg0);
  
  assert_not_NULL(jobj1, TEST_OBJECT_CLASS_NAME);
  
  char buf[100];
  java->to_string(jobj1, buf, 100);
  assert_string_equals(buf, arg0, "test_new_java_object_string_arg to_string");
  jvm->detach();
}

void test_new_java_object_testobject_str_str()
{
  printf(".");
  Jvm *jvm= Jvm_singleton::get();
  Java_context *java= jvm->attach();
  
  
  Test_object *arg0= new Test_object(java, "foo");
  char *arg1= "bar"; 
  char *arg2= "baz"; 
  jobject jobj1= java->new_java_object(TEST_OBJECT_CLASS_NAME, 
                                       arg0, arg1, arg2);
  
  assert_not_NULL(jobj1, TEST_OBJECT_CLASS_NAME);
  char buf[100];
  java->to_string(jobj1, buf, 100);
  char *expected= "[foo] bar baz";
  assert_string_equals(buf, expected, "to_string");
  jvm->detach();
}

void test_new_java_object_testobject_arg()
{
  printf(".");
  Jvm *jvm= Jvm_singleton::get();
  Java_context *java= jvm->attach();
  
  Test_object *arg0= new Test_object(java, "foo");

  jobject jobj1= java->new_java_object(TEST_OBJECT_CLASS_NAME, arg0);
  
  assert_not_NULL(jobj1, TEST_OBJECT_CLASS_NAME);

  char buf[100];
  java->to_string(jobj1, buf, 100);
  assert_string_equals(buf, "foo", "to_string");

  jvm->detach();
}

void test_new_java_object_testobject_strarray_str()
{
  printf(".");
  Jvm *jvm= Jvm_singleton::get();
  Java_context *java= jvm->attach();
  
  
  Test_object *arg0= new Test_object(java, "foo");
  char argbuf[1024];
  memset(argbuf, 0, 1024);
  strncat(argbuf, "bar", 1024);
  
  int argc1= 2;
  char *argv1[argc1];
  argv1[0]= "bar";
  argv1[1]= "biz";
     
  char *arg2= "baz";
  jobject jobj1= java->new_java_object(TEST_OBJECT_CLASS_NAME, 
                                       arg0, argv1, argc1, arg2);
  
  assert_not_NULL(jobj1, TEST_OBJECT_CLASS_NAME);

  char buf[100];
  java->to_string(jobj1, buf, 100);
  char *expected= "[foo] [bar, biz] baz";
  assert_string_equals(buf, expected, "to_string");

  jvm->detach();
}

void test_new_java_object_4strs() 
{
  printf(".");
  Jvm *jvm= Jvm_singleton::get();
  Java_context *java= jvm->attach();
  
  
  char *arg0= "foo";
  char *arg1= "bar"; 
  char *arg2= "baz";
  char *arg3= "wiz";
   
  jobject jobj1= java->new_java_object(TEST_OBJECT_CLASS_NAME, arg0, arg1, arg2, arg3);
  assert_not_NULL(jobj1, TEST_OBJECT_CLASS_NAME);

  char buf[100];
  java->to_string(jobj1, buf, 100);
  char *expected= "foo bar baz wiz";

  assert_string_equals(buf, expected, "to_string");

  jvm->detach();
}

void test_new_java_object_long() 
{
  printf(".");
  Jvm *jvm= Jvm_singleton::get();
  Java_context *java= jvm->attach();
  
  long long arg0= 7;

  jobject jobj1= java->new_java_object(TEST_OBJECT_CLASS_NAME, arg0);
  
  assert_not_NULL(jobj1, TEST_OBJECT_CLASS_NAME);
  
  char buf[100];
  java->to_string(jobj1, buf, 100);
  assert_string_equals(buf, "7", "to_string");
  jvm->detach();
}


void test_new_java_long() 
{
  printf(".");
  Jvm *jvm= Jvm_singleton::get();
  Java_context *java= jvm->attach();
  
  long long arg0= 7;

  jobject jobj1= java->new_java_long(arg0);
  
  assert_not_NULL(jobj1, TEST_OBJECT_CLASS_NAME);
  
  char buf[100];
  java->to_string(jobj1, buf, 100);
  assert_string_equals(buf, "7", "to_string");

  java->get_class_name(jobj1, buf, 100);
  assert_string_equals(buf, "java/lang/Long", "class name");
  
  Jobject_wrapper wrapped(java, jobj1);
  assert_string_equals(wrapped.java_parameter_class(), "java/lang/Long", 
                       "wrapped class name");

  jvm->detach();
}

void test_new_java_long_with_int() 
{
  printf(".");
  Jvm *jvm= Jvm_singleton::get();
  Java_context *java= jvm->attach();
  
  int arg0= 7;

  jobject jobj1= java->new_java_long(arg0);
  
  assert_not_NULL(jobj1, TEST_OBJECT_CLASS_NAME);
  
  char buf[100];
  java->to_string(jobj1, buf, 100);
  assert_string_equals(buf, "7", "to_string");

  java->get_class_name(jobj1, buf, 100);
  assert_string_equals(buf, "java/lang/Long", "class name");
  
  Jobject_wrapper wrapped(java, jobj1);
  assert_string_equals(wrapped.java_parameter_class(), "java/lang/Long", 
                       "wrapped class name");

  jvm->detach();
}


void test_call_void_method() 
{
  printf(".");
  Jvm *jvm= Jvm_singleton::get();
  Java_context *java= jvm->attach();
  
  
  jobject jobj1= java->new_java_object(TEST_OBJECT_CLASS_NAME);
  
  const char *method= "resetData";
  java->call_void_method(jobj1, method);

  char buf[100];
  java->to_string(jobj1, buf, 100);
  char *expected= "reset";

  assert_string_equals(buf, expected, "to_string");
  
  jvm->detach();
}


void test_call_void_method_str_arg() 
{
  printf(".");
  Jvm *jvm= Jvm_singleton::get();
  Java_context *java= jvm->attach();
  
  
  jobject jobj1= java->new_java_object(TEST_OBJECT_CLASS_NAME);
  
  java->call_void_method(jobj1, "setData", "foo");

  char buf[100];
  java->to_string(jobj1, buf, 100);
  assert_string_equals(buf, "foo", "to_string");
  
  jvm->detach();
}

void test_call_void_method_arg_obj() 
{
  printf(".");
  Jvm *jvm= Jvm_singleton::get();
  Java_context *java= jvm->attach();
  
  Test_object arg0(java, "foo");
  
  jobject jobj1= java->new_java_object(TEST_OBJECT_CLASS_NAME);
  
  java->call_void_method(jobj1, "setData", &arg0);

  char buf[100];
  java->to_string(jobj1, buf, 100);
  assert_string_equals(buf, "[foo]", "to_string");
  
  jvm->detach();
}
                        
void test_call_void_method_4args() 
{
  printf(".");
  Jvm *jvm= Jvm_singleton::get();
  Java_context *java= jvm->attach();
  
  bool arg0= true; 
  char *arg1= "foo"; 
  char *arg2= "bar";
  Test_object arg3(java, "baz");
  
  jobject jobj1= java->new_java_object(TEST_OBJECT_CLASS_NAME);
  
  java->call_void_method(jobj1, "setData", arg0, arg1, arg2, &arg3);

  char buf[100];
  java->to_string(jobj1, buf, 100);
  assert_string_equals(buf, "true foo bar [baz]", "to_string");
  
  jvm->detach();
}

void test_call_void_method_strarray() 
{
  printf(".");
  Jvm *jvm= Jvm_singleton::get();
  Java_context *java= jvm->attach();

  int argc= 2;
  char *argv[argc];
  argv[0]= "bar";
  argv[1]= "biz";
     
  jobject jobj1= java->new_java_object(TEST_OBJECT_CLASS_NAME);
    
  assert_not_NULL(jobj1, TEST_OBJECT_CLASS_NAME);
  
  java->call_void_method(jobj1, "setData", argv, argc);

  char buf[100];
  java->to_string(jobj1, buf, 100);
  assert_string_equals(buf, "[bar, biz]", "to_string");
  
  jvm->detach();
}

void test_call_int_method() 
{
  printf(".");
  Jvm *jvm= Jvm_singleton::get();
  Java_context *java= jvm->attach();
  
  
  jobject jobj1= java->new_java_object(TEST_OBJECT_CLASS_NAME);
  
  int i= java->call_int_method(jobj1, "dataLength");

  assert_ints_equal(i, 7, "dataLength of 'No Args'");

  jvm->detach();
}


void test_call_int_method_str() 
{
  printf(".");
  Jvm *jvm= Jvm_singleton::get();
  Java_context *java= jvm->attach();
  
  jobject jobj1= java->new_java_object(TEST_OBJECT_CLASS_NAME);	

  int i= java->call_int_method(jobj1, "dataLength", "foo");

  assert_ints_equal(i, 3, "dataLength of foo");

  jvm->detach();
}

void test_call_boolean_method() 
{
  printf(".");
  Jvm *jvm= Jvm_singleton::get();
  Java_context *java= jvm->attach();
  
  Test_object foo(java, "even letters");
  
  bool b= java->call_boolean_method(foo.as_java_object(), "even");

  assert_true(b, "even");

  jvm->detach();
}

void test_call_byte_array_method_str() 
{
  printf(".");
  Jvm *jvm= Jvm_singleton::get();
  Java_context *java= jvm->attach();
  
  
  jobject jobj1= java->new_java_object(TEST_OBJECT_CLASS_NAME);
  
  char *method= "toBytes"; 
  char *arg0= "foo";
  Jbyte_array *jba= java->call_byte_array_method(jobj1, method, arg0);

  assert_false(jba->is_null(), "is_null()");
  assert_ints_equal(jba->length(), 3, "length");

  assert_ints_equal(jba->get(0), 'f', "jba->get(0)");
  assert_ints_equal(jba->get(1), 'o', "jba->get(1)");
  assert_ints_equal(jba->get(2), 'o', "jba->get(2)");
  
  delete jba;
  jvm->detach();
}

void test_call_byte_array_method_int() 
{
  printf(".");
  Jvm *jvm= Jvm_singleton::get();
  Java_context *java= jvm->attach();
  
  jobject jobj1= java->new_java_object(TEST_OBJECT_CLASS_NAME);
  
  char *method= "toBytes"; 
  int arg0= 567;
  Jbyte_array *jba= java->call_byte_array_method(jobj1, method, arg0);

  assert_false(jba->is_null(), "is_null()");
  assert_ints_equal(jba->length(), 3, "length");

  assert_ints_equal(jba->get(0), '5', "jba->get(0)");
  assert_ints_equal(jba->get(1), '6', "jba->get(1)");
  assert_ints_equal(jba->get(2), '7', "jba->get(2)");
  
  delete jba;
  jvm->detach();
}

void test_call_void_method_converting_string_to_bytes() 
{
  printf(".");
  Jvm *jvm= Jvm_singleton::get();
  Java_context *java= jvm->attach();
  
  
  jobject jobj1= java->new_java_object(TEST_OBJECT_CLASS_NAME);
  
  char *method= "setData"; 
  int arg0= 7;
  char *arg1= "foo";
  java->call_void_method_converting_string_to_bytes(jobj1, method, arg0, arg1);

  char buf[100];
  java->to_string(jobj1, buf, 100);
  assert_string_equals(buf, "7foo", "to_string");
  
  jvm->detach();
}

void test_get_static_instance_field() 
{
  printf(".");
  Jvm *jvm= Jvm_singleton::get();
  Java_context *java= jvm->attach();
  
  char *TEST_OBJECT_CLASS_NAME= "java/lang/Boolean";
  char *field_name= "TRUE";
  jobject jobj1= java->get_static_instance_field(TEST_OBJECT_CLASS_NAME, field_name);
  
  assert_not_NULL(jobj1, "Boolean.TRUE");
  char buf[100];
  java->to_string(jobj1, buf, 100);
  char *expected= "true";
  assert_string_equals(buf, expected, "to_string");

  jvm->detach();
}
  
void test_get_static_object_field() 
{
  printf(".");
  Jvm *jvm= Jvm_singleton::get();
  Java_context *java= jvm->attach();
  
  char *TEST_OBJECT_CLASS_NAME= "java/lang/Boolean";
  char *field_name= "FALSE";
  char *field_class_name= TEST_OBJECT_CLASS_NAME;
  jobject jobj1= java->get_static_object_field(TEST_OBJECT_CLASS_NAME, field_name, field_class_name);
  
  assert_not_NULL(jobj1, "Boolean.TRUE");
  char buf[100];
  java->to_string(jobj1, buf, 100);
  char *expected= "false";
  assert_string_equals(buf, expected, "to_string");

  jvm->detach();
}

void test_call_object_method() 
{
  printf(".");
  Jvm *jvm= Jvm_singleton::get();
  Java_context *java= jvm->attach();
  
  jobject jobj1= java->new_java_object(TEST_OBJECT_CLASS_NAME, "foobar");
  
  char *method= "getData"; 
  jobject jobj2= java->call_object_method(jobj1, method);

  assert_not_NULL(jobj2, "return object");
  char buf[100];
  java->to_string(jobj2, buf, 100);
  assert_string_equals(buf, "foobar", "to_string");

  jvm->detach();
}

void test_call_object_method_str() 
{
  printf(".");
  Jvm *jvm= Jvm_singleton::get();
  Java_context *java= jvm->attach();
  
  jobject jobj1= java->new_java_object("java/lang/String", "test");
  
  char *method= "concat"; 
  char *return_type= "java/lang/String";
  jobject jobj2= java->call_object_method(jobj1, method, return_type, "me");

  assert_not_NULL(jobj2, "return object");
  char buf[100];
  java->to_string(jobj2, buf, 100);
  assert_string_equals(buf, "testme", "to_string");

  jvm->detach();
}
    
void test_if_java_exception_occurred_describe()
{
  printf(".");
  Jvm *jvm= Jvm_singleton::get();
  Java_context *java= jvm->attach();
  java->if_java_exception_occurred_describe();
  jvm->detach();
}

int main(int argc, char *argv[]) 
{
  printf("running %s ", argv[0]);
  if (argc > 1)
    Jvm_singleton::set_default_jvm_options(argv[1]);

  test_new_java_object();
  test_new_java_object_string_arg();
  test_new_java_object_testobject_arg();
  test_new_java_object_testobject_str_str();
  test_new_java_object_4strs();
  test_new_java_object_testobject_strarray_str();
  test_new_java_object_long();
  
  test_new_java_long();
  test_new_java_long_with_int();

  test_call_void_method();
  test_call_void_method_str_arg();
  test_call_void_method_arg_obj();
  test_call_void_method_4args();
  test_call_void_method_strarray();
  
  test_call_int_method();
  test_call_int_method_str();

  test_call_boolean_method();

  test_call_byte_array_method_str();
  test_call_byte_array_method_int();

  test_call_void_method_converting_string_to_bytes();
  
  test_get_static_instance_field();
                                    
  test_get_static_object_field();
  
  test_call_object_method();
  test_call_object_method_str();
    
  test_if_java_exception_occurred_describe();
  
  printf(" Success\n");
}
