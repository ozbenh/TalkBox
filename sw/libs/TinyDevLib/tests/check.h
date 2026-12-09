/*
 * Minimal test helpers shared by the host tests
 */
#ifndef _TDL_TESTS_CHECK_H
#define _TDL_TESTS_CHECK_H

#include <cstdio>

static int g_fails;

#define CHECK(x) do {							\
	if (!(x)) {							\
		g_fails++;						\
		printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x);	\
	}								\
} while (0)

static inline int test_result()
{
	if (g_fails)
		printf("%d FAILURES\n", g_fails);
	else
		printf("ALL OK\n");
	return g_fails != 0;
}

#endif /* _TDL_TESTS_CHECK_H */
