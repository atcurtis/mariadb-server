#include <my_global.h>
#include <m_string.h>

#include "jobject_wrapper.h"

Jobject_wrapper::Jobject_wrapper(Java_context *java, jobject jobj) : Java_object_parameter()
{
  _java= java;
  _jobj= jobj;
  _java->get_class_name(_jobj, _class_name, sizeof(_class_name)-1);
}

Jobject_wrapper::~Jobject_wrapper()
{
}

const char *Jobject_wrapper::java_parameter_class()
{
  return _class_name;
}

void Jobject_wrapper::set_class_name(const char *class_name)
{
  strxnmov(_class_name, sizeof(_class_name)-1, class_name, NullS);
}

jobject Jobject_wrapper::as_java_object()
{
  return _jobj;
}
