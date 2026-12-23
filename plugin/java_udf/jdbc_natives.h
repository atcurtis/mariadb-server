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

#ifndef JDBC_NATIVES_INCLUDED
#define JDBC_NATIVES_INCLUDED

/*
  The natives of org.mariadb.psm.jdbc.NativeSession: the caller's session
  for jdbc:default:connection, through the psm context of the routine that
  runs on the calling thread. Only that thread may use it.
*/

#include <jni.h>

class Java_call;

/* The routine on this thread while it runs; nested calls restore the outer */
class Jdbc_routine_scope
{
  Java_call *m_saved;
public:
  explicit Jdbc_routine_scope(Java_call *call);
  ~Jdbc_routine_scope();
};

/* Registers the natives and the driver; true with an exception if not */
bool jdbc_register_natives(JNIEnv *env);

#endif
