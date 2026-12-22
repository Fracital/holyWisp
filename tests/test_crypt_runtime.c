/*
 * Regression test for runtime crypt(3) resolution (no link-time libcrypt.so.1 dependency).
 */
#include "holywisp/sys.h"

#include "test.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>

struct crypt_thread_arg {
	const char *key;
	const char *setting;
	char expected[160];
	int ok;
};

static void *crypt_worker(void *arg) {
	struct crypt_thread_arg *a = arg;
	char buf[160];
	for (int i = 0; i < 8; i++) {
		memset(buf, 0, sizeof(buf));
		if (hw_sys_crypt(a->key, a->setting, buf, sizeof(buf)) != 0 || strcmp(buf, a->expected) != 0) {
			a->ok = 0;
			return NULL;
		}
	}
	a->ok = 1;
	return NULL;
}

static void test_crypt_resolver(void) {
	static const char *const setting = "$6$holywispsalt$";
	static const char *const key = "hunter2";
	char a[160], b[160], c[160], tiny[4];

#if defined(__linux__)
	CHECK_EQ(hw_sys_has_crypt(setting), 1);
#else
	if (!hw_sys_has_crypt(setting)) {
		CHECK_EQ(hw_sys_crypt(key, setting, a, sizeof(a)), -1);
		return;
	}
#endif

	CHECK_EQ(hw_sys_crypt(key, setting, a, sizeof(a)), 0);
	CHECK_EQ(hw_sys_crypt(key, setting, b, sizeof(b)), 0);
	CHECK_EQ(hw_sys_crypt("different", setting, c, sizeof(c)), 0);

	// Compare only the first two characters for algorithm-prefix portability across libcrypt versions.
	CHECK(strlen(a) == 102, "expected SHA-512 hash length 102 for 12-char salt, got %zu (%s)", strlen(a), a);
	CHECK(a[0] == '$' && a[1] == '6', "expected $6 prefix, got \"%.2s\"", a);
	CHECK_STR(a, b);
	CHECK(strcmp(a, c) != 0, "distinct passwords must produce distinct hashes");
	CHECK_EQ(hw_sys_crypt(key, setting, tiny, sizeof(tiny)), -1);
}

static void test_crypt_threads(void) {
	static const char *const keys[4] = {"alpha-1", "beta-2", "gamma-3", "delta-4"};
	static const char *const settings[4] = {
	    "$6$saltone00001$",
	    "$6$salttwo00002$",
	    "$6$saltthree003$",
	    "$6$saltfour0004$",
	};
	if (!hw_sys_has_crypt(settings[0])) return;

	struct crypt_thread_arg args[4];
	pthread_t th[4];
	for (int i = 0; i < 4; i++) {
		args[i].key = keys[i];
		args[i].setting = settings[i];
		args[i].ok = 0;
		CHECK_EQ(hw_sys_crypt(keys[i], settings[i], args[i].expected, sizeof(args[i].expected)), 0);
	}
	for (int i = 0; i < 4; i++) {
		CHECK_EQ(pthread_create(&th[i], NULL, crypt_worker, &args[i]), 0);
	}
	for (int i = 0; i < 4; i++) {
		CHECK_EQ(pthread_join(th[i], NULL), 0);
		CHECK_EQ(args[i].ok, 1);
	}
}

int main(void) {
	RUN(test_crypt_resolver);
	RUN(test_crypt_threads);
	printf("%d checks passed\n", g_checks);
	return 0;
}
