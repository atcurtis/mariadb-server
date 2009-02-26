#ifndef INCLUDED_ATOMICFAST
#define INCLUDED_ATOMICFAST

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

#endif // INCLUDED_ATOMICFAST
