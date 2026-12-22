#ifndef INCLUDED_ATOMICFAST
#define INCLUDED_ATOMICFAST

#if defined(__LP64__) || defined(__x86_64__) || defined(__sparcv8) || defined(__sparcv9) || defined(__sun) || defined(_WIN32)
#  include "atomic64.h"
#  define ATOMIC_FAST_IS_64BIT 1
#else // __x86_64__ || sparc
// Fall back to a 32-bit atomic on this platform
#  define ATOMIC_FAST_IS_64BIT 0
#endif // __x86_64__

#if ATOMIC_FAST_IS_64BIT == 1

// Implement Fast-atomic as 64-bit atomic
typedef atomic64_t atomicfast_t;
#define ATOMICFAST_INIT ATOMIC64_INIT
#define atomicfast_set atomic64_set

#define atomicfast_read atomic64_read

#define atomicfast_add atomic64_add
#define atomicfast_add_return atomic64_add_return
#define atomicfast_inc atomic64_inc
#define atomicfast_inc_return atomic64_inc_return

#define atomicfast_dec atomic64_dec
#define atomicfast_dec_return atomic64_dec_return
#define atomicfast_sub atomic64_sub
#define atomicfast_sub_return atomic64_sub_return

#else // ATOMIC_FAST_IS_64BIT
// Implement Fast-atomic as 32-bit atomic
#if !defined(INTERLOCK_TYPE)
#  if defined(_WIN32)
#    define INTERLOCK_TYPE	long
#  else
#    define INTERLOCK_TYPE	int
#  endif
#endif
#include "Interlock.h"

typedef struct { volatile INTERLOCK_TYPE counter; } atomicfast_t;

#define ATOMICFAST_INIT(i)	{ (i) }

#define atomicfast_read(v)	((v)->counter)

#define atomicfast_set(v, i)	(((v)->counter) = i)

#define atomicfast_add(i, v) (INTERLOCKED_ADD(&(v)->counter, i))
#define atomicfast_sub(i, v) (INTERLOCKED_ADD(&(v)->counter, -i))

#define atomicfast_add_return(i, v) (INTERLOCKED_ADD(&(v)->counter, i))
#define atomicfast_sub_return(i, v) (INTERLOCKED_ADD(&(v)->counter, -i))

#define atomicfast_dec(v) (INTERLOCKED_ADD(&(v)->counter, -1))
#define atomicfast_inc(v) (INTERLOCKED_ADD(&(v)->counter, 1))
#define atomicfast_dec_return(v) (INTERLOCKED_ADD(&(v)->counter, -1))
#define atomicfast_inc_return(v) (INTERLOCKED_ADD(&(v)->counter, 1))
#endif // ATOMIC_FAST_IS_64BIT

#endif // INCLUDED_ATOMICFAST
