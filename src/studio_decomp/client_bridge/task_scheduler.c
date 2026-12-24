/*
 * Reconstructed C11 source for RobloxStudioBeta.exe TaskScheduler / RunService
 * state transition and signal dispatch (Heartbeat / Stepped / RenderStepped).
 *
 * Original VAs (PE32 i386, ImageBase 0x00400000):
 *   rbx_run_service_set_state : 0x019a3680 .. 0x019a380c (396 bytes)
 *
 * Signal offsets on RunService:
 *   state_sig          +0x10c
 *   stepped_sig        +0x110 (reg 0x00617526)
 *   heartbeat_sig      +0x114 (reg 0x0061735c)
 *   render_stepped_sig +0x118 (returned at 0x019a009f)
 */
#include "client_bridge_types.h"

extern uint32_t g_state_change_task_vftable; /* 0x04a6bcd0 */
extern uint32_t g_run_state_queue_key;       /* 0x05ecaf70 */

extern uint8_t rbx_run_service_is_locked(rbx_run_service_t *self);            /* 0x01fa00a0 */
extern RBX_THISCALL void rbx_run_service_init_heartbeat_job(
    rbx_run_service_t *self);                                                 /* 0x019a3ae0 */
extern void *rbx_tls_get_queue(uint32_t *key);                                /* 0x02d58870 */
extern uint32_t rbx_get_current_context(void);                                /* 0x02d3cf20 */
extern void *rbx_operator_new(uint32_t size);                                 /* 0x02d35500 */
extern RBX_THISCALL void rbx_queue_post_task(
    void *queue, rbx_state_change_task_t **task_slot);                        /* 0x007a2220 */
extern void rbx_signal_fire_state_pair(uint32_t ctx, const rbx_state_pair_t *pair); /* 0x008523c0 */
extern RBX_THISCALL void rbx_state_signal_commit(
    rbx_state_signal_t *sig);                                                 /* 0x02d3c650 */

/* VA 0x019a3680 .. 0x019a380c (396 bytes) */
RBX_THISCALL void rbx_run_service_set_state(
    rbx_run_service_t *self, uint32_t new_state) {
    if (rbx_run_service_is_locked(self) != 0u) {
        return;
    }

    if (new_state == RBX_RUN_STATE_RUNNING) {
        uint32_t cur = self->run_state;
        if (cur != RBX_RUN_STATE_STOPPED && cur != RBX_RUN_STATE_PAUSED) {
            return;
        }
        if (self->heartbeat_owner == 0u) {
            rbx_run_service_init_heartbeat_job(self);
        }
    } else if (new_state == RBX_RUN_STATE_PAUSED) {
        if (self->run_state != RBX_RUN_STATE_RUNNING) {
            return;
        }
    } else if (new_state == RBX_RUN_STATE_STOPPED) {
        self->physics_time = 0.0;
        self->elapsed_time_a = 0.0;
        self->elapsed_time_b = 0.0;
    }

    uint32_t old_state = self->run_state;
    if (old_state == new_state) {
        return;
    }
    self->run_state = new_state;

    rbx_state_signal_t *sig = self->state_sig;
    if (sig == NULL || sig->listeners == 0u) {
        return;
    }

    void *queue = rbx_tls_get_queue(&g_run_state_queue_key);
    uint32_t ctx = rbx_get_current_context();
    if (queue != NULL) {
        rbx_state_signal_t *sig_ref = self->state_sig;
        if (sig_ref != NULL) {
            __atomic_fetch_add(&sig_ref->ref_count, 1, __ATOMIC_SEQ_CST);
        }
        rbx_state_change_task_t *task =
            (rbx_state_change_task_t *)rbx_operator_new(sizeof(rbx_state_change_task_t));
        task->vftable = (uint32_t)(uintptr_t)&g_state_change_task_vftable;
        task->signal = sig_ref;
        task->context = ctx;
        task->old_state = old_state;
        task->new_state = new_state;
        rbx_state_change_task_t *storage = task;
        rbx_queue_post_task(queue, &storage);
    } else {
        rbx_state_pair_t pair;
        pair.old_state = old_state;
        pair.new_state = new_state;
        rbx_signal_fire_state_pair(ctx, &pair);
        rbx_state_signal_commit(self->state_sig);
    }
}
