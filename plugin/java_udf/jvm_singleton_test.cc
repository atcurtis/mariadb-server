#include "test_utils.h"
#include "jvm_interface.h"
#include "jvm_singleton.h"
#include <stdio.h>

void test_get() 
{
  printf(".");
  Jvm *jvm= Jvm_singleton::get();
	
  assert_not_NULL(jvm, "Jvm"); 
}

int main(int argc, char *argv[]) 
{
  printf("running %s ", argv[0]);
  test_get();
  printf(" Success\n");
}
