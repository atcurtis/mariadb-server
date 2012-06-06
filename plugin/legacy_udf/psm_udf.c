/*
Copyright (c) 2007-2012 Antony T Curtis
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are
met:

    * Redistributions of source code must retain the above copyright
notice, this list of conditions and the following disclaimer.

    * Neither the name of External Language Stored Procedures for
MySQL nor the names of its contributors may be used to endorse or
promote products derived from this software without specific prior
written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
"AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
*/

#include <my_global.h>
#include <my_sys.h>
#include <m_ctype.h>
#include <m_string.h>
#include <hash.h>

#include <mysql.h>
#include <mysql/plugin_psm.h>
#include <mysqld_error.h>

#if !defined(__attribute__) && (defined(__cplusplus) || !defined(__GNUC__)  || __GNUC__ == 2 && __GNUC_MINOR__ < 8)
#define __attribute__(A)
#endif

/*
  Currently, does not support aggregate UDF functions because
  the stored procedure implementation does not support them.
*/


#define ARG_INITIALIZE 1
#define ARG_NO_DATA 2



typedef const char *(*myudf_func_ptr)(UDF_INIT *initid, UDF_ARGS *args,
                                      char *result, ulong *length,
                                      char *is_null, char *is_error,
                                      CHARSET_INFO **result_cs);
typedef my_bool (*myudf_func_init)(UDF_INIT *initid, UDF_ARGS *args,
                                   char *message);
typedef void (*myudf_func_fini)(UDF_INIT *initid);


struct myudf_hash_header
{
  const char *name;
  uint name_length;
  uint use_count;
};

struct myudf_function
{
  struct myudf_hash_header h;
  struct myudf_function *next;
  struct myudf_library *library;
  void *func, *func_init, *func_fini;
  char name_buffer[1]; /* last element of structure */
};

struct myudf_library
{
  struct myudf_hash_header h;
  void *dlhandle;
  struct myudf_function *first;
  uint active;
  char name_buffer[1]; /* last element of structure */
};

struct st_mysql_psmroutine
{
  struct myudf_function *func;
  MEM_ROOT mem_root;;
  UDF_ARGS f_args;
  UDF_INIT initid;
  char initialized;
};

#define ER(X) mysqld_errmsg(X)

extern CHARSET_INFO *system_charset_info, *files_charset_info;
extern const char *mysqld_errmsg(unsigned int err);
extern char *mysqld_plugin_path(char *tgt, unsigned int tgt_size,
                                const char *name);
extern my_bool opt_allow_suspicious_udfs;

static HASH libraries;
static HASH functions;
static pthread_mutex_t LOCK_myudf;

static long number_of_functions= 0;
static long number_of_libraries= 0;


static uchar *myudf_hash_key(const struct myudf_hash_header *hdr,
                             size_t *length,
                             my_bool not_used __attribute__((unused)))
{
  *length= hdr->name_length;
  return (uchar*) hdr->name;
}


/*
  Initialize the PSM plugin at server start or plugin installation.

  SYNOPSIS
    myudf_plugin_init()

  DESCRIPTION
    Initialize the shared structures

  RETURN VALUE
    0                    success
    1                    failure (cannot happen)
*/

static int myudf_plugin_init(void *arg __attribute__((unused)))
{
  pthread_mutex_init(&LOCK_myudf, NULL);
  my_hash_init(&libraries, system_charset_info, 32, 0, 0,
            (my_hash_get_key) myudf_hash_key, NULL, 0);
  my_hash_init(&functions, system_charset_info, 32, 0, 0,
            (my_hash_get_key) myudf_hash_key, NULL, 0);
  return(0);
}


/*
  Terminate the PSM plugin at server shutdown or plugin deinstallation.

  SYNOPSIS
    myudf_plugin_deinit()

  DESCRIPTION
    Free the shared structures

  RETURN VALUE
    0                    success
    1                    failure (cannot happen)

*/

static int myudf_plugin_deinit(void *arg __attribute__((unused)))
{
  my_hash_free(&libraries);
  my_hash_free(&functions);
  pthread_mutex_destroy(&LOCK_myudf);
  return(0);
}

static int check_library_path(const char *path, uint length)
{
  /*
    Ensure that the .dll doesn't have a path
    This is done to ensure that only approved dll from the system
    directories are used (to make this even remotely secure).

    On windows we must check both FN_LIBCHAR and '/'.
  */
  if (my_strchr(files_charset_info, path,
                path + length, FN_LIBCHAR) ||
      IF_WIN(my_strchr(files_charset_info, path,
                       path + length, '/'), 0))
  {
    my_message(ER_UDF_NO_PATHS, ER(ER_UDF_NO_PATHS), MYF(0));
    return 1;
  }
  
  return 0;
}


static int myudf_find(MYSQL_THD thd __attribute__((unused)),
                      MYSQL_PSM_ROUTINE *handle,
                      const char *name, int name_length)
{
  struct myudf_function *func;
  int error= -1;
  
  pthread_mutex_lock(&LOCK_myudf);
  if (!(func= (struct myudf_function *) my_hash_search(&functions, (uchar *) name,
                                                    name_length)))
  {
    struct myudf_library *libr;
    char dlpath[FN_REFLEN], *pos, *epos;
    void *func_exec, *func_init, *func_fini;

	if (!(pos= strchr(name, ':')))
	{
      goto err;
	}
    
    if (check_library_path(name, (uint) (pos - name)))
      goto err;
    
    if (!(libr= (struct myudf_library *) my_hash_search(&libraries, (uchar *) name,
                                                     (uint) (pos - name))))
    {
      void *dl;
	  epos= mysqld_plugin_path(dlpath, sizeof(dlpath), name);
      *(epos - (name_length + (uint) (pos - name)))= 0;

      if (!(libr= (struct myudf_library *)
                  my_malloc(sizeof(*libr) + (uint) (pos - name), MYF(MY_WME))))
      {
        my_message(ER_OUT_OF_RESOURCES, ER(ER_OUT_OF_RESOURCES), MYF(0));
        goto err;
      }

      if (!(dl= dlopen(dlpath, RTLD_NOW)))
      {
        my_free((void*) libr);
        my_error(ER_CANT_OPEN_LIBRARY, MYF(0),
                 dlpath, errno, dlerror());
        goto err;
      }
      
      libr->h.name= libr->name_buffer;
      libr->h.name_length= (uint) (pos - name);
      libr->h.use_count= 0;
      strxnmov(libr->name_buffer, libr->h.name_length, name, NullS);
      libr->name_buffer[libr->h.name_length]= 0;
      libr->dlhandle= dl;
      libr->first= NULL;
      libr->active= 0;
    }
    
    epos= strxnmov(dlpath, name_length - (uint) (pos - name), pos + 1, NullS);

    if (!(func_exec= dlsym(libr->dlhandle, dlpath)))
    {
      my_error(ER_CANT_FIND_DL_ENTRY, MYF(0), dlpath);
      goto fail;
    }
    strmov(epos, "_deinit");
    func_fini= dlsym(libr->dlhandle, dlpath);
    strmov(epos, "_init");
    func_init= dlsym(libr->dlhandle, dlpath);
    if (!func_init && !func_fini)
    {
      if (!opt_allow_suspicious_udfs)
        goto fail;
      /* emit warning here */
    }

    if (!(func= (struct myudf_function *)
                my_malloc(sizeof(*func) + name_length - (uint) (pos - name),
                          MYF(MY_WME))))
    {
      my_message(ER_OUT_OF_RESOURCES, ER(ER_OUT_OF_RESOURCES), MYF(0));
      goto fail;
    }

    func->h.name= func->name_buffer;
    func->h.name_length= name_length - (uint) (pos - name);
    func->h.use_count= 0;
    strxnmov(func->name_buffer, func->h.name_length, pos + 1, NullS);
    func->name_buffer[func->h.name_length]= 0;
    func->next= libr->first;
    func->func= func_exec;
    func->func_init= func_init;
    func->func_fini= func_fini;
    func->library= libr;

    libr->first= func;
    libr->h.use_count++;

fail:
    if (!func)
    {
      if (!libr->h.use_count)
      {
        dlclose(libr->dlhandle);
        free((void*) libr);
      }
      goto err;
    }
    
    if (libr->h.use_count == 1)
    {
      my_hash_insert(&libraries, (uchar*) libr);
      number_of_libraries++;
    }
    my_hash_insert(&functions, (uchar*) *handle);
    number_of_functions++;
  }

  if (!(*handle= (MYSQL_PSM_ROUTINE) malloc(sizeof(**handle))))
  {
    my_message(ER_OUT_OF_RESOURCES, ER(ER_OUT_OF_RESOURCES), MYF(0));
    goto err;
  }

  bzero((void*)*handle, sizeof(**handle));
  (*handle)->func= func;
  init_alloc_root(&(*handle)->mem_root, 0, 0);

  func->h.use_count++;
  func->library->active++;
  error= 0;

err:
  pthread_mutex_unlock(&LOCK_myudf);
  return error;
}


static int initialize_arg(MYSQL_PSM_CONTEXT context, int i, MEM_ROOT *root,
                          UDF_ARGS *f_args, CHARSET_INFO **ret_cs, int flags)
{
  void *ptr;
  char const_item= 0;

  f_args->args[i]= NULL;

  if (flags & ARG_INITIALIZE)
  {
    int max_length, attribute_length;
    const char *attributes;
    char arg_type;
  
    context->cb->field_metadata(context, i,
                                &max_length, &f_args->maybe_null[i],
                                &const_item, &arg_type,
                                &attributes, &attribute_length);

    f_args->lengths[i]= max_length;
    f_args->arg_type[i]= (enum Item_result) arg_type;
    f_args->attributes[i]= (char *) attributes; 
    f_args->attribute_lengths[i]= attribute_length;
    
    
    if ((flags & ARG_NO_DATA) || !const_item)
      return 0;
  }

  if (!context->cb->val_null(context, i))
  {
    switch (f_args->arg_type[i])
    {
    case STRING_RESULT:
    case DECIMAL_RESULT:
    {
      const char *res;
      char buffer[512];
      int length= sizeof(buffer);
      CHARSET_INFO *cs= NULL;
      
      if (!(res= context->cb->val_string(context, i, buffer, &length, &cs)))
        return 0;
      
      ptr= alloc_root(root, ALIGN_SIZE(length + 1));
      if (res == buffer)
      {
        strcpy(ptr, res);
        res= ptr;
      }
      else
      {
        res= context->cb->val_string(context, i, ptr, &length, &cs);
        DBUG_ASSERT(ptr == (void*) res);
      }

      f_args->args[i]= (char*) res;
      f_args->lengths[i]= length;
      
      if (ret_cs && !*ret_cs)
        *ret_cs= cs;
    }
      break;
    case INT_RESULT:
      ptr= alloc_root(root, ALIGN_SIZE(sizeof(longlong)));
      *(longlong*) ptr= context->cb->val_integer(context, i);
      f_args->args[i]= ptr;
      break;
    case REAL_RESULT:
      ptr= alloc_root(root, ALIGN_SIZE(sizeof(double)));
      *((double*) ptr)= context->cb->val_double(context, i);
      f_args->args[i]= ptr;
      break;
    case ROW_RESULT:
    default:
      /* Legacy UDFs cannot handle these */
      return -1;
    }
  }
  return 0;
}


static int myudf_execute(MYSQL_PSM_ROUTINE handle,
                         MYSQL_PSM_CONTEXT context)
{
  int i, error= 0;
  
  if (!handle->initialized)
  {
    int flags= ARG_INITIALIZE;
    char *message;
    char *buffer= (char*) thd_alloc(context->thd, context->arg_count * 
                  (sizeof(enum Item_result) + 2*sizeof(char*) + 2*sizeof(long) +
                   sizeof(char)));

    handle->f_args.arg_type= (enum Item_result*) buffer;
    buffer+= context->arg_count * sizeof(enum Item_result);
    handle->f_args.args= (char**) buffer; 
    buffer+= context->arg_count * sizeof(char*);
    handle->f_args.lengths= (ulong*) buffer; 
    buffer+= context->arg_count * sizeof(long);
    handle->f_args.maybe_null= (char*) buffer; 
    buffer+= context->arg_count * sizeof(char);
    handle->f_args.attributes= (char**) buffer;
    buffer+= context->arg_count * sizeof(char*);
    handle->f_args.attribute_lengths= (ulong*) buffer;
    buffer+= context->arg_count * sizeof(long);


    if (!handle->func->func_init)
      flags|= ARG_NO_DATA;
      
    for (i= 0; i < context->arg_count; i++)
    {
      if ((error= initialize_arg(context, i, &handle->mem_root, 
                                 &handle->f_args, NULL, flags)))
        goto err;
    }


    if (handle->func->func_init)
    {
      myudf_func_init init= (myudf_func_init) handle->func->func_init;

      message= (char*) alloc_root(&handle->mem_root, MYSQL_ERRMSG_SIZE);
      message[0]= 0;
      if ((error= init(&handle->initid, &handle->f_args, message)))
      {
        my_error(ER_CANT_INITIALIZE_UDF, MYF(0),
                 handle->func->name_buffer, message);
        goto err;
      }

      free_root(&handle->mem_root, MYF(MY_MARK_BLOCKS_FREE));
    }
    handle->initialized= TRUE;
  }
  
  {
    myudf_func_ptr func= (myudf_func_ptr) handle->func->func;
    CHARSET_INFO *charset= NULL;
    char *res_buf;
    ulong res_length;
    const char *res;
    char is_null= 0, is_error= 0;

    /* load the arguments for execution */

    for (i= 0; i < context->arg_count; i++)
    {
      if ((error= initialize_arg(context, i, &handle->mem_root,
                                 &handle->f_args, &charset, 0)))
        goto err;
    }

    if (!charset)
      charset= system_charset_info;

    res_length= 4096;
    res_buf= (char*) alloc_root(&handle->mem_root, res_length);
    res= func(&handle->initid, &handle->f_args, res_buf, &res_length,
              &is_null, &is_error, &charset);

    if (likely(!is_error && (is_null || res)))
    {
      if (is_null)
      {
        context->cb->store_null(context, -1);
      }
      else
      {
        context->cb->store_string(context, -1, res, res_length, charset);
      }
    }
    else
      error= -1;
  }

err:
  free_root(&handle->mem_root, MYF(MY_MARK_BLOCKS_FREE));
  return error;
}


static void release_library(struct myudf_library *libr)
{
  while (libr->first)
  {
    struct myudf_function *ptr= libr->first;
    libr->first= ptr->next;
    my_hash_delete(&functions, (uchar*) ptr);
    free((void*) ptr);
    number_of_functions--;
  }
  
  my_hash_delete(&libraries, (uchar*) libr);
  dlclose(libr->dlhandle);
  free((void*) libr);
  number_of_libraries--;
}


static int myudf_release(MYSQL_THD thd __attribute__((unused)),
                         MYSQL_PSM_ROUTINE handle)
{
  struct myudf_function *func= handle->func;
  
  if (func->func_fini)
  {
    myudf_func_fini fini= (myudf_func_fini) func->func_fini;
    fini(&handle->initid);
  }
  
  free_root(&handle->mem_root, MYF(0));
  free((void*)handle);

  pthread_mutex_lock(&LOCK_myudf);
  func->h.use_count--;
  if (!--(func->library->active))
  {
    /* unload this shared library, no active ref counts */
    release_library(func->library);
  }
  pthread_mutex_unlock(&LOCK_myudf);

  return 0;
};


/*
  Plugin type-specific descriptor
*/

static struct st_mysql_psmlanguage myudf_descriptor=
{
  MYSQL_PSM_LANGUAGE_INTERFACE_VERSION, /* interface version      */
  myudf_find,                           /* function resolution function */
  myudf_release,                        /* function release function   */
  myudf_execute                         /* execute function */
};

/*
  Plugin status variables for SHOW STATUS
*/

static struct st_mysql_show_var simple_status[]=
{
  {"myudf_library_count", (char *)&number_of_libraries,         SHOW_LONG},
  {"myudf_function_count", (char *)&number_of_functions,        SHOW_LONG},
  {0,0,0}
};


/*
  Plugin library descriptor
*/

mysql_declare_plugin(ftexample)
{
  MYSQL_PSMLANGUAGE_PLUGIN,   /* type                            */
  &myudf_descriptor,          /* descriptor                      */
  "MyUDF",                    /* name                            */
  "MySQL AB",                 /* author                          */
  "Legacy UDF Language Demo", /* description                     */
  PLUGIN_LICENSE_GPL,
  myudf_plugin_init,          /* init function (when loaded)     */
  myudf_plugin_deinit,        /* deinit function (when unloaded) */
  0x0001,                     /* version                         */
  simple_status,              /* status variables                */
  NULL,                       /* system variables                */
  NULL,
  0
}
mysql_declare_plugin_end;

