/*
 * holywisp: the server binary. Config file + flags in, SIGINT/SIGTERM out (a drain first with
 * drain-timeout-s, at once for a second one), SIGUSR1/SIGUSR2 for the log level of a running
 * server, and a crash report on the way out of a fatal signal.
 */
#include "holywisp/hw.h"
#include "holywisp/log.h"
#include "holywisp/server.h"
#include "holywisp/sys.h"

#include "config.h"

#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static hw_server *g_server;
// Held by the stdin watcher and the stop-signal thread while they stop the server and by main
// while it takes the server away to free it: these can coincide when the parent sends SIGTERM and
// then dies.
static pthread_mutex_t g_server_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_drain_timeout_s; // the config's, for the stop-signal thread
static int g_stops;           // SIGTERM and SIGINT taken so far (under g_server_lock)

// Where hw_sys_stop_signals cannot take them (Windows): a plain handler, and no drain.
static void on_signal(int signo) {
	// hw_server_stop only flips atomics and writes to eventfds: async-signal-safe enough.
	if (g_server) hw_server_stop(g_server);
}

// SIGTERM or SIGINT, on a thread of its own (hw_sys_stop_signals), so a drain can be started here.
// The first one drains when drain-timeout-s says to; a second, or the first without it, stops at
// once. One that comes before the server exists is held until it does (main looks at g_stops).
static void on_stop_signal(int which) {
	const char *name = which == 1 ? "SIGTERM" : "SIGINT";
	pthread_mutex_lock(&g_server_lock);
	int n = ++g_stops;
	if (g_server) {
		if (n == 1 && g_drain_timeout_s > 0) {
			HW_INFO("server", "%s: draining for up to %d s (another one stops at once)", name, g_drain_timeout_s);
			hw_server_drain(g_server, (uint64_t)g_drain_timeout_s * 1000);
		} else {
			HW_INFO("server", "%s: stopping", name);
			hw_server_stop(g_server);
		}
	}
	pthread_mutex_unlock(&g_server_lock);
}

// SIGUSR1 makes the log one level more verbose, SIGUSR2 one level less, so a running relay can be
// looked at in detail without a restart that would drop every client. Never quieter than error
// by signal: `none` is only ever the config's choice. Each change is logged at the new level, the
// one level sure to be written.
static void on_user_signal(int which) {
	int cur = hw_log_get_level();
	int next = cur;
	if (which == 1 && cur > HW_LOG_DEBUG) next = cur - 1;
	if (which == 2 && cur < HW_LOG_ERROR) next = cur + 1;
	hw_log_set_level(next);
	if (next < HW_LOG_NONE) {
		hw_log(next, "server", "log level %s (SIGUSR1: more, SIGUSR2: less)", hw_log_level_name(next));
	}
}

// stop-on-stdin-eof: a parent that holds the other end of our stdin cannot die without the kernel
// closing it, whatever killed the parent. Bytes that arrive are ignored; only the end matters.
static void *stdin_watch(void *arg) {
	char buf[256];
	for (;;) {
		ssize_t n = read(STDIN_FILENO, buf, sizeof(buf));
		if (n > 0 || (n < 0 && errno == EINTR)) continue;
		if (n < 0) {
			HW_WARN("server", "stop-on-stdin-eof: cannot read stdin (%s); not watching it", strerror(errno));
			return NULL;
		}
		break;
	}
	pthread_mutex_lock(&g_server_lock);
	if (g_server) {
		HW_INFO("server", "stdin closed: the parent process is gone");
		hw_server_stop(g_server);
	}
	pthread_mutex_unlock(&g_server_lock);
	return NULL;
}

// --check-config is what the binary does, not a configuration, so it is taken out of argv before
// the rest is parsed, wherever it stands. 1 when it was there.
static int take_check_flag(int *argc, char **argv) {
	int found = 0, out = 1;
	for (int i = 1; i < *argc; i++) {
		if (argv[i] && !strcmp(argv[i], "--check-config")) {
			found = 1;
			continue;
		}
		argv[out++] = argv[i];
	}
	argv[out] = NULL;
	*argc = out;
	return found;
}

int main(int argc, char **argv) {
	hw_server_config cfg;
	hw_server_config_defaults(&cfg);
	char err[512];
	int check = take_check_flag(&argc, argv);
	int r = hw_config_parse_args(&cfg, argc, argv, err, sizeof(err));
	if (r > 0) return 0;
	if (r < 0) {
		fprintf(stderr, "holywisp: %s\n", err);
		if (check) return 1;
		fprintf(stderr, "try '%s --help'\n", argv[0]);
		return 2;
	}
	hw_log_set_level(cfg.log_level);
	// A fatal signal says what it was, which thread took it (the workers are named) and where. A
	// signal a sanitizer already handles is left to it.
	if (!check && hw_sys_crash_init(HW_VERSION HW_VERSION_SUFFIX) != 0 && errno != ENOTSUP) {
		HW_WARN("server", "no crash reports: %s", strerror(errno));
	}
	if (check) {
		// Whether the server would start with this, decided as hw_server_new decides it, with
		// nothing bound: a pre-deploy gate that runs beside the server it is about to replace.
		if (hw_server_config_check(&cfg, err, sizeof(err)) != 0) {
			fprintf(stderr, "holywisp: configuration refused: %s\n", err);
			return 1;
		}
		printf("holywisp %s%s: configuration ok\n", HW_VERSION, HW_VERSION_SUFFIX);
		return 0;
	}
	// Before hw_server_new, which starts the resolver's threads: every thread from here on has the
	// two signals blocked, and only the one this makes takes them.
	if (hw_sys_user_signals(on_user_signal) != 0 && errno != ENOTSUP) {
		HW_WARN("server", "cannot take SIGUSR1/SIGUSR2 for the log level (%s); they would end the server",
		        strerror(errno));
	}
	g_drain_timeout_s = cfg.drain_timeout_s;
	int stop_thread = hw_sys_stop_signals(on_stop_signal) == 0;
	if (!stop_thread && errno != ENOTSUP) {
		HW_WARN("server", "cannot take SIGTERM/SIGINT on a thread (%s); they stop the server without a drain",
		        strerror(errno));
	}

	hw_server *server = hw_server_new(&cfg);
	if (!server) {
		fprintf(stderr, "holywisp: cannot start: %s\n", strerror(errno));
		return 1;
	}
	pthread_mutex_lock(&g_server_lock);
	int stopped_early = g_stops > 0; // asked to stop while it was being made
	if (!stopped_early) g_server = server;
	pthread_mutex_unlock(&g_server_lock);
	if (stopped_early) {
		HW_INFO("server", "stopped before it started");
		hw_server_free(server);
		return 0;
	}
	if (!stop_thread) {
		struct sigaction sa;
		memset(&sa, 0, sizeof(sa));
		sa.sa_handler = on_signal;
		sigemptyset(&sa.sa_mask);
		sigaction(SIGINT, &sa, NULL);
		sigaction(SIGTERM, &sa, NULL);
	}

	if (cfg.stop_on_stdin_eof) {
		pthread_t watcher;
		if (pthread_create(&watcher, NULL, stdin_watch, NULL) == 0) {
			pthread_detach(watcher);
		} else {
			HW_WARN("server", "stop-on-stdin-eof: cannot start the watcher thread");
		}
	}

	HW_INFO("server", "holywisp %s starting", HW_VERSION);
	r = hw_server_run(g_server);
	HW_INFO("server", "shutting down");
	pthread_mutex_lock(&g_server_lock);
	g_server = NULL;
	pthread_mutex_unlock(&g_server_lock);
	hw_server_free(server);
	return r == 0 ? 0 : 1;
}
