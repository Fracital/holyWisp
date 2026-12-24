/*
 * test_client_decomp.c: Host unit tests for reconstructed RobloxPlayerBeta.exe
 * C11 subsystems (voice, audio graph, RakNet/WebTransport, DataModel, scheduler).
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "audio/audio_graph.h"
#include "engine/data_model.h"
#include "engine/task_scheduler.h"
#include "net/raknet_client.h"
#include "voice/voice_chat_service.h"

static int g_failures = 0;

#define CHECK(cond, msg)                                                      \
    do {                                                                      \
        if (!(cond)) {                                                        \
            fprintf(stderr, "FAIL: %s (line %d)\n", (msg), __LINE__);         \
            g_failures++;                                                     \
        }                                                                     \
    } while (0)

#define CHECK_NEAR(a, b, eps, msg)                                            \
    CHECK(fabsf((float)(a) - (float)(b)) <= (float)(eps), (msg))

static void test_voice_chat(void) {
    rbx_voice_chat_service_t vc;
    rbx_vc_participant_t *p;
    rbx_opus_packet_header_t hdr;
    uint8_t cfg = 0, st = 0, code = 0, toc;

    rbx_vc_init(&vc, 1001u);
    CHECK(rbx_vc_get_state(&vc) == RBX_VC_STATE_IDLE, "vc starts idle");
    CHECK(rbx_client_is_desktop_target() == 1, "host test is desktop target");
    CHECK(rbx_client_is_wasm_target() == 0, "host test is not wasm target");

    CHECK(rbx_vc_begin_join(&vc, "sess-cf-01") == RBX_OK, "vc begin join");
    CHECK(rbx_vc_get_state(&vc) == RBX_VC_STATE_CONNECTING, "vc connecting");
    CHECK(rbx_vc_complete_join(&vc) == RBX_OK, "vc complete join");
    CHECK(rbx_vc_get_state(&vc) == RBX_VC_STATE_JOINED, "vc joined");

    CHECK(rbx_vc_add_participant(&vc, 2002u) == RBX_OK, "add participant");
    CHECK(rbx_vc_map_sfu_track(&vc, 2002u, 42u, "voice/2002/mic", 0xCAFEBABEu) == RBX_OK,
          "map sfu track");
    CHECK(rbx_vc_find_user_by_sfu_track(&vc, 42u) == 2002u, "find user by track");

    rbx_vc_set_listener_position(&vc, 0.0f, 0.0f, 0.0f);
    rbx_vc_set_rolloff(&vc, RBX_VC_ROLLOFF_INVERSE, 10.0f, 100.0f, 1.0f);
    CHECK_NEAR(rbx_vc_compute_attenuation(RBX_VC_ROLLOFF_INVERSE, 5.0f, 10.0f, 100.0f, 1.0f),
               1.0f, 0.001f, "inverse inside min_distance");
    CHECK_NEAR(rbx_vc_compute_attenuation(RBX_VC_ROLLOFF_INVERSE, 20.0f, 10.0f, 100.0f, 1.0f),
               0.5f, 0.001f, "inverse at 2x min_distance");
    CHECK_NEAR(rbx_vc_compute_attenuation(RBX_VC_ROLLOFF_INVERSE, 100.0f, 10.0f, 100.0f, 1.0f),
               0.0f, 0.001f, "inverse cutoff at max_distance");
    CHECK_NEAR(rbx_vc_compute_attenuation(RBX_VC_ROLLOFF_LINEAR, 55.0f, 10.0f, 100.0f, 1.0f),
               0.5f, 0.001f, "linear midpoint");
    CHECK_NEAR(rbx_vc_compute_attenuation(RBX_VC_ROLLOFF_EXPONENTIAL, 20.0f, 10.0f, 100.0f, 2.0f),
               0.25f, 0.01f, "exponential 2x min_distance rolloff 2");

    CHECK(rbx_vc_set_participant_position(&vc, 2002u, 20.0f, 0.0f, 0.0f) == RBX_OK,
          "set participant pos");
    p = rbx_vc_find_participant(&vc, 2002u);
    CHECK(p != NULL, "find participant");
    CHECK_NEAR(p->effective_gain, 0.5f, 0.001f, "spatial gain at 20m");

    /* Opus TOC pack/parse + packet ingestion + loss count */
    toc = rbx_opus_pack_toc(18u, 1u, 0u);
    rbx_opus_parse_toc(toc, &cfg, &st, &code);
    CHECK(cfg == 18u && st == 1u && code == 0u, "opus toc round-trip");

    memset(&hdr, 0, sizeof(hdr));
    hdr.toc = toc;
    hdr.seq = 10u;
    hdr.ssrc = 0xCAFEBABEu;
    hdr.payload_len = 80u;
    CHECK(rbx_vc_ingest_opus_packet(&vc, 2002u, &hdr) == RBX_OK, "ingest seq 10");
    CHECK(p->speaking == 1u && p->packets_received == 1u, "participant speaking");
    hdr.seq = 13u; /* skipped 11 and 12 */
    CHECK(rbx_vc_ingest_opus_packet(&vc, 2002u, &hdr) == RBX_OK, "ingest seq 13");
    CHECK(p->packets_lost == 2u, "packet loss delta");

    /* Mute and deafen enforcement */
    rbx_vc_set_participant_muted(&vc, 2002u, 1u);
    CHECK_NEAR(p->effective_gain, 0.0f, 0.0001f, "muted participant gain zero");
    CHECK(p->speaking == 0u, "muted participant speaking cleared");
    rbx_vc_set_participant_muted(&vc, 2002u, 0u);
    CHECK_NEAR(p->effective_gain, 0.5f, 0.001f, "unmuted participant gain restored");
    rbx_vc_set_local_deafened(&vc, 1u);
    CHECK_NEAR(p->effective_gain, 0.0f, 0.0001f, "deafened gain zero");

    /* Reconnect and leave */
    CHECK(rbx_vc_trigger_reconnect(&vc) == RBX_OK, "vc reconnect");
    CHECK(rbx_vc_get_state(&vc) == RBX_VC_STATE_RECONNECTING, "vc reconnecting");
    CHECK(rbx_vc_leave(&vc) == RBX_OK, "vc leave");
    CHECK(rbx_vc_get_state(&vc) == RBX_VC_STATE_IDLE, "vc back to idle");
    CHECK(rbx_vc_find_user_by_sfu_track(&vc, 42u) == 0u, "track cleared on leave");
}

static void test_audio_graph(void) {
    rbx_audio_graph_t g;
    uint32_t in_id, em_id, ls_id, out_id;
    rbx_audio_node_t *em, *out;

    rbx_audio_graph_init(&g);
    in_id = rbx_audio_graph_add_node(&g, RBX_AUDIO_NODE_DEVICE_INPUT);
    em_id = rbx_audio_graph_add_node(&g, RBX_AUDIO_NODE_EMITTER);
    ls_id = rbx_audio_graph_add_node(&g, RBX_AUDIO_NODE_LISTENER);
    out_id = rbx_audio_graph_add_node(&g, RBX_AUDIO_NODE_DEVICE_OUTPUT);
    CHECK(in_id && em_id && ls_id && out_id, "all audio nodes allocated");

    CHECK(rbx_audio_graph_connect(&g, in_id, em_id, 1.0f) == RBX_OK, "wire in->em");
    CHECK(rbx_audio_graph_connect(&g, em_id, ls_id, 1.0f) == RBX_OK, "wire em->ls");
    CHECK(rbx_audio_graph_connect(&g, ls_id, out_id, 1.0f) == RBX_OK, "wire ls->out");

    rbx_audio_graph_get_node(&g, in_id)->level_in = 1.0f;
    em = rbx_audio_graph_get_node(&g, em_id);
    out = rbx_audio_graph_get_node(&g, out_id);

    /* Listener faces -Z with +Y up, so +X is hard right. */
    em->position = rbx_vec3_make(5.0f, 0.0f, 0.0f);
    rbx_audio_graph_step(&g);
    CHECK(out->out_right > 0.95f && out->out_left < 0.05f, "hard right stereo pan");

    /* -X is hard left. */
    em->position = rbx_vec3_make(-5.0f, 0.0f, 0.0f);
    rbx_audio_graph_step(&g);
    CHECK(out->out_left > 0.95f && out->out_right < 0.05f, "hard left stereo pan");

    /* Dead ahead (-Z) is centered. */
    em->position = rbx_vec3_make(0.0f, 0.0f, -5.0f);
    rbx_audio_graph_step(&g);
    CHECK_NEAR(out->out_left, out->out_right, 0.001f, "center pan balanced");

    /* Beyond max_distance is silent. */
    em->position = rbx_vec3_make(0.0f, 0.0f, -200.0f);
    rbx_audio_graph_step(&g);
    CHECK_NEAR(out->out_left, 0.0f, 0.0001f, "beyond max_distance left silent");
    CHECK_NEAR(out->out_right, 0.0f, 0.0001f, "beyond max_distance right silent");
}

static void test_raknet_client(void) {
    rbx_raknet_client_t net;
    uint8_t payload[5] = {1, 2, 3, 4, 5};
    uint8_t wire[128];
    size_t wire_len = 0;
    rbx_net_packet_header_t hdr;
    const uint8_t *rx_payload = NULL;

    rbx_net_init(&net);
    CHECK(net.transport == RBX_TRANSPORT_RAKNET, "desktop defaults to RakNet");
    CHECK(rbx_net_select_transport(&net, RBX_TRANSPORT_WEBTRANSPORT) == RBX_OK,
          "switch to WebTransport while disconnected");
    CHECK(rbx_net_connect(&net, 0x7F000001u, 53640u) == RBX_OK, "connect");
    CHECK(rbx_net_select_transport(&net, RBX_TRANSPORT_RAKNET) == RBX_ERR_STATE,
          "reject transport switch while connecting");
    CHECK(rbx_net_complete_handshake(&net, 24u) == RBX_OK, "complete handshake");

    CHECK(rbx_net_encode_packet(&net, 0x83u, RBX_NET_RELIABLE_ORDERED,
                                payload, sizeof(payload), wire, sizeof(wire),
                                &wire_len) == RBX_OK,
          "encode packet");
    CHECK(rbx_net_decode_packet(&net, wire, wire_len, &hdr, &rx_payload) == RBX_OK,
          "decode packet");
    CHECK(hdr.packet_id == 0x83u && hdr.payload_len == 5u &&
              (hdr.flags & 0x0001u) == 1u && memcmp(rx_payload, payload, 5) == 0,
          "decoded packet matches");

    wire[RBX_NET_HEADER_SIZE] ^= 0xFFu;
    CHECK(rbx_net_decode_packet(&net, wire, wire_len, &hdr, &rx_payload) == RBX_ERR_INVALID,
          "corrupt packet rejected");

    CHECK(rbx_net_wt_consume_credit(&net, 1000u) == RBX_OK, "consume wt credit");
    CHECK(rbx_net_wt_consume_credit(&net, 1000000u) == RBX_ERR_BUFFER,
          "over-credit drops datagram");
    CHECK(net.wt_datagrams_dropped == 1u, "dropped counter incremented");
    CHECK(rbx_net_disconnect(&net, 0u) == RBX_OK, "disconnect");
}

typedef struct sched_probe {
    int seq[8];
    int count;
} sched_probe_t;

static void job_high(void *ctx, double dt) {
    sched_probe_t *p = (sched_probe_t *)ctx;
    (void)dt;
    if (p->count < 8) {
        p->seq[p->count++] = 1;
    }
}

static void job_low(void *ctx, double dt) {
    sched_probe_t *p = (sched_probe_t *)ctx;
    (void)dt;
    if (p->count < 8) {
        p->seq[p->count++] = 2;
    }
}

static void test_datamodel_and_scheduler(void) {
    rbx_data_model_t dm;
    rbx_task_scheduler_t sched;
    sched_probe_t probe;
    int dummy_svc = 7;

    rbx_dm_init(&dm, 1818u, 13058u);
    CHECK(rbx_dm_get_flag_bool(&dm, "VoiceChatAvailable", 0) == 1,
          "VoiceChatAvailable default true");
    CHECK(rbx_dm_get_flag_int(&dm, "VoiceChatAutoReconnectAttempts", 0) == 5,
          "VoiceChatAutoReconnectAttempts default 5");
    CHECK(rbx_dm_set_flag_bool(&dm, "VoiceChatAvailable", 0) == RBX_OK,
          "set VoiceChatAvailable false");
    CHECK(rbx_dm_get_flag_bool(&dm, "VoiceChatAvailable", 1) == 0,
          "VoiceChatAvailable updated");
    CHECK(rbx_dm_register_service(&dm, "VoiceChatService", &dummy_svc) == RBX_OK,
          "register VoiceChatService");
    CHECK(rbx_dm_get_service(&dm, "VoiceChatService") == &dummy_svc,
          "get VoiceChatService");

    memset(&probe, 0, sizeof(probe));
    rbx_scheduler_init(&sched, 60.0);
    CHECK(rbx_scheduler_add_job(&sched, "low", 10, 0.0, job_low, &probe) == RBX_OK,
          "add low job");
    CHECK(rbx_scheduler_add_job(&sched, "high", 100, 0.0, job_high, &probe) == RBX_OK,
          "add high job");
    CHECK(rbx_scheduler_step(&sched, 1.0 / 60.0) == 2u, "step runs 2 jobs");
    CHECK(probe.seq[0] == 1 && probe.seq[1] == 2, "high priority ran before low");
    CHECK(rbx_scheduler_set_job_enabled(&sched, "low", 0u) == RBX_OK, "disable low");
    CHECK(rbx_scheduler_step(&sched, 1.0 / 60.0) == 1u, "step runs 1 enabled job");
}

int main(void) {
    test_voice_chat();
    test_audio_graph();
    test_raknet_client();
    test_datamodel_and_scheduler();

    if (g_failures != 0) {
        fprintf(stderr, "test_client_decomp: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("test_client_decomp: ALL PASSED\n");
    return 0;
}
