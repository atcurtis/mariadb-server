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
#if !defined(INTERLOCK_TYPE)
#  if defined(_WIN32)
#    define INTERLOCK_TYPE	long
#  else
#    define INTERLOCK_TYPE	int
#  endif
#endif
#include "Interlock.h"

typedef struct { volatile INTERLOCK_TYPE counter; } atomic64_t;

#define ATOMIC64_INIT(i)	{ (i) }

#define atomic64_read(v)	((v)->counter)

#define atomic64_set(v, i)	(((v)->counter) = i)

#define atomic64_add(i, v) (INTERLOCKED_ADD(&(v)->counter, i))
#define atomic64_sub(i, v) (INTERLOCKED_ADD(&(v)->counter, -i))

#define atomic64_add_return(i, v) (INTERLOCKED_ADD(&(v)->counter, i))
#define atomic64_sub_return(i, v) (INTERLOCKED_ADD(&(v)->counter, -i))

#define atomic64_dec(v) (INTERLOCKED_ADD(&(v)->counter, -1))
#define atomic64_inc(v) (INTERLOCKED_ADD(&(v)->counter, 1))
#define atomic64_dec_return(v) (INTERLOCKED_ADD(&(v)->counter, -1))
#define atomic64_inc_return(v) (INTERLOCKED_ADD(&(v)->counter, 1))
#  endif // sparc
#endif // __x86_64__

#endif // INCLUDED_ATOMIC64
