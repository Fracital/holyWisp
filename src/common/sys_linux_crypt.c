/*
 * holywisp/sys.h for Linux, the part only the server calls: crypt(3), resolved at runtime.
 *
 * No link-time -lcrypt is used because glibc 2.34+ folded crypt into libc and modern distros
 * (such as Fedora 44) dropped libcrypt.so.1, shipping only libcrypt.so.2.
 *
 * Resolution order:
 *   1. dlopen("libcrypt.so.2", RTLD_LAZY | RTLD_LOCAL)
 *   2. dlopen("libcrypt.so.1", RTLD_LAZY | RTLD_LOCAL)
 *   3. dlsym(RTLD_DEFAULT, ...) (libc.so.6 directly on glibc 2.34+)
 *
 * Prefer crypt_r with a per-call struct crypt_data so auth threads do not race. If only crypt is
 * exported, serialize the call and the copy out with g_crypt_lock.
 */
#include "holywisp/hw.h"
#include "holywisp/sys.h"

#include <crypt.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>

typedef char *(*hw_crypt_r_fn)(const char *key, const char *setting, struct crypt_data *data);
typedef char *(*hw_crypt_fn)(const char *key, const char *setting);

static pthread_once_t g_crypt_once = PTHREAD_ONCE_INIT;
static pthread_mutex_t g_crypt_lock = PTHREAD_MUTEX_INITIALIZER;
static void *g_crypt_dl = NULL;
static hw_crypt_r_fn g_crypt_r = NULL;
static hw_crypt_fn g_crypt = NULL;

static void crypt_bind_handle(void *h) {
	void *sym_r = dlsym(h, "crypt_r");
	if (sym_r) {
		memcpy(&g_crypt_r, &sym_r, sizeof(g_crypt_r));
	}
	void *sym = dlsym(h, "crypt");
	if (sym) {
		memcpy(&g_crypt, &sym, sizeof(g_crypt));
	}
}

static void crypt_init(void) {
	if (g_crypt_dl) return;
	static const char *const libs[] = {"libcrypt.so.2", "libcrypt.so.1"};
	for (size_t i = 0; i < sizeof(libs) / sizeof(libs[0]); i++) {
		void *h = hw_sys_dlopen(libs[i]);
		if (!h) continue;
		crypt_bind_handle(h);
		if (g_crypt_r || g_crypt) {
			g_crypt_dl = h;
			return;
		}
		hw_sys_dlclose(h);
	}
	crypt_bind_handle(RTLD_DEFAULT);
	if (!g_crypt_r && !g_crypt) {
		fprintf(stderr, "holywisp: crypt(3) unavailable (tried libcrypt.so.2, libcrypt.so.1, RTLD_DEFAULT); "
		                "hashed passwords disabled\n");
	}
}

int hw_sys_has_crypt(const char *setting) {
	(void)setting;
	pthread_once(&g_crypt_once, crypt_init);
	return (g_crypt_r != NULL || g_crypt != NULL) ? 1 : 0;
}

int hw_sys_crypt(const char *key, const char *setting, char *out, size_t out_cap) {
	pthread_once(&g_crypt_once, crypt_init);
	if (!g_crypt_r && !g_crypt) return -1;

	if (g_crypt_r) {
		struct crypt_data data;
		memset(&data, 0, sizeof(data));
		const char *got = g_crypt_r(key, setting, &data);
		// A failure token ("*0", "*1") is not a hash: it must never compare equal to a stored value.
		if (!got || got[0] == '*') return -1;
		size_t n = strlen(got);
		if (n >= out_cap) return -1;
		memcpy(out, got, n + 1);
		return 0;
	}

	pthread_mutex_lock(&g_crypt_lock);
	const char *got = g_crypt(key, setting);
	int rc = -1;
	if (got && got[0] != '*') {
		size_t n = strlen(got);
		if (n < out_cap) {
			memcpy(out, got, n + 1);
			rc = 0;
		}
	}
	pthread_mutex_unlock(&g_crypt_lock);
	return rc;
}

void *hw_sys_dlopen(const char *name) {
	return dlopen(name, RTLD_LAZY | RTLD_LOCAL);
}

void *hw_sys_dlsym(void *handle, const char *symbol) {
	return handle ? dlsym(handle, symbol) : NULL;
}

void hw_sys_dlclose(void *handle) {
	if (handle) dlclose(handle);
}
