#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "audio_common.h"
#include "esp_err.h"

/* Override only for measured 40/60/80 ms comparisons. */
#ifndef JITTER_PREFILL_MS
#define JITTER_PREFILL_MS 60
#endif

enum
{
    JITTER_CAPACITY = 8,
    JITTER_FRAME_US = 20000,
    JITTER_PREFILL_US = JITTER_PREFILL_MS * 1000,
    JITTER_IDLE_US = 100000
};

/* Internal message, never serialized onto the network. */
typedef struct
{
    audio_frame_t frame;
    uint16_t sender_id;
    int64_t arrival_us;
    uint32_t generation;
} jitter_packet_t;

typedef struct
{
    uint32_t accepted;
    uint32_t late;
    uint32_t duplicate;
    uint32_t outside_window;
    uint32_t other_sender;
    uint32_t invalid;
    uint32_t released;
    uint32_t silence;
    uint32_t skipped;
    uint32_t resets;
} jitter_stats_t;

typedef struct
{
    audio_frame_t frame;
    bool occupied;
} jitter_slot_t;

/* Single owner. Initialize with {0}; no allocations, locks, or clock reads. */
typedef struct
{
    jitter_slot_t slots[JITTER_CAPACITY];
    jitter_stats_t stats;
    bool active;
    bool started;
    uint16_t sender_id;
    uint16_t first_sequence;
    uint16_t expected_sequence;
    int64_t next_release_us;
    int64_t last_arrival_us;
} jitter_buffer_t;

/* Reset stream state, retaining counters. Times use the same monotonic clock. */
void jitter_buffer_reset(jitter_buffer_t *buffer);
esp_err_t jitter_buffer_push(jitter_buffer_t *buffer, const jitter_packet_t *packet, int64_t now_us);
/* Produces at most one frame; ESP_ERR_NOT_FOUND means no frame is due.
 * A due missing frame becomes silence. Entirely missed slots are skipped.
 */
esp_err_t jitter_buffer_take(jitter_buffer_t *buffer, int64_t now_us, audio_frame_t *frame);
