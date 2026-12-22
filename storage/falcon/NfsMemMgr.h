/* Copyright (C) 2006 MySQL AB

   This program is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation; version 2 of the License.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with this program; if not, write to the Free Software
   Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA */

#ifndef _NFS_MEM_MGR_H_
#define _NFS_MEM_MGR_H_

#include <stddef.h>

#pragma push_macro("new")
#undef new

namespace Nfs {

/*
	NfsMemMgr tells the Boehm collector about Falcon's memory.

	Managed memory is reclaimed once nothing refers to it. The collector looks
	for references in Falcon's static data, in unmanaged memory, and on the
	stacks of attached threads. It does not look in memory which came from
	malloc, including the server's own memory and C++ exception objects.

	Objects of a class derived from NfsMemMgr are managed. Nobody has to delete
	them, and they stay valid for any thread which still refers to them. Their
	destructors are not called.
*/

class NfsMemMgr
{
public:
	static inline void* operator new(size_t size)
		{ return allocateManaged(size); }

	static inline void* operator new(size_t size, const char *file, int line)
		{ return allocateManaged(size); }

	static inline void operator delete(void *object)
		{ }

	static inline void operator delete(void *object, const char *file, int line)
		{ }

	static void		start(void);

	// Reclaimed by the collector, and searched for references

	static void*	allocateManaged(size_t size);

	// Reclaimed by the collector, and must not contain references

	static char*	allocateText(size_t size);

	// Kept until released, and searched for references

	static void*	allocateUnmanaged(size_t size);

	// Kept until released, but not searched. For large buffers.

	static void*	allocateBuffer(size_t size);

	static bool		isOurs(void *object);
	static void		release(void *object);

	/*
		A thread must be attached while it is using Falcon.

		The collector stops attached threads with a signal, and the server
		gives up on a client if waiting for it is interrupted too often. So a
		server thread is only attached while it runs a statement, or for the
		length of a call outside of one.

		Attaching takes a lock which all threads share, so don't do it for
		each row. Use enter() and leave() where a Scope object can't be used.
		The same thread must call both.
	*/

	class Scope
	{
	public:
		Scope()		{ enter(); }
		~Scope()	{ leave(); }

		static void		enter(void)	{ if (depth++ == 0) attach(); }
		static void		leave(void)	{ if (--depth == 0) detach(); }

	private:
		Scope(const Scope&);
		Scope& operator=(const Scope&);

		static void		attach(void);
		static void		detach(void);

		static __thread int		depth;
		static __thread bool	attached;
	};
};

} // namespace Nfs

#pragma pop_macro("new")

#endif
