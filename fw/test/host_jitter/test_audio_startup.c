#include "audio_app.h"
#include "audio_capture.h"
#include "audio_output.h"
#include "playback.h"
#include "jitter_task.h"
#include "network.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

static int fail_step;
static uint8_t buffers[3];
static size_t allocations;
static size_t live_buffers;
static bool capture_owned;
static bool output_owned;
static bool playback_running;

const char *esp_err_to_name(esp_err_t error)
{
    (void)error;
    return "injected failure";
}

void host_log(const char *tag, const char *format, ...)
{
    (void)tag;
    (void)format;
}

MessageBufferHandle_t xMessageBufferCreate(size_t capacity)
{
    assert(capacity > 0 && allocations < 3);
    allocations++;
    if ((int)allocations == fail_step)
    {
        return NULL;
    }
    live_buffers++;
    return &buffers[allocations - 1];
}

void vMessageBufferDelete(MessageBufferHandle_t buffer)
{
    assert(buffer != NULL && live_buffers > 0 && !playback_running);
    live_buffers--;
}

esp_err_t audio_capture_open(void)
{
    if (fail_step == 4)
    {
        return ESP_ERR_INVALID_STATE; // An existing owner must not be closed by cleanup.
    }
    capture_owned = true;
    return ESP_OK;
}

esp_err_t audio_output_open(void)
{
    if (fail_step == 5)
    {
        return ESP_ERR_INVALID_STATE;
    }
    output_owned = true;
    return ESP_OK;
}

esp_err_t audio_capture_close(void)
{
    assert(capture_owned && !playback_running);
    capture_owned = false;
    return ESP_OK;
}

esp_err_t audio_output_close(void)
{
    assert(output_owned && !playback_running);
    output_owned = false;
    return ESP_OK;
}

esp_err_t mesh_network_init(void)
{
    assert(capture_owned && output_owned);
    return fail_step == 6 ? ESP_FAIL : ESP_OK;
}

esp_err_t playback_task_start(MessageBufferHandle_t input)
{
    assert(input == &buffers[1]);
    if (fail_step == 7)
    {
        return ESP_ERR_NO_MEM;
    }
    playback_running = true;
    return ESP_OK;
}

esp_err_t jitter_task_start(MessageBufferHandle_t input, MessageBufferHandle_t output)
{
    assert(playback_running && input == &buffers[2] && output == &buffers[1]);
    return fail_step == 8 ? ESP_ERR_NO_MEM : ESP_OK;
}

esp_err_t network_task_start_buffered(MessageBufferHandle_t capture, MessageBufferHandle_t ingress)
{
    assert(playback_running && capture == &buffers[0] && ingress == &buffers[2]);
    return fail_step == 9 ? ESP_ERR_NO_MEM : ESP_OK;
}

esp_err_t audio_capture_task_start(MessageBufferHandle_t output)
{
    assert(playback_running && output == &buffers[0]);
    return fail_step == 10 ? ESP_ERR_NO_MEM : ESP_OK;
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    fail_step = atoi(argv[1]);
    const esp_err_t result = audio_app_start();
    assert((result == ESP_OK) == (fail_step == 0));
    if (fail_step > 0 && fail_step <= 7)
    {
        assert(live_buffers == 0 && !capture_owned && !output_owned);
    }
    else
    {
        assert(live_buffers == 3 && capture_owned && output_owned && playback_running);
    }
    if (fail_step == 0 || fail_step >= 6)
    {
        assert(audio_app_start() == ESP_ERR_INVALID_STATE);
        assert(allocations == 3);
    }
    return 0;
}
