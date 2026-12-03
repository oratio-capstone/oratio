#include "playback.h"
#include "audio_common.h"
#include "audio_output.h"

#include <stdbool.h>
#include <stdint.h>

#include "esp_log.h"
#include "freertos/task.h"

static const char *TAG = "PLAYBACK";
// Volume multiplier for every frame sent to the speaker. Raise it if playback is too quiet.
// 1.0f = unchanged, 2.0f ~ +6 dB, 4.0f ~ +12 dB. Loud samples are clamped to the int16 range,
// so a high gain clips the peaks.
static const float PLAYBACK_GAIN = 2.0f;
// No frame for this long means nobody is talking: the status LED turns off.
static const uint32_t PLAYBACK_IDLE_MS = 100;

// Startup calls task_start once, after opening the driver. The caller retains
// the input buffer for this task's lifetime and supplies exactly one producer.
static TaskHandle_t s_task;

static void apply_gain(int16_t *samples, size_t sample_count)
{
    for (size_t i = 0; i < sample_count; i++)
    {
        float scaled = (float)samples[i] * PLAYBACK_GAIN;
        if (scaled > INT16_MAX)
        {
            scaled = INT16_MAX;
        }
        else if (scaled < INT16_MIN)
        {
            scaled = INT16_MIN;
        }
        samples[i] = (int16_t)scaled;
    }
}

static void playback_task(void *argument)
{
    MessageBufferHandle_t input = (MessageBufferHandle_t)argument;
    static audio_frame_t frame;
    uint32_t errors = 0;
    TickType_t last_log = xTaskGetTickCount();
    while (true)
    {
        // Wait at most PLAYBACK_IDLE_MS so the LED can turn off when the audio stops.
        const size_t received = xMessageBufferReceive(input, &frame, sizeof(frame), pdMS_TO_TICKS(PLAYBACK_IDLE_MS));
        // Messages contain the whole struct; length counts valid samples, not bytes.
        // Sequence is intentionally unused until packet reordering is introduced.
        const bool got_frame =
            received == sizeof(frame) && frame.length != 0 && frame.length <= AUDIO_SAMPLES_PER_FRAME;
        gpio_set_level(PLAYBACK_LED_GPIO, got_frame); // LED on = a valid frame came out of the buffer
        if (!got_frame)
        {
            if (received != 0) // 0 = idle (nobody talking), not an error
            {
                errors++;
            }
        }
        else
        {
            apply_gain(frame.samples, frame.length);
            if (audio_output_write(frame.samples, frame.length) != ESP_OK)
            {
                errors++;
            }
        }
        const TickType_t now = xTaskGetTickCount();
        if (errors != 0 && now - last_log >= pdMS_TO_TICKS(2000))
        {
            ESP_LOGW(TAG, "Rejected frames/write failures: %lu", (unsigned long)errors);
            errors = 0;
            last_log = now;
        }
    }
}

esp_err_t playback_task_start(MessageBufferHandle_t input)
{
    if (input == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_task != NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }
    gpio_reset_pin(PLAYBACK_LED_GPIO);
    gpio_set_direction(PLAYBACK_LED_GPIO, GPIO_MODE_OUTPUT); // starts low: LED off
    // The agreed core-1 affinity applies to S3; C3 has only core 0.
#if CONFIG_FREERTOS_UNICORE
    const BaseType_t core = 0;
#else
    const BaseType_t core = 1;
#endif
    return xTaskCreatePinnedToCore(playback_task, "playback", 3072, input,
                                  tskIDLE_PRIORITY + 2, &s_task, core) == pdPASS
               ? ESP_OK : ESP_ERR_NO_MEM;
}
