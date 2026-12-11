/*
 * The kernel half of the event loop: readiness for a set of fds. loop.c owns everything else (the
 * fd table and its generations, timers, posted tasks, the batch hook) and is the same on every
 * platform; loop_epoll.c, loop_kqueue.c and loop_select.c each implement these five calls.
 *
 * Readiness is level-triggered: an fd is reported for as long as the condition holds and the
 * interest is registered. A backend may report an fd more than once in a batch, and may report
 * an event the interest no longer covers if it changed inside the batch; callbacks already have
 * to cope with a socket that turns out not to be ready.
 *
 * A peer's half-close counts as readable and is reported only while HW_EV_READ is registered. An
 * error or a full hang-up may be reported whatever the interest (epoll does), and it does not go
 * away: a callback that will not read or close the fd then must take it off the loop.
 */
#ifndef HOLYWISP_LOOP_BACKEND_H
#define HOLYWISP_LOOP_BACKEND_H

#include <stdint.h>

typedef struct hw_poll_event {
	int fd;
	uint32_t gen;    // the generation the fd was registered with
	unsigned events; // HW_EV_*
} hw_poll_event;

// A new poller, close-on-exec. It is a descriptor: close(2) frees it. -1 with errno on failure.
int hw_poller_open(void);

// What hw_loop_post() and hw_loop_stop() wake the loop through: fds[0] is watched for reading,
// writing eight bytes to fds[1] makes it readable, and both are non-blocking. They may be the
// same descriptor. 0, or -1 with errno.
int hw_poller_wake_open(int fds[2]);

// Set the interest in fd to `events` (HW_EV_READ | HW_EV_WRITE, or 0 for errors and hang-ups only
// where the kernel reports those unasked). `old` is the interest it has now; `fresh` is nonzero
// when the fd is not in the poller yet. 0, or -1 with errno.
int hw_poller_set(int poller, int fd, int fresh, unsigned old, unsigned events, uint32_t gen);

// Forget fd, which had interest `events`. Harmless when the fd is already closed.
void hw_poller_del(int poller, int fd, unsigned events);
// Same as hw_poller_del when the caller is about to close(fd) immediately on a non-duplicated
// socket: epoll and kqueue remove it on close(2) without a syscall; select still updates its sets.
void hw_poller_forget(int poller, int fd, unsigned events);

// The unit hw_poller_wait keeps a timeout in, in microseconds: 1 where the kernel waits for a
// timespec or a timeval, 1000 where it waits only in milliseconds (and hw_poller_wait rounds up).
// Valid once a poller has been opened.
unsigned hw_poller_resolution_us(void);
// Nonzero when a failed non-blocking connect() always delivers HW_EV_ERROR or HW_EV_HUP.
int hw_poller_connect_error_event(void);
// Nonzero when hw_poller_set honours HW_EV_EDGE (EPOLLET).
int hw_poller_has_edge(void);

// Wait up to timeout_us microseconds (-1 = forever, 0 = poll) and fill out[0..max). The count, 0
// on timeout, or -1 with errno (EINTR included). A timeout is never cut short: where the kernel
// waits only in milliseconds it is rounded up to the next one, never down, so a timer is not
// polled for in a loop until it is due.
int hw_poller_wait(int poller, hw_poll_event *out, int max, int64_t timeout_us);

#endif
