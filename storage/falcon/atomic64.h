#ifndef INCLUDED_ATOMIC64
#define INCLUDED_ATOMIC64

#ifdef _WIN32
#  include "atomic64-win32.h"
#else // _WIN32
#  ifdef __x86_64__
#    include "atomic64-x86_64.h"
#  else // __x86_64__
#    if defined(__sparcv8) || defined(__sparcv9) || defined(__sun)
#      include "atomic64-sparc.h"
#    else // __sparcv8 || __sparcv9 || __sun
#      warning no 64-bit atomic implementation on this platform using 32-bit
// WARNING:  this is really a 32-bit atomic!!!!
#      if !defined(INTERLOCK_TYPE)
#        if defined(_WIN32)
#          define INTERLOCK_TYPE	long
#        else
#          define INTERLOCK_TYPE	int
#        endif
#      endif
#      include "Interlock.h"

typedef struct { volatile INTERLOCK_TYPE counter; } atomic64_t;

#      define ATOMIC64_INIT(i)	{ (i) }

#      define atomic64_read(v)	((v)->counter)

#      define atomic64_set(v, i)	(((v)->counter) = i)

#      define atomic64_add(i, v) (INTERLOCKED_ADD(&(v)->counter, i))
#      define atomic64_sub(i, v) (INTERLOCKED_ADD(&(v)->counter, -i))

#      define atomic64_add_return(i, v) (INTERLOCKED_ADD(&(v)->counter, i))
#      define atomic64_sub_return(i, v) (INTERLOCKED_ADD(&(v)->counter, -i))

#      define atomic64_dec(v) (INTERLOCKED_ADD(&(v)->counter, -1))
#      define atomic64_inc(v) (INTERLOCKED_ADD(&(v)->counter, 1))
#      define atomic64_dec_return(v) (INTERLOCKED_ADD(&(v)->counter, -1))
#      define atomic64_inc_return(v) (INTERLOCKED_ADD(&(v)->counter, 1))
#    endif // __sparcv8 || __sparcv9 || __sun
#  endif // __x86_64__
#endif // _WIN32

#endif // INCLUDED_ATOMIC64
