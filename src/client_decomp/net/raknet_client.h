/*
 * raknet_client.h: Reconstructed C11 RakNet / WebTransport session state,
 * packet framing, and desktop-vs-WASM transport branch selection.
 *
 * Grounded in strings from RobloxPlayerBeta.exe (PE32+ x86-64):
 *   RakNet, RakNetAndRbxTransportRouting, RakNetBandwidth,
 *   WebTransport, WebTransportDraft07Settings, WebTransportReceiveCreditFix,
 *   WebTransportQuicCloseReason, WebTransportDatagramDroppedCounter.
 * Reference layout: ~/src/kiemfp-Roblox/Network/raknet/.
 */
#ifndef CLIENT_DECOMP_RAKNET_CLIENT_H
#define CLIENT_DECOMP_RAKNET_CLIENT_H

#include "../client_abi.h"

#define RBX_NET_MAX_PAYLOAD 1200
#define RBX_NET_HEADER_SIZE 16

typedef enum rbx_net_transport {
    RBX_TRANSPORT_RAKNET = 0,
    RBX_TRANSPORT_WEBTRANSPORT = 1
} rbx_net_transport_t;

typedef enum rbx_net_state {
    RBX_NET_DISCONNECTED = 0,
    RBX_NET_HANDSHAKING = 1,
    RBX_NET_CONNECTED = 2,
    RBX_NET_CLOSING = 3
} rbx_net_state_t;

typedef enum rbx_net_reliability {
    RBX_NET_UNRELIABLE = 0,
    RBX_NET_UNRELIABLE_SEQUENCED = 1,
    RBX_NET_RELIABLE = 2,
    RBX_NET_RELIABLE_ORDERED = 3
} rbx_net_reliability_t;

typedef struct rbx_net_packet_header {
    uint8_t packet_id;
    uint8_t reliability;
    uint16_t flags;
    uint32_t seq;
    uint32_t ack_seq;
    uint16_t payload_len;
    uint16_t checksum;
} rbx_net_packet_header_t;

typedef struct rbx_raknet_client {
    rbx_net_transport_t transport;
    rbx_net_state_t state;
    uint32_t remote_ip_v4;
    uint16_t remote_port;
    uint32_t next_tx_seq;
    uint32_t last_rx_seq;
    uint32_t rtt_ms;
    uint32_t packets_sent;
    uint32_t packets_received;
    uint32_t bytes_sent;
    uint32_t bytes_received;
    uint32_t wt_receive_credit;
    uint32_t wt_datagrams_dropped;
    uint32_t quic_close_reason;
    uint8_t raknet_routing_enabled;
    uint8_t wt_receive_credit_fix;
} rbx_raknet_client_t;

RBX_EXPORT RBX_MSABI void rbx_net_init(rbx_raknet_client_t *client);
RBX_EXPORT RBX_MSABI rbx_net_transport_t rbx_net_default_transport(void);
RBX_EXPORT RBX_MSABI int rbx_net_select_transport(
    rbx_raknet_client_t *client, rbx_net_transport_t transport);
RBX_EXPORT RBX_MSABI int rbx_net_connect(
    rbx_raknet_client_t *client, uint32_t ipv4, uint16_t port);
RBX_EXPORT RBX_MSABI int rbx_net_complete_handshake(
    rbx_raknet_client_t *client, uint32_t rtt_ms);
RBX_EXPORT RBX_MSABI int rbx_net_disconnect(
    rbx_raknet_client_t *client, uint32_t close_reason);

RBX_EXPORT RBX_MSABI int rbx_net_encode_packet(
    rbx_raknet_client_t *client,
    uint8_t packet_id,
    rbx_net_reliability_t reliability,
    const uint8_t *payload,
    uint16_t payload_len,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len);

RBX_EXPORT RBX_MSABI int rbx_net_decode_packet(
    rbx_raknet_client_t *client,
    const uint8_t *buf,
    size_t len,
    rbx_net_packet_header_t *out_hdr,
    const uint8_t **out_payload);

RBX_EXPORT RBX_MSABI void rbx_net_wt_grant_credit(
    rbx_raknet_client_t *client, uint32_t delta_bytes);
RBX_EXPORT RBX_MSABI int rbx_net_wt_consume_credit(
    rbx_raknet_client_t *client, uint32_t bytes);

#endif /* CLIENT_DECOMP_RAKNET_CLIENT_H */
