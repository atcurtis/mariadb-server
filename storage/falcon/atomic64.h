#ifndef INCLUDED_ATOMIC64
#define INCLUDED_ATOMIC64

// assume multi-cpu
#define CONFIG_SMP

#ifdef __x86_64__
#  include "atomic64-x86_64.h"
#else // __x86_64__
#  if defined(__sparcv8) || defined(__sparcv9) || defined(__sun)
#    include "atomic64-sparc.h"
#  else
//#    warning using 32-bit implementation of atomic64 on this platform
// Implement 64-atomic as 32-bit atomic
#include <windows.h>

typedef struct { volatile LONGLONG counter; } atomic64_t;

#define ATOMIC64_INIT(i)	{ (i) }

#define atomic64_read(v)	((v)->counter)

#define atomic64_set(v, i)	(((v)->counter) = i)

#define atomic64_add(i, v) (InterlockedAdd64(&(v)->counter, i))
#define atomic64_sub(i, v) (InterlockedAdd64(&(v)->counter, -i))

#define atomic64_add_return(i, v) (InterlockedAdd64(&(v)->counter, i))
#define atomic64_sub_return(i, v) (InterlockedAdd64(&(v)->counter, -i))

#define atomic64_dec(v) (InterlockedAdd64(&(v)->counter, -1))
#define atomic64_inc(v) (InterlockedAdd64(&(v)->counter, 1))
#define atomic64_dec_return(v) (InterlockedAdd64(&(v)->counter, -1))
#define atomic64_inc_return(v) (InterlockedAdd64(&(v)->counter, 1))
#  endif // sparc
#endif // __x86_64__

#endif // INCLUDED_ATOMIC64
