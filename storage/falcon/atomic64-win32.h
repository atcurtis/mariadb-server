#ifndef INCLUDED_ATOMIC64_WIN32
#define INCLUDED_ATOMIC64_WIN32

#include <windows.h>

#if 1 && _MSC_VER >= 1400
typedef struct { volatile LONGLONG counter; } atomic64_t;

#define ATOMIC64_INIT(i)	{ (i) }
#define atomic64_set(v, i)	(((v)->counter) = i)

#define atomic64_read(v)	((v)->counter)

// InterlockedExchangeAdd* functions return the initial value
#define atomic64_add(i, v) {InterlockedExchangeAdd64(&(v)->counter, i);}
#define atomic64_sub(i, v) {InterlockedExchangeAdd64(&(v)->counter, -i);}

#define atomic64_add_return(i, v) (InterlockedExchangeAdd64(&(v)->counter, i) + i)
#define atomic64_sub_return(i, v) (InterlockedExchangeAdd64(&(v)->counter, -i) - i)

#define atomic64_inc(v) {InterlockedExchangeAdd64(&(v)->counter, 1); }
#define atomic64_dec(v) {InterlockedExchangeAdd64(&(v)->counter, -1); }
#define atomic64_inc_return(v) (InterlockedExchangeAdd64(&(v)->counter, 1) + 1)
#define atomic64_dec_return(v) (InterlockedExchangeAdd64(&(v)->counter, -1) - 1)
#else // _MSC_VER >= 1400
// WARNING! this compiler does NOT support 64-bit.  thus we'll use 32-bit
typedef struct { volatile LONG counter; } atomic64_t;

#define ATOMIC64_INIT(i)	{ (i) }
#define atomic64_set(v, i)	(((v)->counter) = i)

#define atomic64_read(v)	((v)->counter)

// InterlockedExchangeAdd* functions return the initial value
#define atomic64_add(i, v) {InterlockedExchangeAdd(&(v)->counter, i); }
#define atomic64_sub(i, v) {InterlockedExchangeAdd(&(v)->counter, -i); }

#define atomic64_add_return(i, v) (InterlockedExchangeAdd(&(v)->counter, i) + i)
#define atomic64_sub_return(i, v) (InterlockedExchangeAdd(&(v)->counter, -i) - i)

#define atomic64_inc(v) {InterlockedExchangeAdd(&(v)->counter, 1); }
#define atomic64_dec(v) {InterlockedExchangeAdd(&(v)->counter, -1); }
#define atomic64_inc_return(v) (InterlockedExchangeAdd(&(v)->counter, 1) + 1)
#define atomic64_dec_return(v) (InterlockedExchangeAdd(&(v)->counter, -1) - 1)
#endif // _MSC_VER >= 1400

#endif /* !(INCLUDED_ATOMIC64_WIN32) */
