/*
 * audio_graph.h: Reconstructed C11 audio routing graph for
 * AudioDeviceInput -> AudioEmitter -> AudioListener -> AudioDeviceOutput
 * with 3D constant-power stereo panning and distance attenuation.
 *
 * Grounded in strings from RobloxPlayerBeta.exe (PE32+ x86-64):
 *   AudioDeviceInput, AudioEmitter, AudioListener, AudioDeviceOutput,
 *   AudioEmitterPannerMaxDistance, AudioEmitterPannerMinDistanceNumerator,
 *   AudioEmitterPannerMinDistanceDenominator,
 *   AudioEmitterDistanceAttenuationMaxPoints.
 */
#ifndef CLIENT_DECOMP_AUDIO_GRAPH_H
#define CLIENT_DECOMP_AUDIO_GRAPH_H

#include "../client_abi.h"

#define RBX_AUDIO_MAX_NODES 64
#define RBX_AUDIO_MAX_WIRES 128

typedef enum rbx_audio_node_type {
	RBX_AUDIO_NODE_NONE = 0,
	RBX_AUDIO_NODE_DEVICE_INPUT = 1,
	RBX_AUDIO_NODE_EMITTER = 2,
	RBX_AUDIO_NODE_LISTENER = 3,
	RBX_AUDIO_NODE_DEVICE_OUTPUT = 4
} rbx_audio_node_type_t;

typedef struct rbx_audio_node {
	uint8_t active;
	uint32_t id;
	rbx_audio_node_type_t type;
	uint8_t muted;
	float gain;
	float level_in;  /* signal level fed into input / source */
	float out_left;  /* computed left channel output */
	float out_right; /* computed right channel output */
	rbx_vec3_t position;
	rbx_vec3_t forward;
	rbx_vec3_t up;
	float min_distance;
	float max_distance;
	float rolloff_factor;
} rbx_audio_node_t;

typedef struct rbx_audio_wire {
	uint8_t active;
	uint32_t src_id;
	uint32_t dst_id;
	float gain;
} rbx_audio_wire_t;

typedef struct rbx_audio_graph {
	uint32_t next_node_id;
	rbx_audio_node_t nodes[RBX_AUDIO_MAX_NODES];
	rbx_audio_wire_t wires[RBX_AUDIO_MAX_WIRES];
} rbx_audio_graph_t;

RBX_EXPORT RBX_MSABI void rbx_audio_graph_init(rbx_audio_graph_t *graph);
RBX_EXPORT RBX_MSABI uint32_t rbx_audio_graph_add_node(rbx_audio_graph_t *graph, rbx_audio_node_type_t type);
RBX_EXPORT RBX_MSABI int rbx_audio_graph_remove_node(rbx_audio_graph_t *graph, uint32_t node_id);
RBX_EXPORT RBX_MSABI rbx_audio_node_t *rbx_audio_graph_get_node(rbx_audio_graph_t *graph, uint32_t node_id);
RBX_EXPORT RBX_MSABI int rbx_audio_graph_connect(rbx_audio_graph_t *graph, uint32_t src_id, uint32_t dst_id,
                                                 float gain);
RBX_EXPORT RBX_MSABI int rbx_audio_graph_disconnect(rbx_audio_graph_t *graph, uint32_t src_id, uint32_t dst_id);

RBX_EXPORT RBX_MSABI void rbx_audio_compute_stereo_pan(rbx_vec3_t emitter_pos, rbx_vec3_t listener_pos,
                                                       rbx_vec3_t listener_forward, rbx_vec3_t listener_up,
                                                       float min_distance, float max_distance, float rolloff_factor,
                                                       float *out_left, float *out_right);

RBX_EXPORT RBX_MSABI void rbx_audio_graph_step(rbx_audio_graph_t *graph);

#endif /* CLIENT_DECOMP_AUDIO_GRAPH_H */
