#ifndef _MEMORY_MANAGER_H
#define _MEMORY_MANAGER_H

#if PERFORMANCE_TREE_USE_MEMORY_ALLOCATER_VERSION == 0
#warning performance tree: standard system memory manager used.
#  include <new>
#  include <stdlib.h>

#  define RECORD_POOL_NEW new
#  define RECORD_POOL_CHECK_SCAVENGE(_db) {}
#  define NEW	new
#  define ALLOCATE_RECORD(n)		(char *)malloc(n)
#  define DELETE_RECORD(record)	free(record);

#define MEM_BIG_HEADER_BYTES (0)
#define MemMgrLogDump() {}
#define MemMgrAnalyze(_a, _b) {}
extern uint64 RecordMemoryMaxBytes;
inline void MemMgrSetMaxRecordMember (long long size)
{
	RecordMemoryMaxBytes=size;
}
inline uint64 MemMgrGetRecordPoolSize(void)
{
	return(0);
}

#else // PERFORMANCE_TREE_USE_MEMORY_ALLOCATER_VERSION
#  if PERFORMANCE_TREE_USE_MEMORY_ALLOCATER_VERSION == 1
#warning performance tree: falcon memory manager large/small blocks used.

extern class MemMgr		recordManager;
extern uint64 recordPoolAllocCount;
#define MemMgrGetRecordPoolSize() (recordManager.activeMemory)
#  define MEM_BIG_HEADER_BYTES (sizeof(MemBigHeader))
#  define ALLOCATE_RECORD(n)		(char*) MemMgrRecordAllocate (n, __FILE__, __LINE__)
#  define DELETE_RECORD(record)	MemMgrRecordDelete (record);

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

#ifdef _WIN32
#define THROWS_NOTHING
#define THROWS_BAD_ALLOC
#define WINSTATIC			static
#else
#include <new>
#define THROWS_NOTHING		throw()
#define THROWS_BAD_ALLOC	//throw (std::bad_alloc)
#define WINSTATIC
#endif

#define _MFC_OVERRIDES_NEW

#ifdef _WIN32
#define ALWAYS_INLINE inline /* for windows */
#elif __GNUC__
#define ALWAYS_INLINE extern inline __attribute__ ((always_inline)) /* for gcc */
#else
#define ALWAYS_INLINE extern inline
#endif

class MemMgr;
struct MemObject;

#ifdef _DEBUG
	extern void* MemMgrAllocateDebug (unsigned int s, const char *file, int line);
	extern void* MemMgrPoolAllocateDebug (MemMgr *pool, unsigned int s, const char *file, int line);
	
	WINSTATIC ALWAYS_INLINE void* operator new(size_t s) THROWS_BAD_ALLOC
		{ return MemMgrAllocateDebug ((unsigned int) s, __FILE__, __LINE__); }
		
	WINSTATIC ALWAYS_INLINE void* operator new(size_t s, const int  &n) 
		{ return MemMgrAllocateDebug ((unsigned int) s, __FILE__, __LINE__); }
		
	WINSTATIC ALWAYS_INLINE void* operator new(size_t s, const char *file, int line) 
		{ return MemMgrAllocateDebug ((unsigned int) s, file, line); }
		
	WINSTATIC ALWAYS_INLINE void* operator new[](size_t s) THROWS_BAD_ALLOC
		{ return MemMgrAllocateDebug ((unsigned int) s, __FILE__, __LINE__); }
		
	WINSTATIC ALWAYS_INLINE void* operator new[](size_t s, const char *file, int line) THROWS_BAD_ALLOC
		{ return MemMgrAllocateDebug ((unsigned int) s, file, line); }

	WINSTATIC ALWAYS_INLINE void* operator new(size_t s, MemMgr *pool) THROWS_BAD_ALLOC
		{ return MemMgrPoolAllocateDebug (pool, (unsigned int) s, __FILE__, __LINE__); }

	WINSTATIC ALWAYS_INLINE void* operator new(size_t s, MemMgr *pool, const char *file, int line) 
		{ return MemMgrPoolAllocateDebug (pool, (unsigned int) s, file, line); }
		
	WINSTATIC ALWAYS_INLINE void* operator new[](size_t s, MemMgr *pool) THROWS_BAD_ALLOC
		{ return MemMgrPoolAllocateDebug (pool, (unsigned int) s, __FILE__, __LINE__); }

	WINSTATIC ALWAYS_INLINE void* operator new[](size_t s, MemMgr *pool, const char *file, int line) 
		{ return MemMgrPoolAllocateDebug (pool, (unsigned int) s, file, line); }

#define RECORD_POOL_NEW new(&recordManager, THIS_FILE, __LINE__)
#define RECORD_POOL_CHECK_SCAVENGE(_db) \
			if (recordPoolAllocCount++ & 0xFF) \
				_db->scavengerCheck();
#define NEW	new (THIS_FILE, __LINE__)

#ifndef new
#define new NEW
#endif // new

#else //  _DEBUG
	extern void* MemMgrAllocate (unsigned int s);
	extern void* MemMgrPoolAllocate (MemMgr *pool, unsigned int s);
	
	WINSTATIC ALWAYS_INLINE void* operator new(size_t s) THROWS_BAD_ALLOC
		{ return MemMgrAllocate (s); }

	WINSTATIC ALWAYS_INLINE void* operator new(size_t s, MemMgr *pool) THROWS_BAD_ALLOC
		{ return ::MemMgrPoolAllocate (pool, s); }

	WINSTATIC ALWAYS_INLINE void* operator new[](size_t s, MemMgr *pool) THROWS_BAD_ALLOC
		{ return ::MemMgrPoolAllocate (pool, s); }

	WINSTATIC ALWAYS_INLINE void* operator new(size_t s, const int  &n) THROWS_BAD_ALLOC
		{ return ::MemMgrAllocate (s); }

	WINSTATIC ALWAYS_INLINE void* operator new[](size_t s) THROWS_BAD_ALLOC
		{ return ::MemMgrAllocate (s); }
		
#define RECORD_POOL_NEW new(&recordManager)
#define RECORD_POOL_CHECK_SCAVENGE(_db) \
			if (recordPoolAllocCount++ & 0xFF) \
				_db->scavengerCheck();
#define NEW new
#endif // _DEBUG

enum MemMgrWhat {
	MemMgrSystemSummary,
	MemMgrSystemDetail,
	MemMgrRecordSummary,
	MemMgrRecordDetail
	};

static const int MemMgrPoolGeneral		= 0;
static const int MemMgrPoolRecordData	= 1;
static const int MemMgrPoolRecordObject	= 2;

extern void		MemMgrAnalyze(MemMgrWhat what, InfoTable *table);
extern void		MemMgrRelease (void *object);
extern void		MemMgrValidate (void *object);
extern void		MemMgrAnalyze(int mask, Stream *stream);
extern void*	MemMgrRecordAllocate (int size, const char *file, int line);
extern void		MemMgrRecordDelete (char *record);
extern void		MemMgrSetMaxRecordMember (long long size);
extern MemMgr*	MemMgrGetFixedPool (int id);

extern MemObject* MemMgrFindPriorBlock (void *block);

WINSTATIC ALWAYS_INLINE void operator delete(void *object) THROWS_NOTHING
	{ MemMgrRelease (object); }
	
WINSTATIC ALWAYS_INLINE void operator delete(void *object, const char *file, int line)
	{ MemMgrRelease (object); }
	
WINSTATIC ALWAYS_INLINE void operator delete[](void *object) THROWS_NOTHING
	{ MemMgrRelease (object); }
	
WINSTATIC ALWAYS_INLINE void operator delete[](void *object, const char *file, int line)
	{ MemMgrRelease (object); }

WINSTATIC ALWAYS_INLINE void operator delete(void *object, MemMgr *pool) THROWS_NOTHING
	{ MemMgrRelease (object); }
	
WINSTATIC ALWAYS_INLINE void operator delete(void *object, MemMgr *pool, const char *file, int line)
	{ MemMgrRelease (object); }

extern void MemMgrValidate ();

#  else // PERFORMANCE_TREE_USE_MEMORY_ALLOCATER_VERSION
#error performance tree: no memory manager chosen
#  endif // PERFORMANCE_TREE_USE_MEMORY_ALLOCATER_VERSION --- version 1
#endif // PERFORMANCE_TREE_USE_MEMORY_ALLOCATER_VERSION --- version 0

#endif // _MEMORY_MANAGER_H
