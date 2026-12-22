#ifndef INCLUDED_ATOMIC64_SPARC
#define INCLUDED_ATOMIC64_SPARC

// assume multi-cpu
#define CONFIG_SMP

// WARNING:  this is really a 32-bit atomic!!!!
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

#endif /* !(INCLUDED_ATOMIC64_SPARC) */
