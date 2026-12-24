/*
 * raknet_client.c: Pure C11 RakNet / WebTransport session state machine,
 * packet framing, and desktop-vs-WASM transport branch selection.
 */
#include "raknet_client.h"

static uint16_t rbx_net_checksum16(const uint8_t *data, size_t len) {
    uint32_t sum = 0u;
    size_t i;
    for (i = 0; i < len; ++i) {
        sum = (sum << 1) ^ (sum >> 15) ^ (uint32_t)data[i];
        sum &= 0xFFFFu;
    }
    return (uint16_t)sum;
}

static void rbx_write_u16_le(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void rbx_write_u32_le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint16_t rbx_read_u16_le(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rbx_read_u32_le(const uint8_t *p) {
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

RBX_EXPORT RBX_MSABI rbx_net_transport_t rbx_net_default_transport(void) {
#if RBX_TARGET_WASM
    return RBX_TRANSPORT_WEBTRANSPORT;
#else
    return RBX_TRANSPORT_RAKNET;
#endif
}

RBX_EXPORT RBX_MSABI void rbx_net_init(rbx_raknet_client_t *client) {
    if (client == NULL) {
        return;
    }
    rbx_mem_zero(client, sizeof(*client));
    client->transport = rbx_net_default_transport();
    client->state = RBX_NET_DISCONNECTED;
    client->next_tx_seq = 1u;
    client->wt_receive_credit = 65536u;
    client->raknet_routing_enabled = 1u;
    client->wt_receive_credit_fix = 1u;
}

RBX_EXPORT RBX_MSABI int rbx_net_select_transport(
    rbx_raknet_client_t *client, rbx_net_transport_t transport) {
    if (client == NULL) {
        return RBX_ERR_INVALID;
    }
    if (client->state != RBX_NET_DISCONNECTED) {
        return RBX_ERR_STATE;
    }
    if (transport != RBX_TRANSPORT_RAKNET &&
        transport != RBX_TRANSPORT_WEBTRANSPORT) {
        return RBX_ERR_INVALID;
    }
    client->transport = transport;
    return RBX_OK;
}

RBX_EXPORT RBX_MSABI int rbx_net_connect(
    rbx_raknet_client_t *client, uint32_t ipv4, uint16_t port) {
    if (client == NULL || port == 0u) {
        return RBX_ERR_INVALID;
    }
    if (client->state != RBX_NET_DISCONNECTED) {
        return RBX_ERR_STATE;
    }
    client->remote_ip_v4 = ipv4;
    client->remote_port = port;
    client->state = RBX_NET_HANDSHAKING;
    return RBX_OK;
}

RBX_EXPORT RBX_MSABI int rbx_net_complete_handshake(
    rbx_raknet_client_t *client, uint32_t rtt_ms) {
    if (client == NULL) {
        return RBX_ERR_INVALID;
    }
    if (client->state != RBX_NET_HANDSHAKING) {
        return RBX_ERR_STATE;
    }
    client->rtt_ms = rtt_ms;
    client->state = RBX_NET_CONNECTED;
    return RBX_OK;
}

RBX_EXPORT RBX_MSABI int rbx_net_disconnect(
    rbx_raknet_client_t *client, uint32_t close_reason) {
    if (client == NULL) {
        return RBX_ERR_INVALID;
    }
    client->quic_close_reason = close_reason;
    client->state = RBX_NET_CLOSING;
    client->remote_ip_v4 = 0u;
    client->remote_port = 0u;
    client->state = RBX_NET_DISCONNECTED;
    return RBX_OK;
}

RBX_EXPORT RBX_MSABI int rbx_net_encode_packet(
    rbx_raknet_client_t *client,
    uint8_t packet_id,
    rbx_net_reliability_t reliability,
    const uint8_t *payload,
    uint16_t payload_len,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len) {
    uint16_t flags;
    uint16_t csum;
    uint32_t seq;
    if (client == NULL || out_buf == NULL || out_len == NULL) {
        return RBX_ERR_INVALID;
    }
    if (payload_len > RBX_NET_MAX_PAYLOAD) {
        return RBX_ERR_BUFFER;
    }
    if (payload_len > 0u && payload == NULL) {
        return RBX_ERR_INVALID;
    }
    if (out_cap < (size_t)RBX_NET_HEADER_SIZE + (size_t)payload_len) {
        return RBX_ERR_BUFFER;
    }
    seq = client->next_tx_seq++;
    flags = (client->transport == RBX_TRANSPORT_WEBTRANSPORT) ? 0x0001u : 0x0000u;

    out_buf[0] = packet_id;
    out_buf[1] = (uint8_t)reliability;
    rbx_write_u16_le(out_buf + 2, flags);
    rbx_write_u32_le(out_buf + 4, seq);
    rbx_write_u32_le(out_buf + 8, client->last_rx_seq);
    rbx_write_u16_le(out_buf + 12, payload_len);
    rbx_write_u16_le(out_buf + 14, 0u);
    if (payload_len > 0u) {
        rbx_mem_copy(out_buf + RBX_NET_HEADER_SIZE, payload, payload_len);
    }
    csum = rbx_net_checksum16(out_buf, (size_t)RBX_NET_HEADER_SIZE + payload_len);
    rbx_write_u16_le(out_buf + 14, csum);

    client->packets_sent++;
    client->bytes_sent += (uint32_t)(RBX_NET_HEADER_SIZE + payload_len);
    *out_len = (size_t)RBX_NET_HEADER_SIZE + (size_t)payload_len;
    return RBX_OK;
}

RBX_EXPORT RBX_MSABI int rbx_net_decode_packet(
    rbx_raknet_client_t *client,
    const uint8_t *buf,
    size_t len,
    rbx_net_packet_header_t *out_hdr,
    const uint8_t **out_payload) {
    uint8_t tmp[RBX_NET_HEADER_SIZE + RBX_NET_MAX_PAYLOAD];
    uint16_t payload_len;
    uint16_t wire_csum;
    uint16_t calc_csum;
    if (client == NULL || buf == NULL || out_hdr == NULL) {
        return RBX_ERR_INVALID;
    }
    if (len < RBX_NET_HEADER_SIZE) {
        return RBX_ERR_BUFFER;
    }
    payload_len = rbx_read_u16_le(buf + 12);
    if (payload_len > RBX_NET_MAX_PAYLOAD ||
        len < (size_t)RBX_NET_HEADER_SIZE + (size_t)payload_len) {
        return RBX_ERR_BUFFER;
    }
    wire_csum = rbx_read_u16_le(buf + 14);
    rbx_mem_copy(tmp, buf, (size_t)RBX_NET_HEADER_SIZE + payload_len);
    tmp[14] = 0u;
    tmp[15] = 0u;
    calc_csum = rbx_net_checksum16(tmp, (size_t)RBX_NET_HEADER_SIZE + payload_len);
    if (wire_csum != calc_csum) {
        return RBX_ERR_INVALID;
    }
    out_hdr->packet_id = buf[0];
    out_hdr->reliability = buf[1];
    out_hdr->flags = rbx_read_u16_le(buf + 2);
    out_hdr->seq = rbx_read_u32_le(buf + 4);
    out_hdr->ack_seq = rbx_read_u32_le(buf + 8);
    out_hdr->payload_len = payload_len;
    out_hdr->checksum = wire_csum;
    if (out_payload != NULL) {
        *out_payload = (payload_len > 0u) ? (buf + RBX_NET_HEADER_SIZE) : NULL;
    }
    client->last_rx_seq = out_hdr->seq;
    client->packets_received++;
    client->bytes_received += (uint32_t)((size_t)RBX_NET_HEADER_SIZE + payload_len);
    return RBX_OK;
}

RBX_EXPORT RBX_MSABI void rbx_net_wt_grant_credit(
    rbx_raknet_client_t *client, uint32_t delta_bytes) {
    if (client == NULL) {
        return;
    }
    if (client->wt_receive_credit > UINT32_MAX - delta_bytes) {
        client->wt_receive_credit = UINT32_MAX;
    } else {
        client->wt_receive_credit += delta_bytes;
    }
}

RBX_EXPORT RBX_MSABI int rbx_net_wt_consume_credit(
    rbx_raknet_client_t *client, uint32_t bytes) {
    if (client == NULL) {
        return RBX_ERR_INVALID;
    }
    if (bytes > client->wt_receive_credit) {
        client->wt_datagrams_dropped++;
        return RBX_ERR_BUFFER;
    }
    client->wt_receive_credit -= bytes;
    return RBX_OK;
}
