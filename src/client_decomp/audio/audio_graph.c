/*
 * audio_graph.c: Pure C11 AudioDeviceInput -> AudioEmitter -> AudioListener ->
 * AudioDeviceOutput routing graph and constant-power 3D stereo panner.
 */
#include "audio_graph.h"
#include "../voice/voice_chat_service.h"

RBX_EXPORT RBX_MSABI void rbx_audio_graph_init(rbx_audio_graph_t *graph) {
    if (graph == NULL) {
        return;
    }
    rbx_mem_zero(graph, sizeof(*graph));
    graph->next_node_id = 1u;
}

RBX_EXPORT RBX_MSABI uint32_t rbx_audio_graph_add_node(
    rbx_audio_graph_t *graph, rbx_audio_node_type_t type) {
    uint32_t i;
    if (graph == NULL || type == RBX_AUDIO_NODE_NONE) {
        return 0u;
    }
    for (i = 0; i < RBX_AUDIO_MAX_NODES; ++i) {
        if (!graph->nodes[i].active) {
            rbx_audio_node_t *n = &graph->nodes[i];
            rbx_mem_zero(n, sizeof(*n));
            n->active = 1u;
            n->id = graph->next_node_id++;
            n->type = type;
            n->gain = 1.0f;
            n->forward = rbx_vec3_make(0.0f, 0.0f, -1.0f);
            n->up = rbx_vec3_make(0.0f, 1.0f, 0.0f);
            n->min_distance = 7.0f;
            n->max_distance = 80.0f;
            n->rolloff_factor = 1.0f;
            return n->id;
        }
    }
    return 0u;
}

RBX_EXPORT RBX_MSABI int rbx_audio_graph_remove_node(
    rbx_audio_graph_t *graph, uint32_t node_id) {
    uint32_t i;
    int found = 0;
    if (graph == NULL || node_id == 0u) {
        return RBX_ERR_INVALID;
    }
    for (i = 0; i < RBX_AUDIO_MAX_NODES; ++i) {
        if (graph->nodes[i].active && graph->nodes[i].id == node_id) {
            rbx_mem_zero(&graph->nodes[i], sizeof(rbx_audio_node_t));
            found = 1;
            break;
        }
    }
    if (!found) {
        return RBX_ERR_NOT_FOUND;
    }
    for (i = 0; i < RBX_AUDIO_MAX_WIRES; ++i) {
        if (graph->wires[i].active &&
            (graph->wires[i].src_id == node_id ||
             graph->wires[i].dst_id == node_id)) {
            rbx_mem_zero(&graph->wires[i], sizeof(rbx_audio_wire_t));
        }
    }
    return RBX_OK;
}

RBX_EXPORT RBX_MSABI rbx_audio_node_t *rbx_audio_graph_get_node(
    rbx_audio_graph_t *graph, uint32_t node_id) {
    uint32_t i;
    if (graph == NULL || node_id == 0u) {
        return NULL;
    }
    for (i = 0; i < RBX_AUDIO_MAX_NODES; ++i) {
        if (graph->nodes[i].active && graph->nodes[i].id == node_id) {
            return &graph->nodes[i];
        }
    }
    return NULL;
}

RBX_EXPORT RBX_MSABI int rbx_audio_graph_connect(
    rbx_audio_graph_t *graph, uint32_t src_id, uint32_t dst_id, float gain) {
    uint32_t i;
    int free_idx = -1;
    if (graph == NULL || src_id == 0u || dst_id == 0u || src_id == dst_id) {
        return RBX_ERR_INVALID;
    }
    if (rbx_audio_graph_get_node(graph, src_id) == NULL ||
        rbx_audio_graph_get_node(graph, dst_id) == NULL) {
        return RBX_ERR_NOT_FOUND;
    }
    for (i = 0; i < RBX_AUDIO_MAX_WIRES; ++i) {
        if (graph->wires[i].active) {
            if (graph->wires[i].src_id == src_id &&
                graph->wires[i].dst_id == dst_id) {
                graph->wires[i].gain = rbx_clampf(gain, 0.0f, 4.0f);
                return RBX_OK;
            }
        } else if (free_idx < 0) {
            free_idx = (int)i;
        }
    }
    if (free_idx < 0) {
        return RBX_ERR_FULL;
    }
    graph->wires[free_idx].active = 1u;
    graph->wires[free_idx].src_id = src_id;
    graph->wires[free_idx].dst_id = dst_id;
    graph->wires[free_idx].gain = rbx_clampf(gain, 0.0f, 4.0f);
    return RBX_OK;
}

RBX_EXPORT RBX_MSABI int rbx_audio_graph_disconnect(
    rbx_audio_graph_t *graph, uint32_t src_id, uint32_t dst_id) {
    uint32_t i;
    if (graph == NULL) {
        return RBX_ERR_INVALID;
    }
    for (i = 0; i < RBX_AUDIO_MAX_WIRES; ++i) {
        if (graph->wires[i].active &&
            graph->wires[i].src_id == src_id &&
            graph->wires[i].dst_id == dst_id) {
            rbx_mem_zero(&graph->wires[i], sizeof(rbx_audio_wire_t));
            return RBX_OK;
        }
    }
    return RBX_ERR_NOT_FOUND;
}

RBX_EXPORT RBX_MSABI void rbx_audio_compute_stereo_pan(
    rbx_vec3_t emitter_pos,
    rbx_vec3_t listener_pos,
    rbx_vec3_t listener_forward,
    rbx_vec3_t listener_up,
    float min_distance,
    float max_distance,
    float rolloff_factor,
    float *out_left,
    float *out_right) {
    rbx_vec3_t to_emitter = rbx_vec3_sub(emitter_pos, listener_pos);
    float dist = rbx_vec3_len(to_emitter);
    float att = rbx_vc_compute_attenuation(
        RBX_VC_ROLLOFF_INVERSE, dist, min_distance, max_distance, rolloff_factor);
    float pan = 0.0f;
    float left_pan;
    float right_pan;

    if (dist > 1e-4f && att > 0.0f) {
        rbx_vec3_t fwd = rbx_vec3_normalize(listener_forward);
        rbx_vec3_t up = rbx_vec3_normalize(listener_up);
        rbx_vec3_t right = rbx_vec3_normalize(rbx_vec3_cross(fwd, up));
        rbx_vec3_t dir = rbx_vec3_make(
            to_emitter.x / dist, to_emitter.y / dist, to_emitter.z / dist);
        pan = rbx_clampf(rbx_vec3_dot(dir, right), -1.0f, 1.0f);
    }

    /* Constant-power panning law: sqrt(0.5 * (1 -/+ pan)). */
    left_pan = rbx_sqrtf(0.5f * (1.0f - pan));
    right_pan = rbx_sqrtf(0.5f * (1.0f + pan));

    if (out_left != NULL) {
        *out_left = att * left_pan;
    }
    if (out_right != NULL) {
        *out_right = att * right_pan;
    }
}

RBX_EXPORT RBX_MSABI void rbx_audio_graph_step(rbx_audio_graph_t *graph) {
    uint32_t i;
    if (graph == NULL) {
        return;
    }

    /* Clear computed outputs. */
    for (i = 0; i < RBX_AUDIO_MAX_NODES; ++i) {
        if (graph->nodes[i].active) {
            graph->nodes[i].out_left = 0.0f;
            graph->nodes[i].out_right = 0.0f;
        }
    }

    /* Stage 1: AudioDeviceInput produces mono level_in on both channels. */
    for (i = 0; i < RBX_AUDIO_MAX_NODES; ++i) {
        rbx_audio_node_t *n = &graph->nodes[i];
        if (n->active && n->type == RBX_AUDIO_NODE_DEVICE_INPUT && !n->muted) {
            float g = n->level_in * n->gain;
            n->out_left = g;
            n->out_right = g;
        }
    }

    /* Stage 2: Propagate DeviceInput -> Emitter. */
    for (i = 0; i < RBX_AUDIO_MAX_WIRES; ++i) {
        const rbx_audio_wire_t *w = &graph->wires[i];
        if (!w->active) {
            continue;
        }
        rbx_audio_node_t *src = rbx_audio_graph_get_node(graph, w->src_id);
        rbx_audio_node_t *dst = rbx_audio_graph_get_node(graph, w->dst_id);
        if (src != NULL && dst != NULL &&
            src->type == RBX_AUDIO_NODE_DEVICE_INPUT &&
            dst->type == RBX_AUDIO_NODE_EMITTER && !dst->muted) {
            float mono = 0.5f * (src->out_left + src->out_right) * w->gain * dst->gain;
            dst->out_left += mono;
            dst->out_right += mono;
        }
    }

    /* Stage 3: Propagate Emitter -> Listener with 3D stereo panning. */
    for (i = 0; i < RBX_AUDIO_MAX_WIRES; ++i) {
        const rbx_audio_wire_t *w = &graph->wires[i];
        if (!w->active) {
            continue;
        }
        rbx_audio_node_t *src = rbx_audio_graph_get_node(graph, w->src_id);
        rbx_audio_node_t *dst = rbx_audio_graph_get_node(graph, w->dst_id);
        if (src != NULL && dst != NULL &&
            src->type == RBX_AUDIO_NODE_EMITTER &&
            dst->type == RBX_AUDIO_NODE_LISTENER && !dst->muted) {
            float pan_l = 0.0f;
            float pan_r = 0.0f;
            float mono = 0.5f * (src->out_left + src->out_right) * w->gain;
            rbx_audio_compute_stereo_pan(
                src->position, dst->position, dst->forward, dst->up,
                src->min_distance, src->max_distance, src->rolloff_factor,
                &pan_l, &pan_r);
            dst->out_left += mono * pan_l * dst->gain;
            dst->out_right += mono * pan_r * dst->gain;
        }
    }

    /* Stage 4: Propagate Listener -> DeviceOutput (and direct Input -> Output). */
    for (i = 0; i < RBX_AUDIO_MAX_WIRES; ++i) {
        const rbx_audio_wire_t *w = &graph->wires[i];
        if (!w->active) {
            continue;
        }
        rbx_audio_node_t *src = rbx_audio_graph_get_node(graph, w->src_id);
        rbx_audio_node_t *dst = rbx_audio_graph_get_node(graph, w->dst_id);
        if (src != NULL && dst != NULL &&
            dst->type == RBX_AUDIO_NODE_DEVICE_OUTPUT && !dst->muted &&
            (src->type == RBX_AUDIO_NODE_LISTENER ||
             src->type == RBX_AUDIO_NODE_DEVICE_INPUT)) {
            dst->out_left += src->out_left * w->gain * dst->gain;
            dst->out_right += src->out_right * w->gain * dst->gain;
        }
    }
}
