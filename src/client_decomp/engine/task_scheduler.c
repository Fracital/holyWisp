/*
 * task_scheduler.c: Pure C11 TaskScheduler job table and frame tick loop.
 */
#include "task_scheduler.h"

RBX_EXPORT RBX_MSABI void rbx_scheduler_init(
    rbx_task_scheduler_t *sched, double target_fps) {
    if (sched == NULL) {
        return;
    }
    rbx_mem_zero(sched, sizeof(*sched));
    sched->target_dt = (target_fps > 1.0) ? (1.0 / target_fps) : (1.0 / 60.0);
}

RBX_EXPORT RBX_MSABI int rbx_scheduler_add_job(
    rbx_task_scheduler_t *sched,
    const char *name,
    int32_t priority,
    double interval,
    rbx_job_fn fn,
    void *ctx) {
    uint32_t i;
    int free_idx = -1;
    if (sched == NULL || name == NULL || name[0] == '\0' || fn == NULL) {
        return RBX_ERR_INVALID;
    }
    for (i = 0; i < RBX_SCHED_MAX_JOBS; ++i) {
        if (sched->jobs[i].active) {
            if (rbx_str_eq(sched->jobs[i].name, name)) {
                return RBX_ERR_STATE;
            }
        } else if (free_idx < 0) {
            free_idx = (int)i;
        }
    }
    if (free_idx < 0) {
        return RBX_ERR_FULL;
    }
    rbx_sched_job_t *j = &sched->jobs[free_idx];
    rbx_mem_zero(j, sizeof(*j));
    j->active = 1u;
    j->enabled = 1u;
    j->priority = priority;
    j->interval = (interval > 0.0) ? interval : 0.0;
    j->fn = fn;
    j->ctx = ctx;
    rbx_str_copy(j->name, sizeof(j->name), name);
    sched->job_count++;
    return RBX_OK;
}

RBX_EXPORT RBX_MSABI int rbx_scheduler_set_job_enabled(
    rbx_task_scheduler_t *sched, const char *name, uint8_t enabled) {
    uint32_t i;
    if (sched == NULL || name == NULL) {
        return RBX_ERR_INVALID;
    }
    for (i = 0; i < RBX_SCHED_MAX_JOBS; ++i) {
        if (sched->jobs[i].active && rbx_str_eq(sched->jobs[i].name, name)) {
            sched->jobs[i].enabled = enabled ? 1u : 0u;
            return RBX_OK;
        }
    }
    return RBX_ERR_NOT_FOUND;
}

RBX_EXPORT RBX_MSABI int rbx_scheduler_remove_job(
    rbx_task_scheduler_t *sched, const char *name) {
    uint32_t i;
    if (sched == NULL || name == NULL) {
        return RBX_ERR_INVALID;
    }
    for (i = 0; i < RBX_SCHED_MAX_JOBS; ++i) {
        if (sched->jobs[i].active && rbx_str_eq(sched->jobs[i].name, name)) {
            rbx_mem_zero(&sched->jobs[i], sizeof(rbx_sched_job_t));
            if (sched->job_count > 0u) {
                sched->job_count--;
            }
            return RBX_OK;
        }
    }
    return RBX_ERR_NOT_FOUND;
}

RBX_EXPORT RBX_MSABI uint32_t rbx_scheduler_step(
    rbx_task_scheduler_t *sched, double dt) {
    uint32_t order[RBX_SCHED_MAX_JOBS];
    uint32_t n = 0u;
    uint32_t i;
    uint32_t j;
    uint32_t ran = 0u;
    if (sched == NULL || dt < 0.0) {
        return 0u;
    }
    sched->frame_index++;
    sched->total_time += dt;

    for (i = 0; i < RBX_SCHED_MAX_JOBS; ++i) {
        if (sched->jobs[i].active && sched->jobs[i].enabled) {
            order[n++] = i;
        }
    }
    /* Insertion sort by descending priority. */
    for (i = 1u; i < n; ++i) {
        uint32_t key = order[i];
        int32_t key_prio = sched->jobs[key].priority;
        j = i;
        while (j > 0u && sched->jobs[order[j - 1u]].priority < key_prio) {
            order[j] = order[j - 1u];
            j--;
        }
        order[j] = key;
    }
    for (i = 0; i < n; ++i) {
        rbx_sched_job_t *job = &sched->jobs[order[i]];
        job->accum_dt += dt;
        if (job->interval <= 0.0 || job->accum_dt >= job->interval) {
            double run_dt = job->accum_dt;
            job->accum_dt = 0.0;
            job->last_dt = run_dt;
            job->run_count++;
            if (job->fn != NULL) {
                job->fn(job->ctx, run_dt);
            }
            ran++;
        }
    }
    return ran;
}
