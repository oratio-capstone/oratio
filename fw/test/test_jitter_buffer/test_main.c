#include "jitter_task.h"
#include "esp_timer.h"
#include "freertos/task.h"
#include "unity.h"

static MessageBufferHandle_t s_input;
static MessageBufferHandle_t s_output;

void setUp(void)
{
}

void tearDown(void)
{
}

static void send_frame(uint16_t sequence, uint32_t generation)
{
    static jitter_packet_t packet;
    packet = (jitter_packet_t){.sender_id = 42, .generation = generation, .arrival_us = esp_timer_get_time()};
    packet.frame.sequence = sequence;
    packet.frame.length = AUDIO_SAMPLES_PER_FRAME;
    packet.frame.samples[0] = (int16_t)sequence;
    TEST_ASSERT_EQUAL(sizeof(packet), xMessageBufferSend(s_input, &packet, sizeof(packet), 0));
}

static void receive_frame(uint16_t sequence, bool silence)
{
    static audio_frame_t frame;
    TEST_ASSERT_EQUAL(sizeof(frame), xMessageBufferReceive(s_output, &frame, sizeof(frame), pdMS_TO_TICKS(200)));
    TEST_ASSERT_EQUAL(sequence, frame.sequence);
    TEST_ASSERT_EQUAL(AUDIO_SAMPLES_PER_FRAME, frame.length);
    TEST_ASSERT_EQUAL(silence ? 0 : (int16_t)sequence, frame.samples[0]);
}

static void test_real_message_buffers(void)
{
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, jitter_task_start(NULL, NULL));
    s_input = xMessageBufferCreate(JITTER_INPUT_BYTES);
    s_output = xMessageBufferCreate(JITTER_OUTPUT_BYTES);
    TEST_ASSERT_NOT_NULL(s_input);
    TEST_ASSERT_NOT_NULL(s_output);
    static jitter_packet_t capacity_record;
    for (size_t index = 0; index < JITTER_CAPACITY; index++)
    {
        TEST_ASSERT_EQUAL(sizeof(capacity_record),
                          xMessageBufferSend(s_input, &capacity_record, sizeof(capacity_record), 0));
    }
    TEST_ASSERT_EQUAL(0, xMessageBufferSend(s_input, &capacity_record, sizeof(capacity_record), 0));
    for (size_t index = 0; index < JITTER_CAPACITY; index++)
    {
        TEST_ASSERT_EQUAL(sizeof(capacity_record),
                          xMessageBufferReceive(s_input, &capacity_record, sizeof(capacity_record), 0));
    }
    TEST_ASSERT_EQUAL(ESP_OK, jitter_task_start(s_input, s_output));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, jitter_task_start(s_input, s_output));
    const uint32_t generation = jitter_task_generation();
    send_frame(100, generation);
    send_frame(102, generation);
    send_frame(101, generation);
    send_frame(104, generation);
    receive_frame(100, false);
    receive_frame(101, false);
    receive_frame(102, false);
    receive_frame(103, true);
    receive_frame(104, false);

    jitter_task_reset();
    vTaskDelay(pdMS_TO_TICKS(30));
    static audio_frame_t frame;
    while (xMessageBufferReceive(s_output, &frame, sizeof(frame), 0) != 0)
    {
    }
    send_frame(105, generation); // Queued records from a previous connection must be ignored.
    send_frame(500, jitter_task_generation());
    receive_frame(500, false);

    /* Stop consuming: output fills, but ingress handling and reset must still progress. */
    send_frame(501, jitter_task_generation());
    send_frame(502, jitter_task_generation());
    vTaskDelay(pdMS_TO_TICKS(160));
    jitter_task_reset();
    vTaskDelay(pdMS_TO_TICKS(30));
    while (xMessageBufferReceive(s_output, &frame, sizeof(frame), 0) != 0)
    {
    }
    send_frame(900, jitter_task_generation());
    receive_frame(900, false);
    /* Worker and buffers remain alive until reboot, matching the playback lifecycle. */
}

void app_main(void)
{
    vTaskDelay(pdMS_TO_TICKS(2000));
    UNITY_BEGIN();
    RUN_TEST(test_real_message_buffers);
    UNITY_END();
}
