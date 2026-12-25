/* Copyright (c) 2007-2026 Antony T Curtis

   This program is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation; version 2 of the License.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with this program; if not, write to the Free Software
   Foundation, Inc., 31 Milk Street, # 960789, Boston, MA 02196 USA */

#ifndef SP_DEBUG_INCLUDED
#define SP_DEBUG_INCLUDED

/*
  What an audit plugin of the debug class may do with a session which waits
  in an event. The events are raised in sql_audit.cc.
*/

extern const struct mariadb_audit_debug_services sp_debug_services;

bool sp_debug_source_visible(THD *thd, Sp_debug_frame *frame);

void sp_debug_uninstall();
void sp_debug_initialize();
void sp_debug_finalize();

#endif /* SP_DEBUG_INCLUDED */
