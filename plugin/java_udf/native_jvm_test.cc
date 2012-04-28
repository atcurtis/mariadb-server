#include "test_utils.h"
#include "native_jvm.h"
#include <stdio.h>

void test_attach() 
{
  printf(".");
  Native_jvm *jvm= new Native_jvm(NULL);
  Java_context *context= jvm->attach();
  assert_not_NULL(context, "Java_context from attach"); 
}

int main(int argc, char *argv[]) 
{
  printf("running %s ", argv[0]);
  test_attach();
  printf(" Success\n");
}
