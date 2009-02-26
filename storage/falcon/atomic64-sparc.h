#ifndef __ARCH_SPARC64_ATOMIC__
#define __ARCH_SPARC64_ATOMIC__
#include "Interlock.h"

typedef struct { volatile INTERLOCK_TYPE counter; } atomic64_t;

#define ATOMIC64_INIT(i)	{ (i) }

#define atomic64_read(v)	((v)->counter)

#define atomic64_set(v, i)	(((v)->counter) = i)

#define atomic64_add(i, v) (INTERLOCKED_ADD((v)->counter, i))
#define atomic64_sub(i, v) (INTERLOCKED_ADD((v)->counter, -i))

#define atomic64_add_ret(i, v) (INTERLOCKED_ADD((v)->counter, i))
#define atomic64_sub_ret(i, v) (INTERLOCKED_ADD((v)->counter, -i))

#define atomic64_dec(i, v) (INTERLOCKED_ADD((v)->counter, 1))
#define atomic64_inc(i, v) (INTERLOCKED_ADD((v)->counter, -1))
#define atomic64_dec_ret(i, v) (INTERLOCKED_ADD((v)->counter, 1))
#define atomic64_inc_ret(i, v) (INTERLOCKED_ADD((v)->counter, -1))

#endif /* !(__ARCH_SPARC64_ATOMIC__) */
