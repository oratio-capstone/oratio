#if defined(APP_AUDIO_STREAM) && APP_AUDIO_STREAM
#include "audio_app.h"

#include <stdbool.h>

#include "audio_capture.h"
#include "audio_output.h"
#include "playback.h"
#include "jitter_task.h"
#include "network.h"
#include "esp_log.h"

#ifndef APP_JITTER_ENABLED
#define APP_JITTER_ENABLED 1
#endif

static const char *TAG = "AUDIO_APP";
static bool s_started;

esp_err_t audio_app_start(void)
{
    if (s_started)
    {
        return ESP_ERR_INVALID_STATE;
    }
    MessageBufferHandle_t capture = xMessageBufferCreate(NETWORK_CAPTURE_BUFFER_BYTES);
    MessageBufferHandle_t playback = xMessageBufferCreate(JITTER_OUTPUT_BYTES);
    MessageBufferHandle_t ingress = NULL;
    bool capture_opened = false;
    bool output_opened = false;
#if APP_JITTER_ENABLED
    ingress = xMessageBufferCreate(JITTER_INPUT_BYTES);
#endif
    esp_err_t result = ESP_ERR_NO_MEM;
    if (capture == NULL || playback == NULL || (APP_JITTER_ENABLED && ingress == NULL))
    {
        goto cleanup;
    }
    result = audio_capture_open();
    if (result != ESP_OK)
    {
        goto cleanup;
    }
    capture_opened = true;
    result = audio_output_open();
    if (result != ESP_OK)
    {
        goto cleanup;
    }
    output_opened = true;
    /* Even a partial mesh initialization cannot safely be repeated. */
    s_started = true;
    result = mesh_network_init();
    if (result != ESP_OK)
    {
        goto cleanup;
    }
    /* Mesh initialization has side effects; further failure requires a reboot. */
    result = playback_task_start(playback);
    if (result != ESP_OK)
    {
        goto cleanup;
    }
#if APP_JITTER_ENABLED
    result = jitter_task_start(ingress, playback);
    if (result == ESP_OK)
    {
        result = network_task_start_buffered(capture, ingress);
    }
#else
    result = network_task_start(capture, playback);
#endif
    if (result == ESP_OK)
    {
        result = audio_capture_task_start(capture);
    }
    if (result != ESP_OK)
    {
        /* Consumers still own their buffers and the I2S driver until reboot. */
        ESP_LOGE(TAG, "Startup failed after playback started: %s; reboot required", esp_err_to_name(result));
        return result;
    }
    ESP_LOGI(TAG, "PTT audio running; jitter=%d prefill=%d ms", APP_JITTER_ENABLED, JITTER_PREFILL_MS);
    return ESP_OK;

cleanup:
    if (output_opened)
    {
        (void)audio_output_close();
    }
    if (capture_opened)
    {
        (void)audio_capture_close();
    }
    if (ingress != NULL)
    {
        vMessageBufferDelete(ingress);
    }
    if (playback != NULL)
    {
        vMessageBufferDelete(playback);
    }
    if (capture != NULL)
    {
        vMessageBufferDelete(capture);
    }
    return result;
}
#endif
