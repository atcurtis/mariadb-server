#ifndef _MEMORY_MANAGER_H
#define _MEMORY_MANAGER_H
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

#if PERFORMANCE_TREE_USE_MEMORY_ALLOCATOR_VERSION == 1
#  define generalMemoryPool memoryManager
#  define recordMemoryPool  recordManager
#endif // PERFORMANCE_TREE_USE_MEMORY_ALLOCATOR_VERSION == 1

#ifdef _WIN32
#  define THROWS_NOTHING
#  define THROWS_BAD_ALLOC
#  define WINSTATIC			static
#  define ALWAYS_INLINE inline /* for windows */
#else // _WIN32
#  include <new>
#  define THROWS_NOTHING		throw()
#  define THROWS_BAD_ALLOC	//throw (std::bad_alloc)
#  define WINSTATIC
#  if __GNUC__
#    define ALWAYS_INLINE extern inline __attribute__ ((always_inline)) /* for gcc */
#  else // __GNUC__
#    define ALWAYS_INLINE extern inline
#  endif // __GNUC__
#endif // _WIN32

#define _MFC_OVERRIDES_NEW

// forward definition
class MemMgr;
enum MemMgrWhat {
	MemMgrSystemSummary,
	MemMgrSystemDetail,
	MemMgrRecordSummary,
	MemMgrRecordDetail
	};

// public variables/objects
extern class MemMgr generalMemoryPool;
extern class MemMgr recordMemoryPool;

/////////////////////////////////////////////////////////////////////
///////  COMMON ROUTINES
/////////////////////////////////////////////////////////////////////
// public functions
#ifdef MEM_DEBUG
/////////////////////////// DEBUG VERSIONS HAVE LINE and FILE
extern void*  MemMgrPoolAllocate(MemMgr *pool, size_t s, const char *file, int line);
extern void   MemMgrPoolRelease (MemMgr *pool, void *address, const char *file, int line);
// new operators that do NOT know their memory pool (general pool)
WINSTATIC ALWAYS_INLINE void* operator new(size_t _size) THROWS_BAD_ALLOC
	{ return MemMgrPoolAllocate(&generalMemoryPool, _size, __FILE__ , __LINE__); }

WINSTATIC ALWAYS_INLINE void* operator new(size_t _size, const int  &_ignore) THROWS_BAD_ALLOC
	{ return MemMgrPoolAllocate(&generalMemoryPool, _size, __FILE__ , __LINE__); }

WINSTATIC ALWAYS_INLINE void* operator new[](size_t _size) THROWS_BAD_ALLOC
	{ return MemMgrPoolAllocate(&generalMemoryPool, _size, __FILE__ , __LINE__); }

// new operators that KNOW their memory pool "placement new"
WINSTATIC ALWAYS_INLINE void* operator new(size_t _size, MemMgr *_pool) THROWS_BAD_ALLOC
	{ return MemMgrPoolAllocate(_pool, _size, __FILE__ , __LINE__); }

WINSTATIC ALWAYS_INLINE void* operator new[](size_t _size, MemMgr *_pool) THROWS_BAD_ALLOC
	{ return MemMgrPoolAllocate(_pool, _size, __FILE__ , __LINE__); }

// delete operators that do NOT know their memory pool (general pool)
WINSTATIC ALWAYS_INLINE void operator delete(void *object) THROWS_NOTHING
	{ MemMgrPoolRelease(&generalMemoryPool, object, __FILE__ , __LINE__); }
	
WINSTATIC ALWAYS_INLINE void operator delete[](void *object) THROWS_NOTHING
	{ MemMgrPoolRelease(&generalMemoryPool, object, __FILE__ , __LINE__); }

// delete operators that KNOW their memory pool "placement delete"
template<class T> void MemMgrDestory(T* _obj, MemMgr *_pool)
{
	if (_obj) {
		_obj->~T();		// explicit destructor call
		MemMgrPoolRelease(_pool, _obj, __FILE__ , __LINE__);
	}
}

#define ALLOCATE_RECORD(_size)	MemMgrPoolAllocate(&recordMemoryPool, _size, __FILE__ , __LINE__)
#define DELETE_RECORD(_address)	MemMgrPoolRelease(&recordMemoryPool, _address, __FILE__ , __LINE__)
#define MemMgrGetRecordPoolSize() recordManager.activeMemory

#else // MEM_DEBUG

/////////////////////////// NON-DEBUG VERSIONS ARE FASTER
extern void*  MemMgrPoolAllocate(MemMgr *pool, size_t s);
extern void   MemMgrPoolRelease (MemMgr *pool, void *address);
// new operators that do NOT know their memory pool (general pool)
WINSTATIC ALWAYS_INLINE void* operator new(size_t _size) THROWS_BAD_ALLOC
	{ return MemMgrPoolAllocate(&generalMemoryPool, _size); }

WINSTATIC ALWAYS_INLINE void* operator new(size_t _size, const int  &_ignore) THROWS_BAD_ALLOC
	{ return MemMgrPoolAllocate(&generalMemoryPool, _size); }

WINSTATIC ALWAYS_INLINE void* operator new[](size_t _size) THROWS_BAD_ALLOC
	{ return MemMgrPoolAllocate(&generalMemoryPool, _size); }

// new operators that KNOW their memory pool "placement new"
WINSTATIC ALWAYS_INLINE void* operator new(size_t _size, MemMgr *_pool) THROWS_BAD_ALLOC
	{ return MemMgrPoolAllocate(_pool, _size); }

WINSTATIC ALWAYS_INLINE void* operator new[](size_t _size, MemMgr *_pool) THROWS_BAD_ALLOC
	{ return MemMgrPoolAllocate(_pool, _size); }

// delete operators that do NOT know their memory pool (general pool)
WINSTATIC ALWAYS_INLINE void operator delete(void *object) THROWS_NOTHING
	{ MemMgrPoolRelease(&generalMemoryPool, object); }
	
WINSTATIC ALWAYS_INLINE void operator delete[](void *object) THROWS_NOTHING
	{ MemMgrPoolRelease(&generalMemoryPool, object); }

// delete operators that KNOW their memory pool "placement delete"
template<class T> void MemMgrDestory(T* _obj, MemMgr *_pool)
{
	if (_obj) {
		_obj->~T();		// explicit destructor call
		MemMgrPoolRelease(_pool, _obj);
	}
}

#define ALLOCATE_RECORD(_size)	MemMgrPoolAllocate(&recordMemoryPool, _size)
#define DELETE_RECORD(_address)	MemMgrPoolRelease(&recordMemoryPool, _address)
#endif // MEM_DEBUG

extern void   MemMgrAnalyze(MemMgrWhat what, InfoTable *infoTable);
extern void   MemMgrSetMaxRecordMember (long long size);
extern uint64 MemMgrGetRecordPoolSize(void);

// implement the macros that do all the magic
// NEW is used to add file/line if we are debugging memory
#define NEW new

// "placement" macros
#define RECORD_POOL_NEW new(&recordMemoryPool)
#define RECORD_POOL_DELETE(_obj) MemMgrDestory(_obj, &recordMemoryPool)

/////////////////////////////////////////////////////////////////////
///////  VERSION 0 --- STANDARD SYSTEM ALLOCATOR
/////////////////////////////////////////////////////////////////////
#if PERFORMANCE_TREE_USE_MEMORY_ALLOCATOR_VERSION == 0
//#warning performance tree: standard system memory manager used.
#  include <new>
#  include <stdlib.h>

// public variables/objects
extern int recordMemoryPoolCheck;
extern int recordMemoryPoolAgeShift;

// NO-OP functions
#  define MemMgrLogDump() {}

// see if we need to do cleanup and do it
#  if PERFORMANCE_TREE_MEM_MGR_CONTROLS_AGE == 1
#    define RECORD_POOL_CHECK_SCAVENGE(_db) { \
			if (recordMemoryPoolCheck) { \
				recordMemoryPoolCheck = 0; \
				_db->checkRecordScavenge(); \
			} \
			if (recordMemoryPoolAgeShift) { \
				recordMemoryPoolAgeShift = 0; \
				_db->increaseGeneration(); \
			} \
		}
#  else // PERFORMANCE_TREE_MEM_MGR_CONTROLS_AGE == 1
#    define RECORD_POOL_CHECK_SCAVENGE(_db) { \
			if (recordMemoryPoolCheck) { \
				recordMemoryPoolCheck = 0; \
				_db->checkRecordScavenge(); \
			} \
		}
#  endif // PERFORMANCE_TREE_MEM_MGR_CONTROLS_AGE == 1

#else // PERFORMANCE_TREE_USE_MEMORY_ALLOCATOR_VERSION 0
#  if PERFORMANCE_TREE_USE_MEMORY_ALLOCATOR_VERSION == 1
/////////////////////////////////////////////////////////////////////
///////  VERSION 1 --- FALCON VERSION 1 LARGE/SMALL ALLOCATOR
/////////////////////////////////////////////////////////////////////
//#warning performance tree: falcon internal memory manager

#  define MEM_BIG_HEADER_BYTES (sizeof(MemBigHeader))
extern uint64 recordPoolAllocCount;
struct MemObject;

#  define RECORD_POOL_CHECK_SCAVENGE(_db) \
		if ((recordPoolAllocCount++ & 0xFF) == 0) \
			_db->checkRecordScavenge();

static const int MemMgrPoolGeneral		= 0;
static const int MemMgrPoolRecordData	= 1;
static const int MemMgrPoolRecordObject	= 2;

extern void		MemMgrValidate (void *object);
extern void		MemMgrAnalyze(int mask, Stream *stream);
extern MemMgr*	MemMgrGetFixedPool (int id);

extern MemObject* MemMgrFindPriorBlock (void *block);

extern void MemMgrValidate ();

#  else // PERFORMANCE_TREE_USE_MEMORY_ALLOCATOR_VERSION 1
#error performance tree: no memory manager chosen
#  endif // PERFORMANCE_TREE_USE_MEMORY_ALLOCATOR_VERSION --- version 1
#endif // PERFORMANCE_TREE_USE_MEMORY_ALLOCATOR_VERSION --- version 0

#endif // _MEMORY_MANAGER_H
