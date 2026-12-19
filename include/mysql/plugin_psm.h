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

#ifndef _my_psm_h
#define _my_psm_h

#include "plugin.h"

/*************************************************************************
  API for PSM Language plugin. (MYSQL_PSM_LANGUAGE_PLUGIN)
*/

/* handlertons of different MySQL releases are incompatible */
#define MYSQL_PSM_LANGUAGE_INTERFACE_VERSION (MYSQL_VERSION_ID << 8)


typedef struct st_mysql_psmroutine *MYSQL_PSM_ROUTINE;

typedef struct st_mysql_psmcontext *MYSQL_PSM_CONTEXT;

struct st_mysql_time;

struct st_mysql_psmcallbacks
{
  /* store with idx == -1 for function results */
  int (*store_null)(MYSQL_PSM_CONTEXT, int idx);
  int (*store_string)(MYSQL_PSM_CONTEXT, int idx, 
                      const char *str, int length, const struct charset_info_st *cs);
  int (*store_double)(MYSQL_PSM_CONTEXT, int idx, double nr, int precision);
  int (*store_integer)(MYSQL_PSM_CONTEXT, int idx, long long nr, char unsigned_val);
  int (*store_time)(MYSQL_PSM_CONTEXT, int idx, struct st_mysql_time *ltime); 

  int (*val_null)(MYSQL_PSM_CONTEXT, int idx);
  const char *(*val_string)(MYSQL_PSM_CONTEXT, int idx, 
                            char *str, int *length,
                            const struct charset_info_st **cs);
  long long (*val_integer)(MYSQL_PSM_CONTEXT, int idx);
  double (*val_double)(MYSQL_PSM_CONTEXT, int idx);

  int (*field_ptr)(MYSQL_PSM_CONTEXT, int idx,
                   int *field_type, void **ptr, int *length);
 
  int (*row_field)(MYSQL_PSM_CONTEXT, const char *title,
                   int field_type, int size, int precision);
  int (*row_prepare)(MYSQL_PSM_CONTEXT);
  int (*row_send)(MYSQL_PSM_CONTEXT);
  int (*row_send_eof)(MYSQL_PSM_CONTEXT);

  int (*field_metadata)(MYSQL_PSM_CONTEXT, int idx,
                        int *max_length, char *maybe_null,
						char *const_item, char *arg_type,
						const char **attributes, int *attribute_length);
};


struct st_mysql_psmcontext
{
  const struct st_mysql_psmcallbacks *cb;
  MYSQL_THD thd;
  int arg_count;
  int psm_phase;

#ifdef __cplusplus
public:
  st_mysql_psmcontext() {}
  inline int store_null(int idx)
  { return cb->store_null(this, idx); }
  inline int store_string(int idx, const char *str, int length,
                          const struct charset_info_st *cs)
  { return cb->store_string(this, idx, str, length, cs); }
  inline int store_double(int idx, double nr, int precision)
  { return cb->store_double(this, idx, nr, precision); }
  inline int store_integer(int idx, long long nr, char unsigned_val)
  { return cb->store_integer(this, idx, nr, unsigned_val); }
  inline int store_time(int idx, struct st_mysql_time *ltime)
  { return cb->store_time(this, idx, ltime); }
  inline int val_null(int idx)
  { return cb->val_null(this, idx); }
  inline const char *val_string(int idx, char *str, int *length,
                                const struct charset_info_st **cs)
  { return cb->val_string(this, idx, str, length, cs); }
  inline long long val_integer(int idx)
  { return cb->val_integer(this, idx); }
  inline double val_double(int idx)
  { return cb->val_double(this, idx); }

  inline int field_ptr(int idx, int *field_type, void **ptr, int *length)
  { return cb->field_ptr(this, idx, field_type, ptr, length); }
 
  inline int row_field(const char *title, int field_type,
                       int size, int precision)
  { return cb->row_field(this, title, field_type, size, precision); }
  inline int row_prepare()
  { return cb->row_prepare(this); }
  inline int row_send()
  { return cb->row_send(this); }
  inline int row_send_eof()
  { return cb->row_send_eof(this); }

  inline int field_metadata(int idx,
                        	int *max_length, char *maybe_null,
							char *const_item, char *arg_type,
							const char **attributes, int *attribute_length)
  { return cb->field_metadata(this, idx, max_length, maybe_null, const_item,
                              arg_type, attributes, attribute_length); }
#endif
};


/*
  Here we define only the descriptor structure, that is referred from
  st_mysql_plugin.
*/

struct st_mysql_psmlanguage
{
  int interface_version;
  int (*find)(MYSQL_THD, MYSQL_PSM_ROUTINE *handle, const char *name, int name_length);
  int (*release)(MYSQL_THD, MYSQL_PSM_ROUTINE handle);
  int (*execute)(MYSQL_PSM_ROUTINE handle, MYSQL_PSM_CONTEXT context);
  
};

#endif

