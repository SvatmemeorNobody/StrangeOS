#ifndef CC_ASSERT_H
#define CC_ASSERT_H
void __assert_fail(const char *expr, const char *file, int line);
#ifdef NDEBUG
#define assert(x) ((void)0)
#else
#define assert(x) do { if (!(x)) __assert_fail(#x, __FILE__, __LINE__); } while (0)
#endif
#endif
