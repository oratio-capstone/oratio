#include "jitter_buffer.h"

#include <string.h>

_Static_assert(AUDIO_SAMPLES_PER_FRAME * 1000000 / AUDIO_SAMPLE_RATE_HZ == JITTER_FRAME_US,
               "Jitter timing requires 20 ms frames");
_Static_assert(JITTER_PREFILL_MS >= 20 && JITTER_PREFILL_MS <= 80, "Prefill must be 20..80 ms");
_Static_assert((JITTER_CAPACITY & (JITTER_CAPACITY - 1)) == 0, "Slot indexing requires a power-of-two capacity");

void jitter_buffer_reset(jitter_buffer_t *buffer)
{
    memset(buffer->slots, 0, sizeof(buffer->slots));
    buffer->active = false;
    buffer->started = false;
    buffer->stats.resets++;
}

static void expire_idle_stream(jitter_buffer_t *buffer, int64_t now_us)
{
    if (buffer->active && now_us - buffer->last_arrival_us >= JITTER_IDLE_US)
    {
        /* Drain accepted audio before releasing the sender, especially at 80 ms prefill. */
        for (size_t index = 0; index < JITTER_CAPACITY; index++)
        {
            if (buffer->slots[index].occupied)
            {
                return;
            }
        }
        jitter_buffer_reset(buffer);
    }
}

static void discard_outside_window(jitter_buffer_t *buffer)
{
    for (size_t index = 0; index < JITTER_CAPACITY; index++)
    {
        jitter_slot_t *slot = &buffer->slots[index];
        if (slot->occupied && (uint16_t)(slot->frame.sequence - buffer->expected_sequence) >= JITTER_CAPACITY)
        {
            slot->occupied = false;
        }
    }
}

esp_err_t jitter_buffer_push(jitter_buffer_t *buffer, const jitter_packet_t *packet, int64_t now_us)
{
    if (buffer == NULL || packet == NULL || now_us < 0)
    {
        return ESP_ERR_INVALID_ARG;
    }
    if (packet->frame.length != AUDIO_SAMPLES_PER_FRAME || packet->arrival_us < 0 || packet->arrival_us > now_us)
    {
        buffer->stats.invalid++;
        return ESP_ERR_INVALID_ARG;
    }
    expire_idle_stream(buffer, now_us);
    /* A queued packet must not resurrect an expired talk burst. */
    if (now_us - packet->arrival_us >= JITTER_IDLE_US)
    {
        buffer->stats.late++;
        return ESP_ERR_TIMEOUT;
    }
    if (!buffer->active)
    {
        if (now_us - packet->arrival_us >= JITTER_PREFILL_US)
        {
            buffer->stats.late++;
            return ESP_ERR_TIMEOUT;
        }
        buffer->active = true;
        buffer->sender_id = packet->sender_id;
        buffer->first_sequence = packet->frame.sequence;
        buffer->expected_sequence = packet->frame.sequence;
        buffer->next_release_us = packet->arrival_us + JITTER_PREFILL_US;
        buffer->last_arrival_us = packet->arrival_us;
    }
    if (packet->sender_id != buffer->sender_id)
    {
        buffer->stats.other_sender++;
        return ESP_ERR_INVALID_STATE;
    }

    uint16_t distance = (uint16_t)(packet->frame.sequence - buffer->expected_sequence);
    /* Bound backward movement against the first packet, not each new arrival. */
    const uint16_t before_first = (uint16_t)(buffer->first_sequence - packet->frame.sequence);
    if (!buffer->started && now_us < buffer->next_release_us && distance > UINT16_MAX / 2 &&
        before_first <= JITTER_PREFILL_US / JITTER_FRAME_US)
    {
        buffer->expected_sequence = packet->frame.sequence;
        discard_outside_window(buffer);
        distance = 0;
    }
    if (distance >= JITTER_CAPACITY)
    {
        if (distance > UINT16_MAX / 2)
        {
            buffer->stats.late++;
        }
        else
        {
            buffer->stats.outside_window++;
        }
        return ESP_ERR_INVALID_STATE;
    }
    const int64_t deadline_us = buffer->next_release_us + (int64_t)distance * JITTER_FRAME_US;
    /* Deadline equality is late; processing delay counts as part of the budget. */
    if (now_us >= deadline_us)
    {
        buffer->stats.late++;
        return ESP_ERR_TIMEOUT;
    }
    jitter_slot_t *slot = &buffer->slots[packet->frame.sequence % JITTER_CAPACITY];
    if (slot->occupied)
    {
        buffer->stats.duplicate++;
        return ESP_ERR_INVALID_STATE;
    }
    slot->frame = packet->frame;
    slot->occupied = true;
    if (packet->arrival_us > buffer->last_arrival_us)
    {
        buffer->last_arrival_us = packet->arrival_us;
    }
    buffer->stats.accepted++;
    return ESP_OK;
}

esp_err_t jitter_buffer_take(jitter_buffer_t *buffer, int64_t now_us, audio_frame_t *frame)
{
    if (buffer == NULL || frame == NULL || now_us < 0)
    {
        return ESP_ERR_INVALID_ARG;
    }
    expire_idle_stream(buffer, now_us);
    if (!buffer->active || now_us < buffer->next_release_us)
    {
        return ESP_ERR_NOT_FOUND;
    }
    /* Do not burst old frames into playback after a scheduling stall. */
    const uint32_t skipped = (uint32_t)((now_us - buffer->next_release_us) / JITTER_FRAME_US);
    buffer->expected_sequence = (uint16_t)(buffer->expected_sequence + skipped);
    buffer->next_release_us += (int64_t)skipped * JITTER_FRAME_US;
    buffer->stats.skipped += skipped;
    discard_outside_window(buffer);

    jitter_slot_t *slot = &buffer->slots[buffer->expected_sequence % JITTER_CAPACITY];
    if (slot->occupied)
    {
        *frame = slot->frame;
        slot->occupied = false;
        buffer->stats.released++;
    }
    else
    {
        memset(frame, 0, sizeof(*frame));
        frame->sequence = buffer->expected_sequence;
        frame->length = AUDIO_SAMPLES_PER_FRAME;
        buffer->stats.silence++;
    }
    buffer->started = true;
    buffer->expected_sequence++;
    buffer->next_release_us += JITTER_FRAME_US;
    return ESP_OK;
}
