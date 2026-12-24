/*
 * data_model.h: Reconstructed C11 DataModel service table and
 * FFlag / DFFlag / FInt / DFInt / FString registry.
 *
 * Grounded in RobloxPlayerBeta.exe flag strings and
 * ~/src/kiemfp-Roblox/App/v8datamodel/{DataModel.cpp,FastLogSettings.cpp}.
 */
#ifndef CLIENT_DECOMP_DATA_MODEL_H
#define CLIENT_DECOMP_DATA_MODEL_H

#include "../client_abi.h"

#define RBX_DM_MAX_FLAGS    64
#define RBX_DM_MAX_SERVICES 32
#define RBX_DM_NAME_MAX     64
#define RBX_DM_STR_MAX      64

typedef enum rbx_flag_kind {
    RBX_FLAG_FFLAG = 0,
    RBX_FLAG_DFFLAG = 1,
    RBX_FLAG_FINT = 2,
    RBX_FLAG_DFINT = 3,
    RBX_FLAG_FSTRING = 4
} rbx_flag_kind_t;

typedef struct rbx_flag_entry {
    uint8_t active;
    rbx_flag_kind_t kind;
    char name[RBX_DM_NAME_MAX];
    int32_t int_val;
    char str_val[RBX_DM_STR_MAX];
} rbx_flag_entry_t;

typedef struct rbx_service_entry {
    uint8_t active;
    char name[RBX_DM_NAME_MAX];
    void *instance_ptr;
} rbx_service_entry_t;

typedef struct rbx_data_model {
    uint64_t place_id;
    uint64_t game_id;
    uint64_t tick_count;
    double workspace_time;
    uint8_t loaded;
    rbx_flag_entry_t flags[RBX_DM_MAX_FLAGS];
    rbx_service_entry_t services[RBX_DM_MAX_SERVICES];
} rbx_data_model_t;

RBX_EXPORT RBX_MSABI void rbx_dm_init(
    rbx_data_model_t *dm, uint64_t place_id, uint64_t game_id);

RBX_EXPORT RBX_MSABI int rbx_dm_register_flag(
    rbx_data_model_t *dm,
    rbx_flag_kind_t kind,
    const char *name,
    int32_t int_val,
    const char *str_val);
RBX_EXPORT RBX_MSABI int rbx_dm_set_flag_bool(
    rbx_data_model_t *dm, const char *name, int value);
RBX_EXPORT RBX_MSABI int rbx_dm_get_flag_bool(
    const rbx_data_model_t *dm, const char *name, int default_val);
RBX_EXPORT RBX_MSABI int rbx_dm_set_flag_int(
    rbx_data_model_t *dm, const char *name, int32_t value);
RBX_EXPORT RBX_MSABI int32_t rbx_dm_get_flag_int(
    const rbx_data_model_t *dm, const char *name, int32_t default_val);
RBX_EXPORT RBX_MSABI const char *rbx_dm_get_flag_string(
    const rbx_data_model_t *dm, const char *name, const char *default_val);

RBX_EXPORT RBX_MSABI int rbx_dm_register_service(
    rbx_data_model_t *dm, const char *name, void *instance_ptr);
RBX_EXPORT RBX_MSABI void *rbx_dm_get_service(
    const rbx_data_model_t *dm, const char *name);

#endif /* CLIENT_DECOMP_DATA_MODEL_H */
