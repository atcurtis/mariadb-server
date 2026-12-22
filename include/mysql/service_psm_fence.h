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

#ifndef MYSQL_SERVICE_PSM_FENCE_INCLUDED
#define MYSQL_SERVICE_PSM_FENCE_INCLUDED

/*
  @file
  For a language plugin: whether it runs in the server or in a fence process
  of its own (mariadbfmp), which runs the language's fenced routines. Both
  load the same library, and a language which only runs fenced can skip the
  work of its init in the server.

  psm_in_fence()
  @return 0 in the server, 1 in a fence process
*/

#ifdef __cplusplus
extern "C" {
#endif

extern struct psm_fence_service_st {
  int (*in_fence_func)(void);
} *psm_fence_service;

#ifdef MYSQL_DYNAMIC_PLUGIN

#define psm_in_fence() psm_fence_service->in_fence_func()

#else

int psm_in_fence(void);

#endif

#ifdef __cplusplus
}
#endif

#endif
