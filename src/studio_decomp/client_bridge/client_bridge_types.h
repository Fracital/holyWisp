/*
 * Reconstructed C11 data layouts for RobloxStudioBeta.exe
 * Game Client & Replication Bridge.
 * Source binary: PE32 i386, ImageBase 0x00400000.
 * All struct offsets use fixed-width 32-bit types to match the Win32 ABI.
 */
#ifndef STUDIO_DECOMP_CLIENT_BRIDGE_TYPES_H
#define STUDIO_DECOMP_CLIENT_BRIDGE_TYPES_H

#include <stddef.h>
#include <stdint.h>

#include "../studio_abi.h"

/* RunService::run_state values observed in RunService::setState (0x019a3680). */
typedef enum rbx_run_state {
    RBX_RUN_STATE_STOPPED = 0,
    RBX_RUN_STATE_RUNNING = 1,
    RBX_RUN_STATE_PAUSED = 2
} rbx_run_state_t;

/* DataModel::run_mode values observed in RunService::IsRunMode (0x019a2550). */
typedef enum rbx_dm_run_mode {
    RBX_DM_MODE_EDIT = 0,
    RBX_DM_MODE_PLAY = 1,
    RBX_DM_MODE_RUN = 2
} rbx_dm_run_mode_t;

/* Standard RakNet / Roblox packet IDs relevant to NetworkReplicator. */
typedef enum rbx_raknet_packet_id {
    RBX_PKT_DISCONNECTION_NOTIFICATION = 0x15,
    RBX_PKT_CONNECTION_LOST = 0x16,
    RBX_PKT_NEW_INCOMING_CONNECTION = 0x13,
    RBX_PKT_CONNECTION_REQUEST_ACCEPTED = 0x10,
    RBX_PKT_DATA = 0x83,
    RBX_PKT_PHYSICS = 0x85,
    RBX_PKT_TOUCHES = 0x86,
    RBX_PKT_REMOVE_ALL = 0x87,
    RBX_PKT_SET_GLOBALS = 0x90,
    RBX_PKT_TEACH_DESCRIPTOR_DICTIONARIES = 0x91,
    RBX_PKT_CLUSTER = 0x93,
    RBX_PKT_STATS = 0x97
} rbx_raknet_packet_id_t;

/* ID_DATA (0x83) replication subpacket identifiers. */
typedef enum rbx_data_subpacket_id {
    RBX_DATA_NEW_INSTANCE = 0x02,
    RBX_DATA_PROPERTY_CHANGE = 0x03,
    RBX_DATA_EVENT_INVOCATION = 0x07,
    RBX_DATA_PING = 0x08,
    RBX_DATA_PING_BACK = 0x09,
    RBX_DATA_DELETE_INSTANCE = 0x01,
    RBX_DATA_TOUCH_EVENT = 0x04
} rbx_data_subpacket_id_t;

/* Reflection descriptor and hook VAs discovered in RobloxStudioBeta.exe. */
#define RBX_DESC_NETWORK_CLIENT_VA     0x05bc25c0u /* reg at 0x0134c4f8, str 0x0479c36c */
#define RBX_DESC_NETWORK_SERVER_VA     0x05bc2808u /* reg at 0x0134cc28, str 0x0479c390 */
#define RBX_DESC_NETWORK_REPLICATOR_VA 0x05bc3110u /* reg at 0x0134cb48, str 0x0479c3bc */
#define RBX_DESC_SERVER_REPLICATOR_VA  0x05bc3350u /* reg at 0x0134cd28, str 0x0479c3d0 */
#define RBX_DESC_CLIENT_REPLICATOR_VA  0x05bc3590u /* reg at 0x0134c5f8, str 0x0479c3e4 */
#define RBX_DESC_TEAM_CREATE_VA        0x05f66870u /* reg at 0x02e79088, str 0x04d9751c */
#define RBX_DESC_LOAD_CHARACTER_VA     0x05c60a70u /* reg at 0x006d17b7, fn  0x01fbbb10 */
#define RBX_FN_HUMANOID_EQUIP_TOOL_VA  0x0155e180u /* reg at 0x005be470, str 0x04a13ae4 */
#define RBX_FN_REPLICATOR_DATA_PING_VA 0x013ab6a0u
#define RBX_FN_DESERIALIZE_PKTS_JOB_VA 0x013ab450u

/* Studio PlaySolo / StartServer / StartPlayer anchor sites. */
#define RBX_SITE_PLAY_SOLO_CMD_VA      0x00c3cb22u /* str 0x03f3e2c0 "PlaySolo" */
#define RBX_SITE_START_SERVER_TEST_VA  0x00c4aea8u /* str 0x03f3e36c "StartServerTestService" */
#define RBX_SITE_START_PLAYER_VA       0x00ee721bu /* str 0x03f76550 "StartPlayer" */
#define RBX_SITE_START_SERVER_VA       0x00ee7258u /* str 0x03f76544 "StartServer" */

/* ClassDescriptor RTTI fields used by IsClient / IsServer (0x01f9b140, 0x01f905a0). */
typedef struct rbx_class_descriptor {
    uint8_t pad_000[0x200];
    uint16_t class_id;       /* +0x200 */
    uint16_t class_id_range; /* +0x202 */
} rbx_class_descriptor_t;
_Static_assert(offsetof(rbx_class_descriptor_t, class_id) == 0x200,
               "ClassDescriptor::class_id at +0x200");
_Static_assert(offsetof(rbx_class_descriptor_t, class_id_range) == 0x202,
               "ClassDescriptor::class_id_range at +0x202");

/* Instance prefix observed in 0x01f9b140 / 0x01f905a0. */
typedef struct rbx_instance {
    uint8_t pad_00[0x0c];
    rbx_class_descriptor_t *class_desc; /* +0x0c */
    uint8_t pad_10[0x28];
    struct rbx_instance *parent;        /* +0x38 */
} rbx_instance_t;
_Static_assert(offsetof(rbx_instance_t, class_desc) == 0x0c,
               "Instance::class_desc at +0x0c");
_Static_assert(offsetof(rbx_instance_t, parent) == 0x38,
               "Instance::parent at +0x38");

/* DataModel partial layout from 0x011e3ea0, 0x01abc8a0, 0x01f9b140, 0x019a3b73. */
typedef struct rbx_data_model {
    uint8_t pad_000[0x148];
    uint32_t run_mode;    /* +0x148 (read at 0x011e3ea0; 2 == RunMode) */
    uint8_t pad_14c[0x6c];
    uint32_t task_sched;  /* +0x1b8 (read at 0x019a3b73) */
    uint8_t pad_1bc[0x2e8];
    uint8_t is_client_flag; /* +0x4a4 (checked at 0x01f9b198) */
    uint8_t pad_4a5[0x6b];
    uint32_t server_flag;   /* +0x510 (checked at 0x01abc8a0) */
} rbx_data_model_t;
_Static_assert(offsetof(rbx_data_model_t, run_mode) == 0x148,
               "DataModel::run_mode at +0x148");
_Static_assert(offsetof(rbx_data_model_t, task_sched) == 0x1b8,
               "DataModel::task_sched at +0x1b8");
_Static_assert(offsetof(rbx_data_model_t, is_client_flag) == 0x4a4,
               "DataModel::is_client_flag at +0x4a4");
_Static_assert(offsetof(rbx_data_model_t, server_flag) == 0x510,
               "DataModel::server_flag at +0x510");

/* RunService signal slot placeholder (opaque 4-byte handle). */
typedef struct rbx_signal_slot {
    uint32_t head;
} rbx_signal_slot_t;

/* Signal control block observed at RunService+0x10c in 0x019a370d..0x019a37f4. */
typedef struct rbx_state_signal {
    int32_t ref_count; /* +0x00 */
    uint32_t pad_04;
    uint32_t listeners; /* +0x08 (checked for non-zero at 0x019a3721) */
} rbx_state_signal_t;
_Static_assert(offsetof(rbx_state_signal_t, listeners) == 0x08,
               "StateSignal::listeners at +0x08");

/* Task node allocated by RunService::setState (0x14 bytes at 0x019a3778). */
typedef struct rbx_state_change_task {
    uint32_t vftable;            /* +0x00 (0x04a6bcd0) */
    rbx_state_signal_t *signal;  /* +0x04 */
    uint32_t context;            /* +0x08 */
    uint32_t old_state;          /* +0x0c */
    uint32_t new_state;          /* +0x10 */
} rbx_state_change_task_t;
_Static_assert(sizeof(rbx_state_change_task_t) == 0x14,
               "StateChangeTask must be 20 bytes");

/* RunService layout from 0x019a2610, 0x019a3680, 0x019a3b53, 0x0061735c..0x019a009f. */
typedef struct rbx_run_service {
    uint8_t pad_000[0x68];
    uint32_t heartbeat_owner;        /* +0x68 (checked at 0x019a36c9) */
    uint8_t pad_06c[0x0c];
    uint32_t run_state;              /* +0x78 (0=stopped, 1=running, 2=paused) */
    uint32_t pad_07c;
    double elapsed_time_a;           /* +0x80 (cleared at 0x019a36f8) */
    double elapsed_time_b;           /* +0x88 (cleared at 0x019a36f8) */
    double physics_time;             /* +0x90 (cleared at 0x019a36f0) */
    uint8_t pad_098[0x38];
    void *heartbeat_job;             /* +0xd0 (stored at 0x019a3b53) */
    uint8_t pad_0d4[0x38];
    rbx_state_signal_t *state_sig;   /* +0x10c (read at 0x019a370d) */
    rbx_signal_slot_t stepped_sig;   /* +0x110 (reg at 0x00617526) */
    rbx_signal_slot_t heartbeat_sig; /* +0x114 (reg at 0x0061735c) */
    rbx_signal_slot_t render_stepped_sig; /* +0x118 (returned at 0x019a009f) */
} rbx_run_service_t;
_Static_assert(offsetof(rbx_run_service_t, heartbeat_owner) == 0x68,
               "RunService::heartbeat_owner at +0x68");
_Static_assert(offsetof(rbx_run_service_t, run_state) == 0x78,
               "RunService::run_state at +0x78");
_Static_assert(offsetof(rbx_run_service_t, elapsed_time_a) == 0x80,
               "RunService::elapsed_time_a at +0x80");
_Static_assert(offsetof(rbx_run_service_t, physics_time) == 0x90,
               "RunService::physics_time at +0x90");
_Static_assert(offsetof(rbx_run_service_t, heartbeat_job) == 0xd0,
               "RunService::heartbeat_job at +0xd0");
_Static_assert(offsetof(rbx_run_service_t, state_sig) == 0x10c,
               "RunService::state_sig at +0x10c");
_Static_assert(offsetof(rbx_run_service_t, stepped_sig) == 0x110,
               "RunService::stepped_sig at +0x110");
_Static_assert(offsetof(rbx_run_service_t, heartbeat_sig) == 0x114,
               "RunService::heartbeat_sig at +0x114");
_Static_assert(offsetof(rbx_run_service_t, render_stepped_sig) == 0x118,
               "RunService::render_stepped_sig at +0x118");

/* Replicator wrapper prefix observed in 0x01350800. */
typedef struct rbx_replicator_holder {
    uint8_t pad_00[0x0c];
    void *inner; /* +0x0c, 0x30-byte inner state freed at 0x0135080f */
} rbx_replicator_holder_t;
_Static_assert(offsetof(rbx_replicator_holder_t, inner) == 0x0c,
               "ReplicatorHolder::inner at +0x0c");

/* State change event pair passed to 0x008523c0 when no queue is active. */
typedef struct rbx_state_pair {
    uint32_t old_state;
    uint32_t new_state;
} rbx_state_pair_t;
_Static_assert(sizeof(rbx_state_pair_t) == 0x08, "StatePair must be 8 bytes");

#endif /* STUDIO_DECOMP_CLIENT_BRIDGE_TYPES_H */
