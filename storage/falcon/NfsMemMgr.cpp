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

#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include "Engine.h"
#include "NfsMemMgr.h"
#include "SQLError.h"

#ifndef FALCON_SYSTEM_MALLOC
#define GC_THREADS
#define GC_NO_THREAD_REDIRECTS
#include <gc/gc.h>
#endif

#undef new

namespace Nfs {

__thread int	NfsMemMgr::Scope::depth;
__thread bool	NfsMemMgr::Scope::attached;

static void* checkMemory(void *memory)
{
	if (!memory)
		throw SQLError(OUT_OF_MEMORY_ERROR, "Memory is exhausted\n");

	return memory;
}

#ifdef FALCON_SYSTEM_MALLOC

// For AddressSanitizer and similar tools. Managed memory is never reclaimed.

void NfsMemMgr::start(void)
{
}

void* NfsMemMgr::allocateManaged(size_t size)
{
	return checkMemory(calloc(1, size));
}

char* NfsMemMgr::allocateText(size_t size)
{
	return (char*) checkMemory(malloc(size));
}

void* NfsMemMgr::allocateUnmanaged(size_t size)
{
	return NULL;
}

void* NfsMemMgr::allocateBuffer(size_t size)
{
	return ::operator new[](size);
}

bool NfsMemMgr::isOurs(void *object)
{
	return false;
}

void NfsMemMgr::release(void *object)
{
}

void NfsMemMgr::Scope::attach(void)
{
}

void NfsMemMgr::Scope::detach(void)
{
}

#else

static const int	MARKER_THREADS = 4;
static bool			started;

// Only Falcon's own static data can refer to managed memory. The collector
// keeps its table of threads in managed memory too, so it must search itself.

static int GC_CALLBACK hasStaticRoots(const char *fileName, void *start, size_t length)
{
	return fileName && (strstr(fileName, "ha_falcon") || strstr(fileName, "libgc"));
}

// The collector never forgets the thread which starts it, and assumes that it
// is the main thread. A connection can load the plugin, so use a thread of our
// own, which is then detached again.

static void* startCollector(void *arg)
{
	GC_stack_base base;
	GC_get_stack_base(&base);
	GC_set_stackbottom(NULL, &base);
	GC_register_has_static_roots_callback(hasStaticRoots);
	GC_set_warn_proc(GC_ignore_warn_proc);
	GC_set_markers_count(MARKER_THREADS);
	GC_INIT();
	GC_allow_register_threads();
	GC_unregister_my_thread();

	return NULL;
}

void NfsMemMgr::start(void)
{
	if (started)
		return;

	pthread_t thread;
	int ret = pthread_create(&thread, NULL, startCollector, NULL);

	if (ret)
		throw SQLError(RUNTIME_ERROR, "can't start the garbage collector, errno %d\n", ret);

	pthread_join(thread, NULL);
	started = true;
}

void* NfsMemMgr::allocateManaged(size_t size)
{
	Scope scope;

	return checkMemory(GC_malloc(size));
}

char* NfsMemMgr::allocateText(size_t size)
{
	if (!started)
		return (char*) checkMemory(malloc(size));

	Scope scope;

	return (char*) checkMemory(GC_malloc_atomic(size));
}

void* NfsMemMgr::allocateUnmanaged(size_t size)
{
	if (!started)
		return NULL;

	Scope scope;

	return checkMemory(GC_malloc_uncollectable(size));
}

void* NfsMemMgr::allocateBuffer(size_t size)
{
	Scope scope;

	return checkMemory(GC_malloc_atomic_uncollectable(size));
}

bool NfsMemMgr::isOurs(void *object)
{
	return started && GC_is_heap_ptr(object);
}

void NfsMemMgr::release(void *object)
{
	GC_free(object);
}

void NfsMemMgr::Scope::attach(void)
{
	static __thread GC_stack_base base;

	if (!started)
		return;

	if (!base.mem_base)
		GC_get_stack_base(&base);

	attached = GC_register_my_thread(&base) == GC_SUCCESS;
}

void NfsMemMgr::Scope::detach(void)
{
	if (attached)
		{
		attached = false;
		GC_unregister_my_thread();
		}
}

#endif

} // namespace Nfs
