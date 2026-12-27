/*
  Copyright (c) 2007-2026 Antony T Curtis

  This program is free software; you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation; version 2 of the License.

  This program is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this program; if not, write to the Free Software
  Foundation, Inc., 31 Milk Street, # 960789, Boston, MA 02196 USA
*/

#ifndef MYSQL_SERVICE_PSM_LIBRARY_INCLUDED
#define MYSQL_SERVICE_PSM_LIBRARY_INCLUDED

/*
  @file
  For a language plugin with libraries (load_library() in its descriptor),
  in the server and in a fence process alike.

  psm_library()
  What a library is: for a library of a routine's USING, or one a library of
  the language needs, which the language doesn't know yet. It may be called
  from find(), compile() and load_library(). The session must have EXECUTE
  on the library.
  @param thd     the session find(), compile() or load_library() was given
  @param db      the database of the library, utf8mb4
  @param name    the name of the library, utf8mb4
  @param library filled in; what it points to lasts until find(), compile()
                 or load_library() returns
  @return 0 for success; 1 if the library doesn't exist, with no error set,
  which the language can report as it sees fit; -1 if it is of another
  language or may not be used, or after another error, with the error set
  in the session

  psm_cache_dir()
  @return the directory, zero terminated, where each language plugin keeps a
  subdirectory of its own for what it makes of its libraries: the server's
  psm_cache_dir, or in a fence process, which may be of another user, its
  psm_fenced_cache_dir or that of the process's fmp. A library which changes
  is loaded in one of the two; for the other its language gets
  PSM_LIBRARY_DROP

  psm_library_dir()
  @return the directory, zero terminated, in which the files that libraries
  name by EXTERNAL NAME are: the server's psm_library_dir. A language which
  follows a library file to other files can keep to it as the server does.
*/

#ifdef __cplusplus
extern "C" {
#endif

struct st_mysql_psm_library;

extern struct psm_library_service_st {
  int (*library_func)(MYSQL_THD thd, const char *db, size_t db_length,
                      const char *name, size_t name_length,
                      struct st_mysql_psm_library *library);
  const char *(*cache_dir_func)(void);
  const char *(*library_dir_func)(void);
} *psm_library_service;

#ifdef MYSQL_DYNAMIC_PLUGIN

#define psm_library(thd, db, db_length, name, name_length, library) \
  psm_library_service->library_func(thd, db, db_length, name, name_length, \
                                    library)
#define psm_cache_dir() psm_library_service->cache_dir_func()
#define psm_library_dir() psm_library_service->library_dir_func()

#else

int psm_library(MYSQL_THD thd, const char *db, size_t db_length,
                const char *name, size_t name_length,
                struct st_mysql_psm_library *library);
const char *psm_cache_dir(void);
const char *psm_library_dir(void);

#endif

#ifdef __cplusplus
}
#endif

#endif
