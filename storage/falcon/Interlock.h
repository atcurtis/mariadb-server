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

#ifndef __INTERLOCK_H
#define __INTERLOCK_H

#if defined(__sun)
#include <sys/atomic.h>

#if (defined(__SunOS_5_8) || defined(__SunOS_5_9)) && defined(__SUNPRO_CC) && defined(__sparc)
#include "CompareAndSwapSparc.h"
#endif

#endif

#define INTERLOCKED_INCREMENT(variable)		interlockedIncrement(&variable)
#define INTERLOCKED_DECREMENT(variable)		interlockedDecrement(&variable)
#define INTERLOCKED_EXCHANGE(ptr, value)	interlockedExchange(ptr, value)
#define INTERLOCKED_ADD(ptr, value)			interlockedAdd(ptr, value)

namespace Nfs {

#ifdef _WIN32
} // namespace Nfs
#include <windows.h>
namespace Nfs {

#define COMPARE_EXCHANGE(target,compare,exchange)\
	(InterlockedCompareExchange(target,exchange,compare)==compare)

#define COMPARE_EXCHANGE_POINTER(target,compare,exchange)\
	(InterlockedCompareExchangePointer((void *volatile*) target,(void*)exchange,(void*)compare)==(void*)compare)
/*
  x86 compilers (both VS2003 or VS2005) never use instrinsics, but generate 
  function calls to kernel32 instead, even in the optimized build. 
  We force intrinsics as described in MSDN documentation for 
  _InterlockedCompareExchange.
  x64 on the other hand, always uses intrinsic version, even in debug build
*/
#ifdef _M_IX86
#if (_MSC_VER >= 1400)
} // namespace Nfs
#include <intrin.h>
namespace Nfs {
#else
/* Visual Studio 2003 and earlier do not have prototypes for atomic intrinsics */
extern "C" 
	{
	long _InterlockedIncrement(long volatile *Addend);
	long _InterlockedDecrement(long volatile *Addend);
	long _InterlockedExchangeAdd(long volatile *Addend, long Value);
	long _InterlockedExchange(long volatile *Target,long Value);
	long _InterlockedCompareExchange (long volatile *Target, long Value, long Comp);
	}
#pragma intrinsic(_InterlockedIncrement)
#pragma intrinsic(_InterlockedDecrement)
#pragma intrinsic(_InterlockedExchange)
#pragma intrinsic(_InterlockedExchangeAdd)
#pragma intrinsic(_InterlockedCompareExchange)
#endif /* _MSC_VER */

#define InterlockedIncrement		_InterlockedIncrement
#define InterlockedDecrement		_InterlockedDecrement
#define InterlockedExchangeAdd		_InterlockedExchangeAdd
#define InterlockedExchange			_InterlockedExchange
#define InterlockedCompareExchange	_InterlockedCompareExchange
/*
 No need to handle InterlockedCompareExchangePointer
 it is a defined as InterlockedCompareExchange. 
*/
#endif /*_M_IX86*/

#else /* _WIN32 */

#define COMPARE_EXCHANGE(target,compare,exchange)\
	(inline_cas(target,compare,exchange))
#define COMPARE_EXCHANGE_POINTER(target,compare,exchange)\
	(inline_cas_pointer((volatile void**)target,(void*)compare,(void*)exchange))

#endif /* _WIN32 */


inline int inline_cas (volatile int *target, int compare, int exchange)
{
#ifdef _WIN32
	/*
	   Windows 64 bit model is LLP64, longs are still 4 bytes like ints.
	   Need to perform explicit type casting to make the compiler happy.
	*/
	return COMPARE_EXCHANGE((volatile long *) target, compare, exchange);
#elif defined(__GNUC__) && !defined(__SUNPRO_CC)
	return __sync_bool_compare_and_swap(target, compare, exchange);
    /*
       We are running Sun Studio on Solaris >= 10 (SPARC or x86), use libc implementation
       Todo: get assembler version of atomic_cas_uint().
     */
#elif (defined(__SunOS_5_10) || defined(__SunOS_5_11)) && defined(__SUNPRO_CC)
	return (compare == atomic_cas_uint((volatile uint_t *)target, compare, exchange));
    /*
       We are running Sun Studio on Solaris < 10 (SPARC, no x86 yet), use inline assembler
    */
#elif defined(__sparc) && defined(__SUNPRO_CC)
	return cas_sparc(target, compare, exchange);

#else
#  error inline_cas not defined for this platform
#endif
}


inline char inline_cas_pointer (volatile void **target, void *compare, void *exchange)
{
#ifdef _WIN32
	return COMPARE_EXCHANGE_POINTER(target, compare, exchange);
#elif defined(__GNUC__) && !defined(__SUNPRO_CC)
	return __sync_bool_compare_and_swap((void *volatile*) target, compare, exchange);
    /*
       We are running Sun Studio on Solaris >= 10 (SPARC or x86), use libc implementation
       Todo: get assembler version of atomic_cas_ptr().
     */
#elif (defined(__SunOS_5_10) || defined(__SunOS_5_11)) && defined(__SUNPRO_CC)
	return (char)(compare == atomic_cas_ptr(target, compare, exchange));
    /*
       We are running Sun Studio on Solaris < 10 (SPARC, no x86 yet), use inline assembler
    */
#elif defined(__sparc) && defined(__SUNPRO_CC)
	return cas_pointer_sparc(target, compare, exchange);

#else
#  error inline_cas not defined for this platform
#endif
}


inline INTERLOCK_TYPE interlockedIncrement(volatile INTERLOCK_TYPE *ptr)
{
#ifdef _WIN32
	return InterlockedIncrement ((long*) ptr);
#elif defined(__GNUC__) && !defined(__SUNPRO_CC)
	return __sync_add_and_fetch(ptr, 1);
#else
	for (;;)
	{
		INTERLOCK_TYPE current= *ptr;
		INTERLOCK_TYPE ret= current + 1;
		if (COMPARE_EXCHANGE(ptr, current, ret))
			return ret;
	}
#endif
}


inline INTERLOCK_TYPE interlockedDecrement(volatile INTERLOCK_TYPE *ptr)
{
#ifdef _WIN32
	return InterlockedDecrement ((long*) ptr);
#elif defined(__GNUC__) && !defined(__SUNPRO_CC)
	return __sync_sub_and_fetch(ptr, 1);
#else
	for (;;)
	{
		INTERLOCK_TYPE current= *ptr;
		INTERLOCK_TYPE ret= current - 1;
		if (COMPARE_EXCHANGE(ptr, current, ret))
			return ret;
	}
#endif
}


inline INTERLOCK_TYPE interlockedAdd(volatile INTERLOCK_TYPE* addend,
									 INTERLOCK_TYPE value)
{
#ifdef _WIN32
	return InterlockedExchangeAdd((long*) addend, value);
#elif defined(__GNUC__) && !defined(__SUNPRO_CC)
	return __sync_add_and_fetch(addend, value);
#else
	for (;;)
	{
		INTERLOCK_TYPE current= *addend;
		INTERLOCK_TYPE ret= current + value;
		if (COMPARE_EXCHANGE(addend, current, ret))
			return ret;
	}
#endif
}


inline INTERLOCK_TYPE interlockedExchange(volatile INTERLOCK_TYPE* addend,
										  INTERLOCK_TYPE value)
{
#ifdef _WIN32
	return InterlockedExchange((long*) addend, value);
#elif defined(__GNUC__) && !defined(__SUNPRO_CC)
	return __atomic_exchange_n(addend, value, __ATOMIC_SEQ_CST);
#else
	for (;;)
	{
		INTERLOCK_TYPE ret= *addend;
		if (COMPARE_EXCHANGE(addend, ret, value))
			return ret;
	}
#endif
}


} // namespace Nfs

#endif
