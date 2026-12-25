#ifndef SBITX_TEST_ASSERT_H
#define SBITX_TEST_ASSERT_H

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_tests_run = 0;
static int g_tests_failed = 0;

#define ASSERT_TRUE(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "  FAIL %s:%d: expected true: %s\n", __FILE__, __LINE__, #cond); \
		return 1; \
	} \
} while (0)

#define ASSERT_FALSE(cond) ASSERT_TRUE(!(cond))

#define ASSERT_EQ_INT(expected, actual) do { \
	long long _e = (long long)(expected); \
	long long _a = (long long)(actual); \
	if (_e != _a) { \
		fprintf(stderr, "  FAIL %s:%d: %s == %lld, expected %lld\n", \
		        __FILE__, __LINE__, #actual, _a, _e); \
		return 1; \
	} \
} while (0)

#define ASSERT_EQ_STR(expected, actual) do { \
	const char *_e = (expected); \
	const char *_a = (actual); \
	if (!_a || strcmp(_e, _a) != 0) { \
		fprintf(stderr, "  FAIL %s:%d: %s == \"%s\", expected \"%s\"\n", \
		        __FILE__, __LINE__, #actual, _a ? _a : "(null)", _e); \
		return 1; \
	} \
} while (0)

#define ASSERT_NEAR(expected, actual, tol) do { \
	double _e = (double)(expected); \
	double _a = (double)(actual); \
	if (fabs(_e - _a) > (double)(tol)) { \
		fprintf(stderr, "  FAIL %s:%d: %s == %.4f, expected %.4f (+/- %.4f)\n", \
		        __FILE__, __LINE__, #actual, _a, _e, (double)(tol)); \
		return 1; \
	} \
} while (0)

#define RUN_TEST(fn) do { \
	g_tests_run++; \
	int _rc = fn(); \
	if (_rc == 0) { \
		printf("  [PASS] %s\n", #fn); \
	} else { \
		g_tests_failed++; \
		printf("  [FAIL] %s\n", #fn); \
	} \
} while (0)

#define TEST_SUMMARY(suite_name) do { \
	printf("Suite %s: %d/%d passed\n", (suite_name), g_tests_run - g_tests_failed, g_tests_run); \
	return g_tests_failed == 0 ? 0 : 1; \
} while (0)

#endif /* SBITX_TEST_ASSERT_H */
