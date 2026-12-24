/*
 * Reconstructed C11 source for RobloxStudioBeta.exe NetworkReplicator /
 * ClientReplicator / ServerReplicator bridge helpers.
 *
 * Original VAs (PE32 i386, ImageBase 0x00400000):
 *   rbx_replicator_send_data_stub : 0x013507f0 .. 0x013507f8 (8 bytes)
 *   rbx_replicator_destroy_inner  : 0x01350800 .. 0x0135081c (28 bytes)
 *
 * Related reflection & job VAs cataloged in client_bridge_types.h:
 *   NetworkClient         desc 0x05bc25c0 (reg 0x0134c4f8)
 *   NetworkServer         desc 0x05bc2808 (reg 0x0134cc28)
 *   NetworkReplicator     desc 0x05bc3110 (reg 0x0134cb48)
 *   ServerReplicator      desc 0x05bc3350 (reg 0x0134cd28)
 *   ClientReplicator      desc 0x05bc3590 (reg 0x0134c5f8)
 *   Replicator DataPing        0x013ab6a0
 *   DeserializePacketsJob      0x013ab450
 *   TeamCreateService     desc 0x05f66870 (reg 0x02e79088)
 *   Player::LoadCharacter      0x01fbbb10 (desc 0x05c60a70)
 *   Humanoid::EquipTool        0x0155e180
 */
#include "client_bridge_types.h"

extern RBX_THISCALL void rbx_replicator_inner_dtor(void *inner); /* 0x013eabb0 */
extern void rbx_operator_delete(void *ptr, uint32_t size);                    /* 0x02d355b0 */

/* VA 0x013507f0 .. 0x013507f8 (8 bytes) */
RBX_THISCALL uint32_t rbx_replicator_send_data_stub(
    rbx_replicator_holder_t *self, void *packet_ctx) {
    (void)self;
    (void)packet_ctx;
    return 1u;
}

/* VA 0x01350800 .. 0x0135081c (28 bytes) */
RBX_THISCALL void rbx_replicator_destroy_inner(
    rbx_replicator_holder_t *self) {
    void *inner = self->inner;
    if (inner != NULL) {
        rbx_replicator_inner_dtor(inner);
        rbx_operator_delete(inner, 0x30u);
    }
}
