
#if defined(CHECK_WEAK_ATTRIBUTE)
extern void foobaritus() __attribute__ ((weak));
#elif defined(CHECK_WEAK_PRAGMA)
extern void foobaritus();
#pragma weak foobaritus
#elif defined(CHECK_WEAK_IMPORT)
extern void foobaritus() __attribute__ ((weak_import));
#else
#error "Check not declared"
#endif

int main()
{
  foobaritus();
  return 0;
}
