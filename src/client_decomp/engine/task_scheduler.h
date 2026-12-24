/*
 * task_scheduler.h: Reconstructed C11 TaskScheduler job table and frame loop.
 *
 * Reference layout: ~/src/kiemfp-Roblox/Base/rbx/TaskScheduler.cpp and
 * src/studio_decomp/client_bridge/task_scheduler.c.
 */
#ifndef CLIENT_DECOMP_TASK_SCHEDULER_H
#define CLIENT_DECOMP_TASK_SCHEDULER_H

#include "../client_abi.h"

#define RBX_SCHED_MAX_JOBS 32
#define RBX_SCHED_NAME_MAX 48

typedef void (*rbx_job_fn)(void *ctx, double dt);

typedef struct rbx_sched_job {
    uint8_t active;
    uint8_t enabled;
    int32_t priority;   /* higher runs first */
    double interval;    /* seconds between runs; 0.0 = every step */
    double accum_dt;
    double last_dt;
    uint64_t run_count;
    char name[RBX_SCHED_NAME_MAX];
    rbx_job_fn fn;
    void *ctx;
} rbx_sched_job_t;

typedef struct rbx_task_scheduler {
    uint64_t frame_index;
    double total_time;
    double target_dt;
    uint32_t job_count;
    rbx_sched_job_t jobs[RBX_SCHED_MAX_JOBS];
} rbx_task_scheduler_t;

RBX_EXPORT RBX_MSABI void rbx_scheduler_init(
    rbx_task_scheduler_t *sched, double target_fps);
RBX_EXPORT RBX_MSABI int rbx_scheduler_add_job(
    rbx_task_scheduler_t *sched,
    const char *name,
    int32_t priority,
    double interval,
    rbx_job_fn fn,
    void *ctx);
RBX_EXPORT RBX_MSABI int rbx_scheduler_set_job_enabled(
    rbx_task_scheduler_t *sched, const char *name, uint8_t enabled);
RBX_EXPORT RBX_MSABI int rbx_scheduler_remove_job(
    rbx_task_scheduler_t *sched, const char *name);
RBX_EXPORT RBX_MSABI uint32_t rbx_scheduler_step(
    rbx_task_scheduler_t *sched, double dt);

#endif /* CLIENT_DECOMP_TASK_SCHEDULER_H */
