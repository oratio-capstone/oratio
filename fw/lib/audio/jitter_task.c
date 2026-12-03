#include "jitter_task.h"

#include <stdatomic.h>
#include <string.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/task.h"

static const char *TAG = "JITTER";
static const int64_t SUMMARY_US = 2000000;
static TaskHandle_t s_task;
static MessageBufferHandle_t s_input;
static MessageBufferHandle_t s_output;
static atomic_uint_least32_t s_generation;
static jitter_buffer_t s_buffer;

void jitter_task_reset(void)
{
    atomic_fetch_add_explicit(&s_generation, 1, memory_order_relaxed);
}

uint32_t jitter_task_generation(void)
{
    return atomic_load_explicit(&s_generation, memory_order_relaxed);
}

static TickType_t receive_wait(int64_t now_us)
{
    int64_t wait_us = JITTER_FRAME_US;
    if (s_buffer.active)
    {
        const int64_t until_release = s_buffer.next_release_us - now_us;
        if (until_release < wait_us)
        {
            wait_us = until_release;
        }
    }
    if (wait_us <= 0)
    {
        return 0;
    }
    /* Round up to avoid a zero-tick polling loop near a deadline. */
    const int64_t tick_us = 1000000 / configTICK_RATE_HZ;
    return (TickType_t)((wait_us + tick_us - 1) / tick_us);
}

static void jitter_task(void *argument)
{
    (void)argument;
    static jitter_packet_t packet;
    static audio_frame_t frame;
    uint32_t generation = jitter_task_generation();
    uint32_t output_drops = 0;
    uint32_t stale = 0;
    size_t batch_size = 0;
    int64_t last_summary = esp_timer_get_time();
    while (true)
    {
        const size_t received =
            xMessageBufferReceive(s_input, &packet, sizeof(packet), receive_wait(esp_timer_get_time()));
        const uint32_t current_generation = jitter_task_generation();
        if (generation != current_generation)
        {
            jitter_buffer_reset(&s_buffer);
            generation = current_generation;
        }
        const int64_t now_us = esp_timer_get_time();
        if (received == sizeof(packet) && packet.generation == generation)
        {
            (void)jitter_buffer_push(&s_buffer, &packet, now_us);
        }
        else if (received != 0)
        {
            stale++;
        }
        else
        {
            /* IDF 5.4's length macro includes a trailing semicolon. */
            const size_t next_length = xMessageBufferNextLengthBytes(s_input);
            if (next_length > sizeof(packet))
            {
                /* Oversized messages stay queued. Stop instead of spinning forever. */
                ESP_LOGE(TAG, "Oversized ingress record; fix producer and reboot");
                vTaskSuspend(NULL);
            }
        }
        if (jitter_buffer_take(&s_buffer, now_us, &frame) == ESP_OK && generation == jitter_task_generation())
        {
            if (xMessageBufferSend(s_output, &frame, sizeof(frame), 0) != sizeof(frame))
            {
                output_drops++;
            }
        }
        if (now_us - last_summary >= SUMMARY_US)
        {
            const jitter_stats_t *stats = &s_buffer.stats;
            ESP_LOGI(TAG,
                     "accepted=%lu released=%lu silence=%lu late=%lu duplicate=%lu window=%lu other=%lu "
                     "invalid=%lu skipped=%lu resets=%lu output-drops=%lu stale=%lu stack-free=%lu B",
                     (unsigned long)stats->accepted, (unsigned long)stats->released, (unsigned long)stats->silence,
                     (unsigned long)stats->late, (unsigned long)stats->duplicate, (unsigned long)stats->outside_window,
                     (unsigned long)stats->other_sender, (unsigned long)stats->invalid, (unsigned long)stats->skipped,
                     (unsigned long)stats->resets, (unsigned long)output_drops, (unsigned long)stale,
                     (unsigned long)uxTaskGetStackHighWaterMark(NULL));
            memset(&s_buffer.stats, 0, sizeof(s_buffer.stats));
            output_drops = 0;
            stale = 0;
            last_summary = now_us;
        }
        /* A flooded input must still give lower-priority playback CPU time. */
        batch_size = received != 0 ? batch_size + 1 : 0;
        if (batch_size == JITTER_CAPACITY)
        {
            vTaskDelay(1);
            batch_size = 0;
        }
    }
}

esp_err_t jitter_task_start(MessageBufferHandle_t input, MessageBufferHandle_t output)
{
    if (input == NULL || output == NULL || input == output)
    {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_task != NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }
    s_input = input;
    s_output = output;
    const BaseType_t core = portNUM_PROCESSORS > 1 ? 1 : 0;
    return xTaskCreatePinnedToCore(jitter_task, "jitter", 4096, NULL, tskIDLE_PRIORITY + 3, &s_task, core) == pdPASS
               ? ESP_OK
               : ESP_ERR_NO_MEM;
}
