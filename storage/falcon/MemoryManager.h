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
#  define recordDataMemoryPool  recordManager
#  define recordMetaDataMemoryPool  recordManager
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
namespace Nfs {
class InfoTable;
class MemMgr;
} // namespace Nfs
#ifdef POSSIBLE
class MemControl;
struct MemObject;

#ifdef _DEBUG
	extern void* MemMgrAllocateDebug (size_t s, const char *file, int line);
	extern void* MemMgrPoolAllocateDebug (MemMgr *pool, size_t s, const char *file, int line);
	
	WINSTATIC ALWAYS_INLINE void* operator new(size_t s) THROWS_BAD_ALLOC
		{ return MemMgrAllocateDebug (s, __FILE__, __LINE__); }
		
	WINSTATIC ALWAYS_INLINE void* operator new(size_t s, const int  &n) 
		{ return MemMgrAllocateDebug (s, __FILE__, __LINE__); }
		
	WINSTATIC ALWAYS_INLINE void* operator new(size_t s, const char *file, int line) 
		{ return MemMgrAllocateDebug (s, file, line); }
		
	WINSTATIC ALWAYS_INLINE void* operator new[](size_t s) THROWS_BAD_ALLOC
		{ return MemMgrAllocateDebug (s, __FILE__, __LINE__); }
		
	WINSTATIC ALWAYS_INLINE void* operator new[](size_t s, const char *file, int line) THROWS_BAD_ALLOC
		{ return MemMgrAllocateDebug (s, file, line); }

	WINSTATIC ALWAYS_INLINE void* operator new(size_t s, MemMgr *pool) THROWS_BAD_ALLOC
		{ return MemMgrPoolAllocateDebug (pool, s, __FILE__, __LINE__); }

	WINSTATIC ALWAYS_INLINE void* operator new(size_t s, MemMgr *pool, const char *file, int line) 
		{ return MemMgrPoolAllocateDebug (pool, s, file, line); }
		
	WINSTATIC ALWAYS_INLINE void* operator new[](size_t s, MemMgr *pool) THROWS_BAD_ALLOC
		{ return MemMgrPoolAllocateDebug (pool, (unsigned int) s, __FILE__, __LINE__); }

	WINSTATIC ALWAYS_INLINE void* operator new[](size_t s, MemMgr *pool, const char *file, int line) 
		{ return MemMgrPoolAllocateDebug (pool,  s, file, line); }

#define POOL_NEW(arg) new(arg, THIS_FILE, __LINE__)
#define NEW	new (THIS_FILE, __LINE__)

#ifndef new
#define new NEW
#endif

#else
	extern void* MemMgrAllocate (size_t s);
	extern void* MemMgrPoolAllocate (MemMgr *pool, size_t s);
	
	WINSTATIC ALWAYS_INLINE void* operator new(size_t s) THROWS_BAD_ALLOC
		{ return MemMgrAllocate (s); }

	WINSTATIC ALWAYS_INLINE void* operator new(size_t s, MemMgr *pool) THROWS_BAD_ALLOC
		{ return ::MemMgrPoolAllocate (pool, s); }

	WINSTATIC ALWAYS_INLINE void* operator new[](size_t s, MemMgr *pool) THROWS_BAD_ALLOC
		{ return ::MemMgrPoolAllocate (pool,s); }

	WINSTATIC ALWAYS_INLINE void* operator new(size_t s, const int &n) THROWS_BAD_ALLOC
		{ return ::MemMgrAllocate (s); }

	WINSTATIC ALWAYS_INLINE void* operator new[](size_t s) THROWS_BAD_ALLOC
		{ return ::MemMgrAllocate (s); }
		
#define POOL_NEW(arg) new(arg)
#define NEW new
#endif
#endif // POSSIBLE

namespace Nfs {

enum MemMgrWhat {
	MemMgrSystemSummary,
	MemMgrSystemDetail,
	MemMgrRecordSummary,
	MemMgrRecordDetail
	};

// public variables/objects
extern class MemMgr generalMemoryPool;
extern class MemMgr recordMetaDataMemoryPool;
extern class MemMgr recordDataMemoryPool;

} // namespace Nfs

#define AGE_GROUPS 128
#define RETIRE_AGE_GROUPS (AGE_GROUPS * 2)

/////////////////////////////////////////////////////////////////////
///////  COMMON ROUTINES
/////////////////////////////////////////////////////////////////////
// public functions
#ifdef MEM_DEBUG
/////////////////////////// DEBUG VERSIONS HAVE LINE and FILE
namespace Nfs {
extern void*  MemMgrPoolAllocate(MemMgr *pool, size_t s, const char *file, int line);
extern void   MemMgrPoolRelease (MemMgr *pool, void *address, const char *file, int line);
} // namespace Nfs
// new operators that do NOT know their memory pool (general pool)
WINSTATIC ALWAYS_INLINE void* operator new(size_t _size) THROWS_BAD_ALLOC
	{ return Nfs::MemMgrPoolAllocate(&Nfs::generalMemoryPool, _size, __FILE__ , __LINE__); }

WINSTATIC ALWAYS_INLINE void* operator new(size_t _size, const int  &_ignore) THROWS_BAD_ALLOC
	{ return Nfs::MemMgrPoolAllocate(&Nfs::generalMemoryPool, _size, __FILE__ , __LINE__); }

WINSTATIC ALWAYS_INLINE void* operator new[](size_t _size) THROWS_BAD_ALLOC
	{ return Nfs::MemMgrPoolAllocate(&Nfs::generalMemoryPool, _size, __FILE__ , __LINE__); }

// new operators that KNOW their memory pool "placement new"
WINSTATIC ALWAYS_INLINE void* operator new(size_t _size, Nfs::MemMgr *_pool) THROWS_BAD_ALLOC
	{ return Nfs::MemMgrPoolAllocate(_pool, _size, __FILE__ , __LINE__); }

WINSTATIC ALWAYS_INLINE void* operator new[](size_t _size, Nfs::MemMgr *_pool) THROWS_BAD_ALLOC
	{ return Nfs::MemMgrPoolAllocate(_pool, _size, __FILE__ , __LINE__); }

// delete operators that do NOT know their memory pool (general pool)
WINSTATIC ALWAYS_INLINE void operator delete(void *object) THROWS_NOTHING
	{ Nfs::MemMgrPoolRelease(&Nfs::generalMemoryPool, object, __FILE__ , __LINE__); }
	
WINSTATIC ALWAYS_INLINE void operator delete[](void *object) THROWS_NOTHING
	{ Nfs::MemMgrPoolRelease(&Nfs::generalMemoryPool, object, __FILE__ , __LINE__); }

// delete operators that KNOW their memory pool "placement delete"
namespace Nfs {
template<class T> void MemMgrDestory(T* _obj, MemMgr *_pool)
{
	if (_obj) {
		_obj->~T();		// explicit destructor call
		MemMgrPoolRelease(_pool, _obj, __FILE__ , __LINE__);
	}
}
} // namespace Nfs

#define RECORD_DATA_POOL_NEW(_size)	Nfs::MemMgrPoolAllocate(&Nfs::recordDataMemoryPool, _size, __FILE__ , __LINE__)
#define RECORD_DATA_POOL_DELETE(_address)	Nfs::MemMgrPoolRelease(&Nfs::recordDataMemoryPool, _address, __FILE__ , __LINE__)
#else // MEM_DEBUG

/////////////////////////// NON-DEBUG VERSIONS ARE FASTER
namespace Nfs {
extern void*  MemMgrPoolAllocate(MemMgr *pool, size_t s);
extern void   MemMgrPoolRelease (MemMgr *pool, void *address);
} // namespace Nfs
// new operators that do NOT know their memory pool (general pool)
WINSTATIC ALWAYS_INLINE void* operator new(size_t _size) THROWS_BAD_ALLOC
	{ return Nfs::MemMgrPoolAllocate(&Nfs::generalMemoryPool, _size); }

WINSTATIC ALWAYS_INLINE void* operator new(size_t _size, const int  &_ignore) THROWS_BAD_ALLOC
	{ return Nfs::MemMgrPoolAllocate(&Nfs::generalMemoryPool, _size); }

WINSTATIC ALWAYS_INLINE void* operator new[](size_t _size) THROWS_BAD_ALLOC
	{ return Nfs::MemMgrPoolAllocate(&Nfs::generalMemoryPool, _size); }

// new operators that KNOW their memory pool "placement new"
WINSTATIC ALWAYS_INLINE void* operator new(size_t _size, Nfs::MemMgr *_pool) THROWS_BAD_ALLOC
	{ return Nfs::MemMgrPoolAllocate(_pool, _size); }

WINSTATIC ALWAYS_INLINE void* operator new[](size_t _size, Nfs::MemMgr *_pool) THROWS_BAD_ALLOC
	{ return Nfs::MemMgrPoolAllocate(_pool, _size); }

// delete operators that do NOT know their memory pool (general pool)
WINSTATIC ALWAYS_INLINE void operator delete(void *object) THROWS_NOTHING
	{ Nfs::MemMgrPoolRelease(&Nfs::generalMemoryPool, object); }
	
WINSTATIC ALWAYS_INLINE void operator delete[](void *object) THROWS_NOTHING
	{ Nfs::MemMgrPoolRelease(&Nfs::generalMemoryPool, object); }

// delete operators that KNOW their memory pool "placement delete"
namespace Nfs {
template<class T> void MemMgrDestory(T* _obj, MemMgr *_pool)
{
	if (_obj) {
		_obj->~T();		// explicit destructor call
		MemMgrPoolRelease(_pool, _obj);
	}
}
} // namespace Nfs

#define RECORD_DATA_POOL_NEW(_size)	Nfs::MemMgrPoolAllocate(&Nfs::recordDataMemoryPool, _size)
#define RECORD_DATA_POOL_DELETE(_address)	Nfs::MemMgrPoolRelease(&Nfs::recordDataMemoryPool, _address)
#endif // MEM_DEBUG

namespace Nfs {
extern void   MemMgrAnalyze(MemMgrWhat what, InfoTable *infoTable);
extern void   MemMgrSetMaxRecordMember (long long size);
extern uint64 MemMgrGetRecordDataPoolSize(void);
} // namespace Nfs

// implement the macros that do all the magic
// NEW is used to add file/line if we are debugging memory
#define NEW new

// "placement" macros
#define RECORD_POOL_NEW new(&Nfs::recordMetaDataMemoryPool)
#define RECORD_POOL_DELETE(_obj) Nfs::MemMgrDestory(_obj, &Nfs::recordMetaDataMemoryPool)

#define RECORD_VERSION_POOL_NEW new(&Nfs::recordMetaDataMemoryPool)
#define RECORD_VERSION_POOL_DELETE(_obj) Nfs::MemMgrDestory(_obj, &Nfs::recordMetaDataMemoryPool)

//#define RECORD_DATA_POOL_NEW new(&Nfs::recordDataMemoryPool)
//#define RECORD_DATA_POOL_DELETE(_obj) Nfs::MemMgrDestory(_obj, &Nfs::recordDataMemoryPool)

/////////////////////////////////////////////////////////////////////
///////  VERSION 0 --- STANDARD SYSTEM ALLOCATOR
/////////////////////////////////////////////////////////////////////
#if PERFORMANCE_TREE_USE_MEMORY_ALLOCATOR_VERSION == 0
//#warning performance tree: standard system memory manager used.
#  include <new>
#  include <stdlib.h>

// public variables/objects
namespace Nfs {
extern int recordDataMemoryPoolAgeShift;
} // namespace Nfs

// NO-OP functions
#  define MemMgrLogDump() {}

// see if we need to do cleanup and do it
#  define RECORD_POOL_CHECK_SCAVENGE {}
#  define RECORD_VERSION_POOL_CHECK_SCAVENGE {}
#  define RECORD_DATA_POOL_CHECK_SCAVENGE(_db) { \
	if (Nfs::recordDataMemoryPoolAgeShift) { \
		Nfs::recordDataMemoryPoolAgeShift = 0; \
		_db->increaseDBGeneration(); \
	} \
}

#else // PERFORMANCE_TREE_USE_MEMORY_ALLOCATOR_VERSION 0
#  if PERFORMANCE_TREE_USE_MEMORY_ALLOCATOR_VERSION == 1
/////////////////////////////////////////////////////////////////////
///////  VERSION 1 --- FALCON VERSION 1 LARGE/SMALL ALLOCATOR
/////////////////////////////////////////////////////////////////////
//#warning performance tree: falcon internal memory manager

#  define MEM_BIG_HEADER_BYTES (sizeof(MemBigHeader))
namespace Nfs {
extern uint64 recordPoolAllocCount;
struct MemObject;
} // namespace Nfs

#  define RECORD_POOL_CHECK_SCAVENGE {}
#  define RECORD_VERSION_POOL_CHECK_SCAVENGE {}
#  define RECORD_DATA_POOL_CHECK_SCAVENGE(_db) \
		if ((recordDataMemoryPoolAllocCount++ & 0xFF) == 0) \
			{ \
			_db->increaseDBGeneration(); \
			_db->scavengerThreadWakeup(false);
			} \

namespace Nfs {

// Memory pool identifiers
static const int MemMgrPoolDefault		 = 1;
static const int MemMgrPoolGeneral		 = 2;
static const int MemMgrPoolRecordData	 = 4;
static const int MemMgrPoolRecord		 = 8;
static const int MemMgrPoolRecordVersion = 16;
static const int MemMgrPoolAllPools		 = -1;

// Memory pool group identifiers

static const int MemMgrControlGeneral = 0; // general memory pool
static const int MemMgrControlRecord  = 1; // record and object memory pools

extern void		MemMgrValidate (void *object);
extern void		MemMgrAnalyze(int mask, Stream *stream);
extern MemMgr*	MemMgrGetFixedPool (int id);
extern MemControl* MemMgrGetControl (int id);

extern MemObject* MemMgrFindPriorBlock (void *block);

extern void MemMgrValidate ();

} // namespace Nfs

#  else // PERFORMANCE_TREE_USE_MEMORY_ALLOCATOR_VERSION 1
#error performance tree: no memory manager chosen
#  endif // PERFORMANCE_TREE_USE_MEMORY_ALLOCATOR_VERSION --- version 1
#endif // PERFORMANCE_TREE_USE_MEMORY_ALLOCATOR_VERSION --- version 0

#endif // _MEMORY_MANAGER_H
