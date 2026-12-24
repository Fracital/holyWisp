/*
 * Reconstructed C11 source for RobloxStudioBeta.exe RunService & play-session
 * state queries (PlaySolo / StartServer / StartPlayer / Run / Pause / Stop).
 *
 * Original VAs (PE32 i386, ImageBase 0x00400000):
 *   rbx_run_service_is_studio     : 0x007d6f70 .. 0x007d6f73 (3 bytes)
 *   rbx_run_service_run           : 0x00dd2930 .. 0x00dd2938 (8 bytes)
 *   rbx_run_service_pause         : 0x01042240 .. 0x01042248 (8 bytes)
 *   rbx_run_service_stop          : 0x00c4d800 .. 0x00c4d808 (8 bytes)
 *   rbx_run_service_is_running    : 0x019a2610 .. 0x019a2618 (8 bytes)
 *   rbx_run_service_is_client     : 0x019a25e0 .. 0x019a25ea (10 bytes)
 *   rbx_run_service_is_server     : 0x019a2620 .. 0x019a262a (10 bytes)
 *   rbx_run_service_is_run_mode   : 0x019a2550 .. 0x019a256e (30 bytes)
 *   rbx_datamodel_get_run_mode    : 0x011e3ea0 .. 0x011e3ea7 (7 bytes)
 *   rbx_datamodel_has_server_flag : 0x01abc8a0 .. 0x01abc8ab (11 bytes)
 *   rbx_instance_is_client        : 0x01f9b140 .. 0x01f9b1ab (107 bytes)
 *   rbx_instance_is_server        : 0x01f905a0 .. 0x01f9060d (109 bytes)
 */
#include "client_bridge_types.h"

/* External engine helpers. */
extern RBX_THISCALL void rbx_run_service_set_state(
    rbx_run_service_t *self, uint32_t new_state); /* 0x019a3680 */
extern RBX_THISCALL rbx_instance_t *rbx_instance_get_root(
    rbx_instance_t *self); /* 0x007d6af0 */
extern rbx_class_descriptor_t *rbx_get_datamodel_class_desc(void); /* 0x02158bc0 */
extern rbx_data_model_t *rbx_get_datamodel_for_instance(
    rbx_instance_t *inst); /* 0x01ac4a60 */
extern rbx_data_model_t *rbx_get_datamodel_from_service(
    rbx_run_service_t *self); /* 0x01ac4a10 */

/* VA 0x007d6f70 .. 0x007d6f73 (3 bytes) */
RBX_THISCALL uint8_t rbx_run_service_is_studio(rbx_run_service_t *self) {
    (void)self;
    return 1u;
}

/* VA 0x00dd2930 .. 0x00dd2938 (8 bytes) */
RBX_THISCALL void rbx_run_service_run(rbx_run_service_t *self) {
    rbx_run_service_set_state(self, RBX_RUN_STATE_RUNNING);
}

/* VA 0x01042240 .. 0x01042248 (8 bytes) */
RBX_THISCALL void rbx_run_service_pause(rbx_run_service_t *self) {
    rbx_run_service_set_state(self, RBX_RUN_STATE_PAUSED);
}

/* VA 0x00c4d800 .. 0x00c4d808 (8 bytes) */
RBX_THISCALL void rbx_run_service_stop(rbx_run_service_t *self) {
    rbx_run_service_set_state(self, RBX_RUN_STATE_STOPPED);
}

/* VA 0x019a2610 .. 0x019a2618 (8 bytes) */
RBX_THISCALL uint8_t rbx_run_service_is_running(rbx_run_service_t *self) {
    return (self->run_state == RBX_RUN_STATE_RUNNING) ? 1u : 0u;
}

/* VA 0x011e3ea0 .. 0x011e3ea7 (7 bytes) */
RBX_THISCALL uint32_t rbx_datamodel_get_run_mode(rbx_data_model_t *dm) {
    return dm->run_mode;
}

/* VA 0x01abc8a0 .. 0x01abc8ab (11 bytes) */
RBX_THISCALL uint8_t rbx_datamodel_has_server_flag(rbx_data_model_t *dm) {
    return (dm->server_flag != 0u) ? 1u : 0u;
}

/* VA 0x01f9b140 .. 0x01f9b1ab (107 bytes) */
uint8_t rbx_instance_is_client(rbx_instance_t *inst) {
    if (inst == NULL) {
        return 0u;
    }
    rbx_instance_t *parent = inst->parent;
    rbx_instance_t *root;
    if (parent != NULL) {
        rbx_instance_t *grandparent = parent->parent;
        root = (grandparent != NULL) ? rbx_instance_get_root(grandparent) : parent;
    } else {
        root = inst;
    }
    if (root == NULL) {
        return 0u;
    }
    rbx_class_descriptor_t *inst_desc = root->class_desc;
    rbx_class_descriptor_t *dm_desc = rbx_get_datamodel_class_desc();
    uint32_t delta = (uint32_t)inst_desc->class_id - (uint32_t)dm_desc->class_id;
    if (delta > (uint32_t)dm_desc->class_id_range) {
        return 0u;
    }
    rbx_data_model_t *dm = rbx_get_datamodel_for_instance(inst);
    if (dm != NULL && dm->is_client_flag != 0u) {
        return 0u;
    }
    return 1u;
}

/* VA 0x01f905a0 .. 0x01f9060d (109 bytes) */
uint8_t rbx_instance_is_server(rbx_instance_t *inst) {
    if (inst == NULL) {
        return 0u;
    }
    rbx_instance_t *parent = inst->parent;
    rbx_instance_t *root;
    if (parent != NULL) {
        rbx_instance_t *grandparent = parent->parent;
        root = (grandparent != NULL) ? rbx_instance_get_root(grandparent) : parent;
    } else {
        root = inst;
    }
    if (root == NULL) {
        return 0u;
    }
    rbx_class_descriptor_t *inst_desc = root->class_desc;
    rbx_class_descriptor_t *dm_desc = rbx_get_datamodel_class_desc();
    uint32_t delta = (uint32_t)inst_desc->class_id - (uint32_t)dm_desc->class_id;
    if (delta > (uint32_t)dm_desc->class_id_range) {
        return 0u;
    }
    rbx_data_model_t *dm = rbx_get_datamodel_for_instance(inst);
    if (dm != NULL && rbx_datamodel_has_server_flag(dm) != 0u) {
        return 0u;
    }
    return 1u;
}

/* VA 0x019a25e0 .. 0x019a25ea (10 bytes) */
RBX_THISCALL uint8_t rbx_run_service_is_client(rbx_run_service_t *self) {
    return rbx_instance_is_client((rbx_instance_t *)self);
}

/* VA 0x019a2620 .. 0x019a262a (10 bytes) */
RBX_THISCALL uint8_t rbx_run_service_is_server(rbx_run_service_t *self) {
    return rbx_instance_is_server((rbx_instance_t *)self);
}

/* VA 0x019a2550 .. 0x019a256e (30 bytes) */
RBX_THISCALL uint8_t rbx_run_service_is_run_mode(rbx_run_service_t *self) {
    rbx_data_model_t *dm = rbx_get_datamodel_from_service(self);
    if (dm != NULL) {
        return (rbx_datamodel_get_run_mode(dm) == RBX_DM_MODE_RUN) ? 1u : 0u;
    }
    return 0u;
}
