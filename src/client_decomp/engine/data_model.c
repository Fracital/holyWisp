/*
 * data_model.c: Pure C11 DataModel service table and FFlag/DFFlag registry.
 * Pre-populates real flag names observed in RobloxPlayerBeta.exe.
 */
#include "data_model.h"

static rbx_flag_entry_t *rbx_dm_find_flag(
    const rbx_data_model_t *dm, const char *name) {
    uint32_t i;
    if (dm == NULL || name == NULL) {
        return NULL;
    }
    for (i = 0; i < RBX_DM_MAX_FLAGS; ++i) {
        if (dm->flags[i].active && rbx_str_eq(dm->flags[i].name, name)) {
            return (rbx_flag_entry_t *)&dm->flags[i];
        }
    }
    return NULL;
}

RBX_EXPORT RBX_MSABI void rbx_dm_init(
    rbx_data_model_t *dm, uint64_t place_id, uint64_t game_id) {
    if (dm == NULL) {
        return;
    }
    rbx_mem_zero(dm, sizeof(*dm));
    dm->place_id = place_id;
    dm->game_id = game_id;
    dm->loaded = 1u;

    /* Default flags grounded in RobloxPlayerBeta.exe binary strings. */
    rbx_dm_register_flag(dm, RBX_FLAG_FFLAG, "VoiceChatAvailable", 1, NULL);
    rbx_dm_register_flag(dm, RBX_FLAG_DFINT, "VoiceChatAutoReconnectAttempts", 5, NULL);
    rbx_dm_register_flag(dm, RBX_FLAG_DFINT, "VoiceChatAutoReconnectBackoffMs", 1000, NULL);
    rbx_dm_register_flag(dm, RBX_FLAG_DFINT, "VoiceChatCallingQueueSize", 32, NULL);
    rbx_dm_register_flag(dm, RBX_FLAG_DFFLAG, "VoiceChatBypassTurnAuth", 0, NULL);
    rbx_dm_register_flag(dm, RBX_FLAG_FINT, "AudioEmitterPannerMaxDistance", 80, NULL);
    rbx_dm_register_flag(dm, RBX_FLAG_DFFLAG, "AudioDeviceInputAddedApiEnabled", 1, NULL);
    rbx_dm_register_flag(dm, RBX_FLAG_DFFLAG, "RakNetAndRbxTransportRouting", 1, NULL);
    rbx_dm_register_flag(dm, RBX_FLAG_DFFLAG, "WebTransportReceiveCreditFix", 1, NULL);
    rbx_dm_register_flag(dm, RBX_FLAG_FFLAG, "OpusDecodeStereoByDefault", 0, NULL);
    rbx_dm_register_flag(dm, RBX_FLAG_FSTRING, "VoiceChatApiVersion", 0, "v1");
}

RBX_EXPORT RBX_MSABI int rbx_dm_register_flag(
    rbx_data_model_t *dm,
    rbx_flag_kind_t kind,
    const char *name,
    int32_t int_val,
    const char *str_val) {
    rbx_flag_entry_t *e;
    uint32_t i;
    if (dm == NULL || name == NULL || name[0] == '\0') {
        return RBX_ERR_INVALID;
    }
    e = rbx_dm_find_flag(dm, name);
    if (e != NULL) {
        e->kind = kind;
        e->int_val = int_val;
        rbx_str_copy(e->str_val, sizeof(e->str_val), str_val);
        return RBX_OK;
    }
    for (i = 0; i < RBX_DM_MAX_FLAGS; ++i) {
        if (!dm->flags[i].active) {
            e = &dm->flags[i];
            rbx_mem_zero(e, sizeof(*e));
            e->active = 1u;
            e->kind = kind;
            e->int_val = int_val;
            rbx_str_copy(e->name, sizeof(e->name), name);
            rbx_str_copy(e->str_val, sizeof(e->str_val), str_val);
            return RBX_OK;
        }
    }
    return RBX_ERR_FULL;
}

RBX_EXPORT RBX_MSABI int rbx_dm_set_flag_bool(
    rbx_data_model_t *dm, const char *name, int value) {
    rbx_flag_entry_t *e = rbx_dm_find_flag(dm, name);
    if (e == NULL) {
        return RBX_ERR_NOT_FOUND;
    }
    e->int_val = value ? 1 : 0;
    return RBX_OK;
}

RBX_EXPORT RBX_MSABI int rbx_dm_get_flag_bool(
    const rbx_data_model_t *dm, const char *name, int default_val) {
    rbx_flag_entry_t *e = rbx_dm_find_flag(dm, name);
    if (e == NULL) {
        return default_val ? 1 : 0;
    }
    return e->int_val != 0 ? 1 : 0;
}

RBX_EXPORT RBX_MSABI int rbx_dm_set_flag_int(
    rbx_data_model_t *dm, const char *name, int32_t value) {
    rbx_flag_entry_t *e = rbx_dm_find_flag(dm, name);
    if (e == NULL) {
        return RBX_ERR_NOT_FOUND;
    }
    e->int_val = value;
    return RBX_OK;
}

RBX_EXPORT RBX_MSABI int32_t rbx_dm_get_flag_int(
    const rbx_data_model_t *dm, const char *name, int32_t default_val) {
    rbx_flag_entry_t *e = rbx_dm_find_flag(dm, name);
    if (e == NULL) {
        return default_val;
    }
    return e->int_val;
}

RBX_EXPORT RBX_MSABI const char *rbx_dm_get_flag_string(
    const rbx_data_model_t *dm, const char *name, const char *default_val) {
    rbx_flag_entry_t *e = rbx_dm_find_flag(dm, name);
    if (e == NULL) {
        return default_val;
    }
    return e->str_val;
}

RBX_EXPORT RBX_MSABI int rbx_dm_register_service(
    rbx_data_model_t *dm, const char *name, void *instance_ptr) {
    uint32_t i;
    int free_idx = -1;
    if (dm == NULL || name == NULL || name[0] == '\0') {
        return RBX_ERR_INVALID;
    }
    for (i = 0; i < RBX_DM_MAX_SERVICES; ++i) {
        if (dm->services[i].active) {
            if (rbx_str_eq(dm->services[i].name, name)) {
                dm->services[i].instance_ptr = instance_ptr;
                return RBX_OK;
            }
        } else if (free_idx < 0) {
            free_idx = (int)i;
        }
    }
    if (free_idx < 0) {
        return RBX_ERR_FULL;
    }
    dm->services[free_idx].active = 1u;
    rbx_str_copy(dm->services[free_idx].name, RBX_DM_NAME_MAX, name);
    dm->services[free_idx].instance_ptr = instance_ptr;
    return RBX_OK;
}

RBX_EXPORT RBX_MSABI void *rbx_dm_get_service(
    const rbx_data_model_t *dm, const char *name) {
    uint32_t i;
    if (dm == NULL || name == NULL) {
        return NULL;
    }
    for (i = 0; i < RBX_DM_MAX_SERVICES; ++i) {
        if (dm->services[i].active && rbx_str_eq(dm->services[i].name, name)) {
            return dm->services[i].instance_ptr;
        }
    }
    return NULL;
}
