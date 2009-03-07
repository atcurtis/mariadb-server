#ifndef INCLUDED_ATOMIC64_WIN32
#define INCLUDED_ATOMIC64_WIN32

#include <windows.h>

#ifdef _MSC_VER >= 1400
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
#else // _MSC_VER >= 1400
// WARNING! this compiler does NOT support 64-bit.  thus we'll use 32-bit
typedef struct { volatile LONG counter; } atomic64_t;

#define ATOMIC64_INIT(i)	{ (i) }

#define atomic64_read(v)	((v)->counter)

#define atomic64_set(v, i)	(((v)->counter) = i)

#define atomic64_add(i, v) (InterlockedAdd(&(v)->counter, i))
#define atomic64_sub(i, v) (InterlockedAdd(&(v)->counter, -i))

#define atomic64_add_return(i, v) (InterlockedAdd(&(v)->counter, i))
#define atomic64_sub_return(i, v) (InterlockedAdd(&(v)->counter, -i))

#define atomic64_dec(v) (InterlockedAdd(&(v)->counter, -1))
#define atomic64_inc(v) (InterlockedAdd(&(v)->counter, 1))
#define atomic64_dec_return(v) (InterlockedAdd(&(v)->counter, -1))
#define atomic64_inc_return(v) (InterlockedAdd(&(v)->counter, 1))
#endif // _MSC_VER >= 1400

#endif /* !(INCLUDED_ATOMIC64_WIN32) */
