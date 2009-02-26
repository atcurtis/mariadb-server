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
#    error No implementation of atomic64 on this platform
#  endif // sparc
#endif // __x86_64__

#endif // INCLUDED_ATOMIC64
