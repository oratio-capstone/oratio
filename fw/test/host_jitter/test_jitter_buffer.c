#include "jitter_buffer.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static jitter_packet_t packet(uint16_t sequence, int64_t arrival_us)
{
    jitter_packet_t result = {.sender_id = 42, .arrival_us = arrival_us};
    result.frame.sequence = sequence;
    result.frame.length = AUDIO_SAMPLES_PER_FRAME;
    for (size_t index = 0; index < AUDIO_SAMPLES_PER_FRAME; index++)
    {
        result.frame.samples[index] = (int16_t)(sequence % 30000 + 1);
    }
    return result;
}

static void push(jitter_buffer_t *buffer, uint16_t sequence, int64_t arrival_us)
{
    const jitter_packet_t input = packet(sequence, arrival_us);
    assert(jitter_buffer_push(buffer, &input, arrival_us) == ESP_OK);
}

static void expect_frame(jitter_buffer_t *buffer, uint16_t sequence, int64_t deadline_us, bool silence)
{
    audio_frame_t output;
    assert(jitter_buffer_take(buffer, deadline_us, &output) == ESP_OK);
    assert(output.sequence == sequence);
    assert(output.length == AUDIO_SAMPLES_PER_FRAME);
    for (size_t index = 0; index < AUDIO_SAMPLES_PER_FRAME; index++)
    {
        assert(output.samples[index] == (silence ? 0 : (int16_t)(sequence % 30000 + 1)));
    }
    assert(jitter_buffer_take(buffer, deadline_us, &output) == ESP_ERR_NOT_FOUND);
}

static void test_ordering_and_deadline(void)
{
    jitter_buffer_t buffer = {0};
    audio_frame_t output;
    push(&buffer, 100, 0);
    push(&buffer, 102, 10000);
    push(&buffer, 101, 20000);
    assert(jitter_buffer_take(&buffer, JITTER_PREFILL_US - 1, &output) == ESP_ERR_NOT_FOUND);
    expect_frame(&buffer, 100, JITTER_PREFILL_US, false);
    expect_frame(&buffer, 101, JITTER_PREFILL_US + JITTER_FRAME_US, false);
    expect_frame(&buffer, 102, JITTER_PREFILL_US + 2 * JITTER_FRAME_US, false);
}

static void test_loss_late_and_duplicate(void)
{
    jitter_buffer_t buffer = {0};
    push(&buffer, 100, 0);
    jitter_packet_t input = packet(100, 1000);
    assert(jitter_buffer_push(&buffer, &input, 1000) == ESP_ERR_INVALID_STATE);
    push(&buffer, 102, 40000);
    expect_frame(&buffer, 100, JITTER_PREFILL_US, false);
    input = packet(101, JITTER_PREFILL_US + JITTER_FRAME_US);
    assert(jitter_buffer_push(&buffer, &input, input.arrival_us) == ESP_ERR_TIMEOUT);
    expect_frame(&buffer, 101, input.arrival_us, true);
    assert(jitter_buffer_push(&buffer, &input, input.arrival_us + 1) != ESP_OK);
    expect_frame(&buffer, 102, JITTER_PREFILL_US + 2 * JITTER_FRAME_US, false);
    assert(buffer.stats.duplicate == 1 && buffer.stats.silence == 1 && buffer.stats.late == 2);
}

static void test_prefill_and_wrap(void)
{
    jitter_buffer_t buffer = {0};
    push(&buffer, 0, 0);
    push(&buffer, UINT16_MAX, 1000);
    push(&buffer, 1, 20000);
    expect_frame(&buffer, UINT16_MAX, JITTER_PREFILL_US, false);
    expect_frame(&buffer, 0, JITTER_PREFILL_US + JITTER_FRAME_US, false);
    expect_frame(&buffer, 1, JITTER_PREFILL_US + 2 * JITTER_FRAME_US, false);
}

static void test_window_and_sender(void)
{
    jitter_buffer_t buffer = {0};
    for (uint16_t sequence = 0; sequence < JITTER_CAPACITY; sequence++)
    {
        push(&buffer, sequence, sequence * 1000);
    }
    jitter_packet_t input = packet(JITTER_CAPACITY, 8000);
    assert(jitter_buffer_push(&buffer, &input, 8000) != ESP_OK);
    input = packet(0, 9000);
    input.sender_id = 99;
    assert(jitter_buffer_push(&buffer, &input, 9000) != ESP_OK);
    expect_frame(&buffer, 0, JITTER_PREFILL_US, false);
    /* The rejected colliding sequence must not overwrite the oldest frame. */
    assert(buffer.stats.outside_window == 1 && buffer.stats.other_sender == 1);
}

static void test_idle_restart_and_stale_queue(void)
{
    jitter_buffer_t buffer = {0};
    audio_frame_t output;
    push(&buffer, 500, 0);
    expect_frame(&buffer, 500, JITTER_PREFILL_US, false);
    assert(jitter_buffer_take(&buffer, JITTER_IDLE_US, &output) == ESP_ERR_NOT_FOUND);
    assert(!buffer.active);
    jitter_packet_t input = packet(0, 0);
    assert(jitter_buffer_push(&buffer, &input, JITTER_IDLE_US) == ESP_ERR_TIMEOUT);
    input = packet(0, JITTER_IDLE_US + 1000);
    input.sender_id = 99;
    assert(jitter_buffer_push(&buffer, &input, input.arrival_us) == ESP_OK);
    expect_frame(&buffer, 0, input.arrival_us + JITTER_PREFILL_US, false);
    jitter_buffer_reset(&buffer);
    assert(jitter_buffer_take(&buffer, input.arrival_us + JITTER_IDLE_US, &output) == ESP_ERR_NOT_FOUND);
}

static void test_stall_skips_without_burst(void)
{
    jitter_buffer_t buffer = {0};
    push(&buffer, 0, 0);
    push(&buffer, 1, 20000);
    push(&buffer, 2, 40000);
    push(&buffer, 3, 60000);
    expect_frame(&buffer, 2, JITTER_PREFILL_US + 2 * JITTER_FRAME_US, false);
    assert(buffer.stats.skipped == 2);
}

static void test_invalid_and_processing_delay(void)
{
    jitter_buffer_t buffer = {0};
    audio_frame_t output;
    jitter_packet_t input = packet(0, 0);
    assert(jitter_buffer_push(NULL, &input, 0) == ESP_ERR_INVALID_ARG);
    assert(jitter_buffer_take(&buffer, 0, NULL) == ESP_ERR_INVALID_ARG);
    assert(jitter_buffer_take(&buffer, 0, &output) == ESP_ERR_NOT_FOUND);
    input.frame.length = 160;
    assert(jitter_buffer_push(&buffer, &input, 0) == ESP_ERR_INVALID_ARG);
    input.frame.length = 0;
    assert(jitter_buffer_push(&buffer, &input, 0) == ESP_ERR_INVALID_ARG);
    input.frame.length = AUDIO_SAMPLES_PER_FRAME + 1;
    assert(jitter_buffer_push(&buffer, &input, 0) == ESP_ERR_INVALID_ARG);
    input = packet(0, 1);
    assert(jitter_buffer_push(&buffer, &input, 0) == ESP_ERR_INVALID_ARG);
    input = packet(0, 0);
    assert(jitter_buffer_push(&buffer, &input, JITTER_PREFILL_US) == ESP_ERR_TIMEOUT);
    assert(buffer.stats.accepted == 0);
    assert(!buffer.active);
}

static void test_prefill_does_not_extend_forever(void)
{
    jitter_buffer_t buffer = {0};
    push(&buffer, 100, 0);
    const uint16_t earliest = 100 - JITTER_PREFILL_US / JITTER_FRAME_US;
    push(&buffer, earliest, 1000);
    jitter_packet_t input = packet((uint16_t)(earliest - 1), 2000);
    assert(jitter_buffer_push(&buffer, &input, 2000) != ESP_OK);
    assert(buffer.next_release_us == JITTER_PREFILL_US);
    expect_frame(&buffer, earliest, JITTER_PREFILL_US, false);
}

static void test_rejected_packets_do_not_keep_sender_active(void)
{
    jitter_buffer_t buffer = {0};
    push(&buffer, 500, 0);
    expect_frame(&buffer, 500, JITTER_PREFILL_US, false);
    jitter_packet_t input = packet(0, 90000);
    assert(jitter_buffer_push(&buffer, &input, 90000) != ESP_OK);
    input = packet(0, 100000);
    assert(jitter_buffer_push(&buffer, &input, 100000) == ESP_OK);
    expect_frame(&buffer, 0, 100000 + JITTER_PREFILL_US, false);
    assert(buffer.stats.resets == 1);
}

/* Ten thousand frames across sequence wrap: one loss and one reordered pair per ten.
 * Arrival deadlines and expected payloads are independent of the implementation.
 */
static void test_long_stream(void)
{
    jitter_buffer_t buffer = {0};
    uint32_t released = 0;
    for (int64_t now = 0; now <= 10000LL * JITTER_FRAME_US + JITTER_PREFILL_US; now += 1000)
    {
        const uint32_t nominal = (uint32_t)(now / JITTER_FRAME_US);
        if (now % JITTER_FRAME_US == 0 && nominal < 10000 && nominal % 10 != 5 && nominal % 10 != 2)
        {
            push(&buffer, (uint16_t)(65000 + nominal), now);
        }
        if (now % JITTER_FRAME_US == 1000 && nominal % 10 == 3 && nominal < 10000)
        {
            push(&buffer, (uint16_t)(65000 + nominal - 1), now);
        }
        if (now >= JITTER_PREFILL_US && (now - JITTER_PREFILL_US) % JITTER_FRAME_US == 0 && released < 10000)
        {
            expect_frame(&buffer, (uint16_t)(65000 + released), now, released % 10 == 5);
            released++;
        }
    }
    assert(released == 10000 && buffer.stats.silence == 1000 && buffer.stats.released == 9000);
    assert(buffer.stats.late == 0 && buffer.stats.skipped == 0);
}

int main(void)
{
    test_ordering_and_deadline();
    test_loss_late_and_duplicate();
    test_prefill_and_wrap();
    test_window_and_sender();
    test_idle_restart_and_stale_queue();
    test_stall_skips_without_burst();
    test_invalid_and_processing_delay();
    test_prefill_does_not_extend_forever();
    test_rejected_packets_do_not_keep_sender_active();
    test_long_stream();
    puts("PASS: 10 jitter suites, including 10000-frame loss/reorder simulation");
    return 0;
}
