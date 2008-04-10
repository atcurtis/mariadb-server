#include "test_utils.h"
#include "jbyte_array.h"
#include <stdio.h>
#include <string.h>

signed char *new_foo() 
{
  signed char *foo= new signed char[3];
  foo[0]= 'f';
  foo[1]= 'o';
  foo[2]= 'o';
  return foo;
}

void test_char_jbyte_array_same_size() 
{
  printf(".");
  assert_ints_equal(sizeof(signed char), sizeof(jbyte), "sizeof char and jbyte");
  jbyte a;
  signed char b= 'b';
  a= b;
  assert_ints_equal(a, b, "type change");
}

void test_length() 
{
  printf(".");
  Jbyte_array *jb= new Jbyte_array(3, new_foo());
  assert_ints_equal(jb->length(), 3, "length()");
}

void test_get() 
{
  printf(".");
  signed char *foo= new_foo();
  Jbyte_array *jb= new Jbyte_array(3, foo);

  for(int i= 0; i < jb->length(); i++) 
  {
  	char buf[12];
    char msg[200];
    sprintf(buf, "%d", i);
    msg[0]= '\0';
    strcat(msg, "get(");
    strcat(msg, buf);
    strcat(msg, ")");
    assert_ints_equal(jb->get(i), foo[i], msg);
  }
}

void test_is_null() 
{
  printf(".");
  Jbyte_array njb(-1, NULL);
  assert_true(njb.is_null(), "Jbyte_array->is_null() with NULL");

  Jbyte_array jb(3, new_foo());
  assert_false(jb.is_null(), "Jbyte_array->is_null() with foo");
}

void test_to_chars() 
{
  printf(".");

  Jbyte_array jb(3, new_foo());

  int buf_size= 80;
  char buf[buf_size];
  assert_string_equals(jb.to_chars(buf, buf_size), "foo", "to_chars()");
}

int main(int argc, char *argv[]) 
{
  printf("running %s ", argv[0]);
  test_char_jbyte_array_same_size();
  test_length();
  test_get();
  test_is_null();
  test_to_chars();
  printf(" Success\n");
}
