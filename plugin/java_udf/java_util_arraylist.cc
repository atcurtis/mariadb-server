#include "java_util_arraylist.h"

const char *ADD= "add";

Java_util_arraylist::Java_util_arraylist(Java_context *java) : Java_object_parameter()
{
  _java= java;
  _instance= _java->new_java_object("java/util/ArrayList");
}


Java_util_arraylist::~Java_util_arraylist()
{
  // remove reference to _instance
}


const char *Java_util_arraylist::java_parameter_class()
{
  return "java/util/List";
}


jobject Java_util_arraylist::as_java_object()
{
  return _instance;
}


void Java_util_arraylist::add(const char *str)
{
  _java->call_boolean_method_obj(_instance, ADD, str);
}
