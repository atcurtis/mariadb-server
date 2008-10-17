#include "native_jvm.h"
#include <jni.h>
#include <stdio.h>
#include <string.h>

Native_jvm::Native_jvm(const char* vm_options_file) : Jvm() 
{
  JNIEnv* env;
  JavaVMInitArgs* vm_args= new_vm_args(vm_options_file);

  // Create the Java VM 
  jint res= JNI_CreateJavaVM(&_jvm,
                             (void **) &env,
                             (void *) vm_args);
    
    //  delete vm_args? No.
    
  if (res < 0) 
    fprintf(stderr, "Can't create Java VM.");
}

Native_jvm::~Native_jvm() 
{
  destroy_jvm();
}

void Native_jvm::destroy_jvm() 
{
  if (_jvm != NULL) 
    _jvm->DestroyJavaVM();

  _jvm= NULL;
}

Java_context *Native_jvm::attach () 
{
  JNIEnv *env;
    
  jint res= _jvm->AttachCurrentThread ((void **) &env, NULL);
  if (res < 0) 
    fprintf(stderr, "Attach Failed.");

  return new Java_context(env);
}

void Native_jvm::detach() 
{
  _jvm->DetachCurrentThread();
}

JavaVMInitArgs *Native_jvm::new_vm_args(const char *vm_options_file) 
{
  // fprintf(stderr, "Options file: %s\n", vm_options_file);
  
  /*****************************/
  const int MAX_LINES= 20;
  const int MAX_LINE_LENGTH= 2048;
  int num_lines= 0;
  FILE *options_file;
  char buf[MAX_LINES][MAX_LINE_LENGTH];
    
  if ((options_file= fopen(vm_options_file, "r"))) 
  {
    while (fgets(buf[num_lines], MAX_LINE_LENGTH, options_file)
          && MAX_LINES > num_lines)
      if (trim_right(buf[num_lines]) > 0)
        num_lines++;
    fclose(options_file);
  }
  /*****************************/
  JavaVMOption *options= new JavaVMOption[num_lines];
  for(int i= 0; i < num_lines; i++) 
  {
    char *option= strdup(buf[i]);
    options[i].optionString= option;
  }

  JavaVMInitArgs *vm_args= new JavaVMInitArgs;
  vm_args->version= JNI_VERSION_1_4;
  vm_args->options= options;
  vm_args->nOptions= num_lines;

  return vm_args;
}

/**************************/
int Native_jvm::trim_right(char *str)
{
  int str_len;
  int index;

  if (str == NULL) 
  {
    fprintf(stderr, "str is NULL");
    return 0;
  }

  str_len= strlen(str);
  index= str_len - 1;
  if (str_len > 0)
  {
    while (index >= 0 && is_white_space(str[index]))
      index--;
    str[index+1]='\0';
  }
  return index;
}

bool Native_jvm::is_white_space(char c) 
{
    return c == '\n' || c == ' ' || c == '\t' || c == '\r';
}

