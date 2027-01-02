/*
 * holywisp/loop.h implementation.
 *
 * Fds live in a table indexed by fd with a generation counter: events carry (fd, gen) so an fd
 * closed and reused inside the same dispatch batch is never handed to the wrong watcher. Timers
 * are a binary min-heap of heap-allocated nodes that know their index, so cancel is O(log n). The
 * heap is in microseconds; a millisecond timer is due on a millisecond's tick, as it was when the
 * heap was in milliseconds, and only a microsecond timer is due in between.
 * Posted tasks sit on a mutex-protected queue and wake the loop through a descriptor it watches.
 *
 * Waiting for readiness is the kernel's part and lives behind loop_backend.h (loop_epoll.c on
 * Linux, loop_kqueue.c on macOS, loop_select.c on Windows); nothing in this file is specific to
 * any of them.
 */
#include "holywisp/loop.h"

#include "holywisp/hw.h"

#include "loop_backend.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define LOOP_MAX_EVENTS     512
#define LOOP_POOL_MAX       256
#define LOOP_TIMER_POOL_MAX 1024

typedef struct fd_watch {
	hw_io_cb cb;
	void *ud;
	unsigned events;
	uint32_t gen;
	int active;
	int defer_idx; // its entry in defer_events plus one, 0 when it has none
} fd_watch;

struct hw_timer {
	uint64_t repeat; // microseconds, or for a millisecond timer milliseconds
	int ms;          // a millisecond timer: due on a tick of hw_now_ms
	size_t index;    // position in the 4-ary heap
	hw_timer_cb cb;
	void *ud;
	struct hw_timer *pool_next; // freelist link while in loop->timer_pool
};

// Inline deadline in the 4-ary min-heap so comparisons stay contiguous in one 64 B cache line
// (4 children per line) with zero hw_timer pointer chases.
typedef struct timer_entry {
	uint64_t when; // microseconds of hw_now_us
	hw_timer *timer;
} timer_entry;

typedef struct task {
	hw_task_cb cb;
	void *ud;
	struct task *next;
} task;

struct hw_loop {
	int poller;
	int wake_rd; // watched; readable once something was written to wake_wr
	int wake_wr; // may be the same descriptor
	fd_watch *fds;
	int fd_cap;

	timer_entry *timers; // 4-ary min-heap
	size_t ntimers;
	size_t timer_cap;
	hw_timer *timer_pool;
	int timer_pool_n;

	pthread_mutex_t task_lock;
	task *task_head;
	task *task_tail;
	task *task_pool;
	int task_pool_n;
	_Atomic int task_pending; // L4: avoids locking task_lock twice per iteration when empty

	pthread_t owner;
	_Atomic int in_dispatch; // 1 while owner is inside callbacks (skips eventfd wake on self-post)

	hw_batch_cb batch_cb;
	void *batch_ud;
	unsigned busy_poll_us;
	int was_busy; // the previous iteration delivered events
	uint64_t iterations;
	uint64_t now_us; // cached monotonic timestamp refreshed after each poller wait
	hw_poll_event *defer_events;
	hw_poll_event *deferred;
	hw_poll_event defer_buf_a[LOOP_MAX_EVENTS];
	hw_poll_event defer_buf_b[LOOP_MAX_EVENTS];
	hw_poll_event events[LOOP_MAX_EVENTS];
	int ndefer;

	_Atomic int stop;
};

// ---------------------------------------------------------------------------------- hw.h helpers

uint64_t hw_now_us(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

uint64_t hw_now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

int hw_set_nonblock(int fd) {
	int fl = fcntl(fd, F_GETFL, 0);
	return (fl < 0 || fcntl(fd, F_SETFL, fl | O_NONBLOCK) < 0) ? -1 : 0;
}

int hw_set_cloexec(int fd) {
	int fl = fcntl(fd, F_GETFD, 0);
	return (fl < 0 || fcntl(fd, F_SETFD, fl | FD_CLOEXEC) < 0) ? -1 : 0;
}

// ---------------------------------------------------------------------------------- lifecycle

static void wake_cb(hw_loop *loop, int fd, unsigned events, void *ud) {
	// Empty it: an eventfd in one read, a pipe in as many as it holds wakeups.
	uint64_t v[8];
	while (read(fd, v, sizeof(v)) == (ssize_t)sizeof(v)) {
	}
}

static void wake(hw_loop *loop) {
	uint64_t one = 1;
	ssize_t r = write(loop->wake_wr, &one, sizeof(one));
	(void)r; // full means a wakeup is already pending
}

hw_loop *hw_loop_new(void) {
	hw_loop *loop = calloc(1, sizeof(*loop));
	if (!loop) return NULL;
	int wakefds[2] = {-1, -1};
	loop->poller = hw_poller_open();
	if (loop->poller < 0 || hw_poller_wake_open(wakefds) != 0) goto fail;
	loop->wake_rd = wakefds[0];
	loop->wake_wr = wakefds[1];
	loop->defer_events = loop->defer_buf_a;
	loop->deferred = loop->defer_buf_b;
	pthread_mutex_init(&loop->task_lock, NULL);
	if (hw_loop_add_fd(loop, loop->wake_rd, HW_EV_READ, wake_cb, NULL) != 0) {
		pthread_mutex_destroy(&loop->task_lock);
		goto fail;
	}
	return loop;
fail:
	if (loop->poller >= 0) close(loop->poller);
	if (wakefds[0] >= 0) close(wakefds[0]);
	if (wakefds[1] >= 0 && wakefds[1] != wakefds[0]) close(wakefds[1]);
	free(loop->fds);
	free(loop);
	return NULL;
}

void hw_loop_free(hw_loop *loop) {
	if (!loop) return;
	for (size_t i = 0; i < loop->ntimers; i++) free(loop->timers[i].timer);
	free(loop->timers);
	while (loop->timer_pool) {
		hw_timer *tp = loop->timer_pool;
		loop->timer_pool = tp->pool_next;
		free(tp);
	}
	task *t = loop->task_head;
	while (t) {
		task *next = t->next;
		free(t);
		t = next;
	}
	while (loop->task_pool) {
		task *tp = loop->task_pool;
		loop->task_pool = tp->next;
		free(tp);
	}
	pthread_mutex_destroy(&loop->task_lock);
	close(loop->wake_rd);
	if (loop->wake_wr != loop->wake_rd) close(loop->wake_wr);
	close(loop->poller);
	free(loop->fds);
	free(loop);
}

// ---------------------------------------------------------------------------------- fds

static int fd_table_grow(hw_loop *loop, int fd) {
	if (fd < loop->fd_cap) return 0;
	int cap = loop->fd_cap ? loop->fd_cap : 64;
	while (cap <= fd) cap *= 2;
	fd_watch *p = realloc(loop->fds, (size_t)cap * sizeof(*p));
	if (!p) {
		errno = ENOMEM;
		return -1;
	}
	memset(p + loop->fd_cap, 0, (size_t)(cap - loop->fd_cap) * sizeof(*p));
	loop->fds = p;
	loop->fd_cap = cap;
	return 0;
}

// A deferred read for an fd that is leaving the loop is cancelled: its entry would carry the old
// generation, and a defer for the next watch of that number would be merged into it and lost.
static void defer_drop(hw_loop *loop, fd_watch *w) {
	if (w->defer_idx) loop->defer_events[w->defer_idx - 1].events = 0;
	w->defer_idx = 0;
}

int hw_loop_add_fd(hw_loop *loop, int fd, unsigned events, hw_io_cb cb, void *ud) {
	if (fd < 0 || fd_table_grow(loop, fd) != 0) return -1;
	fd_watch *w = &loop->fds[fd];
	if (w->active) {
		errno = EEXIST;
		return -1;
	}
	w->cb = cb;
	w->ud = ud;
	w->events = events;
	w->gen++;
	w->active = 1;
	if (hw_poller_set(loop->poller, fd, 1, 0, events, w->gen) != 0) {
		w->active = 0;
		return -1;
	}
	return 0;
}

int hw_loop_mod_fd(hw_loop *loop, int fd, unsigned events) {
	if (fd < 0 || fd >= loop->fd_cap || !loop->fds[fd].active) {
		errno = ENOENT;
		return -1;
	}
	fd_watch *w = &loop->fds[fd];
	if (w->events == events) return 0;
	if (hw_poller_set(loop->poller, fd, 0, w->events, events, w->gen) != 0) return -1;
	w->events = events;
	return 0;
}

void hw_loop_del_fd(hw_loop *loop, int fd) {
	if (fd < 0 || fd >= loop->fd_cap || !loop->fds[fd].active) return;
	defer_drop(loop, &loop->fds[fd]);
	loop->fds[fd].active = 0;
	loop->fds[fd].cb = NULL;
	hw_poller_del(loop->poller, fd, loop->fds[fd].events);
}

void hw_loop_forget_fd(hw_loop *loop, int fd) {
	if (fd < 0 || fd >= loop->fd_cap || !loop->fds[fd].active) return;
	defer_drop(loop, &loop->fds[fd]);
	loop->fds[fd].active = 0;
	loop->fds[fd].cb = NULL;
	hw_poller_forget(loop->poller, fd, loop->fds[fd].events);
}

void hw_loop_park_fd(hw_loop *loop, int fd) {
	if (fd < 0 || fd >= loop->fd_cap || !loop->fds[fd].active) return;
	defer_drop(loop, &loop->fds[fd]); // rebind keeps the generation: it would reach the next owner
	loop->fds[fd].active = 0;
	loop->fds[fd].cb = NULL;
	loop->fds[fd].ud = NULL;
}

void hw_loop_rebind_fd(hw_loop *loop, int fd, hw_io_cb cb, void *ud) {
	if (fd < 0 || fd >= loop->fd_cap) return;
	loop->fds[fd].cb = cb;
	loop->fds[fd].ud = ud;
	loop->fds[fd].active = 1;
}

void hw_loop_defer_fd(hw_loop *loop, int fd, unsigned events) {
	if (fd < 0 || fd >= loop->fd_cap || !loop->fds[fd].active) return;
	fd_watch *w = &loop->fds[fd];
	if (w->defer_idx) {
		// Once per pass: a stream read from its epoll event and from its deferred one in the same
		// pass deferred itself twice, and the copies filled the list.
		loop->defer_events[w->defer_idx - 1].events |= events;
		return;
	}
	if (loop->ndefer >= LOOP_MAX_EVENTS) {
		// Dropped, an edge-triggered fd with bytes still waiting was never reported again and its
		// stream or connection stopped being read. A MOD re-arms it: epoll reports a ready fd anew.
		hw_poller_set(loop->poller, fd, 0, w->events, w->events, w->gen);
		return;
	}
	loop->defer_events[loop->ndefer++] = (hw_poll_event){
	    .fd = fd,
	    .gen = w->gen,
	    .events = events,
	};
	w->defer_idx = loop->ndefer;
}

// ---------------------------------------------------------------------------------- timers

static void heap_sift_up(hw_loop *loop, size_t i, uint64_t when, hw_timer *t) {
	timer_entry *timers = loop->timers;
	while (i > 0) {
		size_t parent = (i - 1) >> 2;
		if (timers[parent].when <= when) break;
		timers[i] = timers[parent];
		timers[i].timer->index = i;
		i = parent;
	}
	timers[i].when = when;
	timers[i].timer = t;
	t->index = i;
}

static void heap_sift_down(hw_loop *loop, size_t i, uint64_t when, hw_timer *t) {
	timer_entry *timers = loop->timers;
	size_t n = loop->ntimers;
	for (;;) {
		size_t c = (i << 2) + 1;
		if (c >= n) break;
		size_t best = c;
		uint64_t best_when = timers[c].when;
		if (HW_LIKELY(c + 3 < n)) {
			uint64_t w1 = timers[c + 1].when;
			uint64_t w2 = timers[c + 2].when;
			uint64_t w3 = timers[c + 3].when;
			if (w1 < best_when) {
				best = c + 1;
				best_when = w1;
			}
			if (w2 < best_when) {
				best = c + 2;
				best_when = w2;
			}
			if (w3 < best_when) {
				best = c + 3;
				best_when = w3;
			}
		} else {
			for (size_t j = c + 1; j < n; j++) {
				if (timers[j].when < best_when) {
					best = j;
					best_when = timers[j].when;
				}
			}
		}
		if (when <= best_when) break;
		timers[i] = timers[best];
		timers[i].timer->index = i;
		i = best;
	}
	timers[i].when = when;
	timers[i].timer = t;
	t->index = i;
}

static void heap_remove(hw_loop *loop, size_t i) {
	size_t last = --loop->ntimers;
	if (i == last) return;
	timer_entry e = loop->timers[last];
	if (i > 0 && e.when < loop->timers[(i - 1) >> 2].when) {
		heap_sift_up(loop, i, e.when, e.timer);
	} else {
		heap_sift_down(loop, i, e.when, e.timer);
	}
}

static hw_timer *timer_alloc(hw_loop *loop) {
	hw_timer *t = loop->timer_pool;
	if (t) {
		loop->timer_pool = t->pool_next;
		loop->timer_pool_n--;
		return t;
	}
	return malloc(sizeof(*t));
}

static void timer_recycle(hw_loop *loop, hw_timer *t) {
	if (loop->timer_pool_n < LOOP_TIMER_POOL_MAX) {
		t->pool_next = loop->timer_pool;
		loop->timer_pool = t;
		loop->timer_pool_n++;
		return;
	}
	free(t);
}

static hw_timer *timer_add(hw_loop *loop, uint64_t when, uint64_t repeat, int ms, hw_timer_cb cb, void *ud) {
	if (loop->ntimers == loop->timer_cap) {
		size_t cap = loop->timer_cap ? loop->timer_cap * 2 : 32;
		timer_entry *p = realloc(loop->timers, cap * sizeof(*p));
		if (!p) return NULL;
		loop->timers = p;
		loop->timer_cap = cap;
	}
	hw_timer *t = timer_alloc(loop);
	if (!t) return NULL;
	t->repeat = repeat;
	t->ms = ms;
	t->cb = cb;
	t->ud = ud;
	t->pool_next = NULL;
	heap_sift_up(loop, loop->ntimers++, when, t);
	return t;
}

hw_timer *hw_loop_add_timer(hw_loop *loop, uint64_t delay_ms, uint64_t repeat_ms, hw_timer_cb cb, void *ud) {
	return timer_add(loop, (hw_now_ms() + delay_ms) * 1000, repeat_ms, 1, cb, ud);
}

hw_timer *hw_loop_add_timer_us(hw_loop *loop, uint64_t delay_us, uint64_t repeat_us, hw_timer_cb cb, void *ud) {
	return timer_add(loop, hw_now_us() + delay_us, repeat_us, 0, cb, ud);
}

unsigned hw_loop_timer_resolution_us(const hw_loop *loop) {
	(void)loop; // the backend's, the same for every loop of the process
	return hw_poller_resolution_us();
}

void hw_loop_cancel_timer(hw_loop *loop, hw_timer *t) {
	if (!t) return;
	heap_remove(loop, t->index);
	timer_recycle(loop, t);
}

static int timers_run(hw_loop *loop) {
	if (loop->ntimers == 0 || loop->timers[0].when > loop->now_us) return 0;
	int ran = 0;
	uint64_t now = loop->now_us;
	while (loop->ntimers > 0 && loop->timers[0].when <= now) {
		hw_timer *t = loop->timers[0].timer;
		hw_timer_cb cb = t->cb;
		void *ud = t->ud;
		if (t->repeat) {
			uint64_t next_when = t->ms ? (now / 1000 + t->repeat) * 1000 : now + t->repeat;
			heap_sift_down(loop, 0, next_when, t);
		} else {
			heap_remove(loop, 0);
			timer_recycle(loop, t);
		}
		cb(loop, ud);
		ran++;
	}
	return ran;
}

// Microseconds until the first timer is due, 0 when one is, -1 for none.
static int64_t timers_next_us(const hw_loop *loop) {
	if (loop->ntimers == 0) return -1;
	uint64_t when = loop->timers[0].when;
	uint64_t now = (loop->was_busy && when > loop->now_us + 2000) ? loop->now_us : hw_now_us();
	if (when <= now) return 0;
	uint64_t d = when - now;
	return d > 1000000000 ? 1000000000 : (int64_t)d;
}

// ---------------------------------------------------------------------------------- tasks

int hw_loop_post(hw_loop *loop, hw_task_cb cb, void *ud) {
	pthread_mutex_lock(&loop->task_lock);
	task *t = loop->task_pool;
	if (t) {
		loop->task_pool = t->next;
		loop->task_pool_n--;
	} else {
		pthread_mutex_unlock(&loop->task_lock);
		t = malloc(sizeof(*t));
		if (!t) {
			errno = ENOMEM;
			return -1;
		}
		pthread_mutex_lock(&loop->task_lock);
	}
	t->cb = cb;
	t->ud = ud;
	t->next = NULL;
	int was_empty = loop->task_head == NULL;
	if (loop->task_tail) {
		loop->task_tail->next = t;
	} else {
		loop->task_head = t;
	}
	loop->task_tail = t;
	atomic_store_explicit(&loop->task_pending, 1, memory_order_release);
	pthread_mutex_unlock(&loop->task_lock);
	if (was_empty) {
		int self = atomic_load_explicit(&loop->in_dispatch, memory_order_acquire) &&
		           pthread_equal(pthread_self(), loop->owner);
		if (!self) wake(loop);
	}
	return 0;
}

static int tasks_run(hw_loop *loop) {
	if (!atomic_load_explicit(&loop->task_pending, memory_order_acquire)) return 0;
	pthread_mutex_lock(&loop->task_lock);
	task *t = loop->task_head;
	loop->task_head = NULL;
	loop->task_tail = NULL;
	atomic_store_explicit(&loop->task_pending, 0, memory_order_relaxed);
	pthread_mutex_unlock(&loop->task_lock);
	task *done_head = NULL;
	task *done_tail = NULL;
	int done_n = 0;
	int ran = 0;
	while (t) {
		task *next = t->next;
		t->cb(loop, t->ud);
		ran++;
		if (done_n < LOOP_POOL_MAX) {
			t->next = done_head;
			done_head = t;
			if (!done_tail) done_tail = t;
			done_n++;
		} else {
			free(t);
		}
		t = next;
	}
	if (done_head) {
		pthread_mutex_lock(&loop->task_lock);
		if (loop->task_pool_n + done_n <= LOOP_POOL_MAX) {
			done_tail->next = loop->task_pool;
			loop->task_pool = done_head;
			loop->task_pool_n += done_n;
			done_head = NULL;
		} else {
			while (done_head && loop->task_pool_n < LOOP_POOL_MAX) {
				task *n = done_head->next;
				done_head->next = loop->task_pool;
				loop->task_pool = done_head;
				loop->task_pool_n++;
				done_head = n;
			}
		}
		pthread_mutex_unlock(&loop->task_lock);
		while (done_head) {
			task *n = done_head->next;
			free(done_head);
			done_head = n;
		}
	}
	return ran;
}

static int tasks_pending(hw_loop *loop) {
	return atomic_load_explicit(&loop->task_pending, memory_order_acquire);
}

uint64_t hw_loop_iterations(const hw_loop *loop) {
	return loop ? loop->iterations : 0;
}

// ---------------------------------------------------------------------------------- run

void hw_loop_set_batch_end(hw_loop *loop, hw_batch_cb cb, void *ud) {
	loop->batch_cb = cb;
	loop->batch_ud = ud;
}

void hw_loop_set_busy_poll(hw_loop *loop, unsigned us) {
	loop->busy_poll_us = us;
}

int hw_loop_run_once(hw_loop *loop, int timeout_ms) {
	loop->iterations++;
	atomic_store_explicit(&loop->in_dispatch, 1, memory_order_relaxed);
	if (tasks_pending(loop) && tasks_run(loop) > 0 && loop->batch_cb) loop->batch_cb(loop, loop->batch_ud);
	int64_t timeout_us;
	if (tasks_pending(loop) || loop->ndefer > 0 || atomic_load_explicit(&loop->stop, memory_order_relaxed)) {
		timeout_us = 0;
	} else {
		timeout_us = timeout_ms < 0 ? -1 : (int64_t)timeout_ms * 1000;
		int64_t next = timers_next_us(loop);
		if (next >= 0 && (timeout_us < 0 || next < timeout_us)) timeout_us = next;
	}
	atomic_store_explicit(&loop->in_dispatch, 0, memory_order_relaxed);

	hw_poll_event *events = loop->events;
	int n = 0;
	if (loop->busy_poll_us > 0 && loop->was_busy && timeout_us != 0) {
		// The peer that was just served usually answers before a sleep and a wakeup would be over.
		// A timer due sooner ends the polling, and the sleep after it is what is left of the wait:
		// a pacer's deadline is microseconds away.
		uint64_t start = hw_now_us(), now = start, until = start + loop->busy_poll_us;
		if (timeout_us > 0 && start + (uint64_t)timeout_us < until) until = start + (uint64_t)timeout_us;
		do {
			n = hw_poller_wait(loop->poller, events, LOOP_MAX_EVENTS, 0);
		} while (n == 0 && (now = hw_now_us()) < until && !atomic_load_explicit(&loop->stop, memory_order_relaxed));
		if (timeout_us > 0) {
			uint64_t end = start + (uint64_t)timeout_us;
			timeout_us = now >= end ? 0 : (int64_t)(end - now);
		}
	}
	if (n == 0) n = hw_poller_wait(loop->poller, events, LOOP_MAX_EVENTS, timeout_us);
	if (n < 0) {
		loop->was_busy = 0;
		if (errno == EINTR) return 0;
		return -1;
	}
	int nd = loop->ndefer;
	loop->was_busy = n > 0 || nd > 0;
	if (n > 0 || nd > 0 || loop->ntimers > 0) loop->now_us = hw_now_us();
	atomic_store_explicit(&loop->in_dispatch, 1, memory_order_relaxed);
	if (nd > 0) {
		// Ping-pong swap avoids copying up to LOOP_MAX_EVENTS entries per pass.
		hw_poll_event *tmp = loop->deferred;
		loop->deferred = loop->defer_events;
		loop->defer_events = tmp;
		loop->ndefer = 0;
		for (int i = 0; i < nd; i++) {
			int fd = loop->deferred[i].fd;
			if (fd >= 0 && fd < loop->fd_cap) loop->fds[fd].defer_idx = 0; // may defer again in this pass
		}
	}
	hw_poll_event *deferred = loop->deferred;
	for (int i = 0; i < n; i++) {
		int fd = events[i].fd;
		if (HW_UNLIKELY(fd < 0 || fd >= loop->fd_cap)) continue;
		fd_watch *w = &loop->fds[fd];
		if (HW_UNLIKELY(!w->active || w->gen != events[i].gen || !w->cb)) continue;
		w->cb(loop, fd, events[i].events, w->ud);
	}
	for (int i = 0; i < nd; i++) {
		int fd = deferred[i].fd;
		if (HW_UNLIKELY(fd < 0 || fd >= loop->fd_cap)) continue;
		fd_watch *w = &loop->fds[fd];
		if (HW_UNLIKELY(!w->active || w->gen != deferred[i].gen || !w->cb || !deferred[i].events)) continue;
		w->cb(loop, fd, deferred[i].events, w->ud);
	}
	// Flush deferred connection writes BEFORE housekeeping timers (beat_cb, sweep_cb) so low-latency
	// replies never wait behind timer work; flush again after timers in case a timer queued writes.
	if ((n > 0 || nd > 0) && loop->batch_cb) loop->batch_cb(loop, loop->batch_ud);
	if (timers_run(loop) > 0 && loop->batch_cb) loop->batch_cb(loop, loop->batch_ud);
	atomic_store_explicit(&loop->in_dispatch, 0, memory_order_relaxed);
	return 0;
}

int hw_loop_run(hw_loop *loop) {
	loop->owner = pthread_self();
	while (!atomic_load_explicit(&loop->stop, memory_order_relaxed)) {
		if (hw_loop_run_once(loop, -1) != 0) return -1;
	}
	// Give posted tasks (deferred frees) one last chance so nothing leaks on shutdown.
	tasks_run(loop);
	return 0;
}

void hw_loop_stop(hw_loop *loop) {
	atomic_store_explicit(&loop->stop, 1, memory_order_release);
	wake(loop);
}

int hw_loop_stopped(const hw_loop *loop) {
	return atomic_load_explicit(&loop->stop, memory_order_relaxed);
}

int hw_loop_connect_error_event(void) {
	return hw_poller_connect_error_event();
}

int hw_loop_has_edge(void) {
	return hw_poller_has_edge();
}

uint64_t hw_loop_now_us(const hw_loop *loop) {
	return loop && loop->now_us ? loop->now_us : hw_now_us();
}
