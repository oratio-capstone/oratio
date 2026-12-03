#include "jitter_task.h"
#include "freertos/task.h"

#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>

typedef struct
{
    int64_t at_us;
    bool reset;
    jitter_packet_t packet;
} event_t;

static event_t events[32];
static size_t event_count;
static size_t next_event;
static int64_t now_us;
static jmp_buf finished;
static void (*task_entry)(void *);
static bool fail_creation = true;
static uint8_t input_handle;
static uint8_t output_handle;
static audio_frame_t outputs[32];
static int64_t output_times[32];
static size_t output_count;
static size_t dropped;
static size_t yielded;

void host_log(const char *tag, const char *format, ...)
{
    (void)tag;
    (void)format;
}

int64_t esp_timer_get_time(void)
{
    return now_us;
}

BaseType_t xTaskCreatePinnedToCore(void (*entry)(void *), const char *name, uint32_t stack, void *argument,
                                   UBaseType_t priority, TaskHandle_t *handle, BaseType_t core)
{
    (void)name;
    (void)argument;
    assert(stack >= 3072 && priority > tskIDLE_PRIORITY && core == 1);
    if (fail_creation)
    {
        return 0;
    }
    task_entry = entry;
    *handle = &input_handle;
    return pdPASS;
}

size_t xMessageBufferReceive(MessageBufferHandle_t buffer, void *data, size_t size, TickType_t wait)
{
    assert(buffer == &input_handle && size == sizeof(jitter_packet_t));
    assert(wait <= 20);
    const int64_t deadline = now_us + (int64_t)wait * 1000;
    if (next_event < event_count && events[next_event].at_us <= deadline)
    {
        const event_t *event = &events[next_event++];
        now_us = event->at_us;
        if (event->reset)
        {
            jitter_task_reset();
            return 0;
        }
        memcpy(data, &event->packet, size);
        return size;
    }
    now_us = deadline;
    if (now_us >= 2300000)
    {
        longjmp(finished, 1);
    }
    return 0;
}

size_t xMessageBufferSend(MessageBufferHandle_t buffer, const void *data, size_t size, TickType_t wait)
{
    assert(buffer == &output_handle && size == sizeof(audio_frame_t) && wait == 0);
    if (now_us >= 190000 && now_us < 210000)
    {
        dropped++;
        return 0;
    }
    assert(output_count < 32);
    memcpy(&outputs[output_count], data, size);
    output_times[output_count++] = now_us;
    return size;
}

size_t host_next_message_length(MessageBufferHandle_t buffer)
{
    assert(buffer == &input_handle);
    return 0;
}

void vTaskDelay(TickType_t ticks)
{
    yielded++;
    now_us += (int64_t)ticks * 1000;
}

void vTaskSuspend(TaskHandle_t task)
{
    (void)task;
    assert(false);
}

UBaseType_t uxTaskGetStackHighWaterMark(TaskHandle_t task)
{
    (void)task;
    return 1024;
}

static void add_packet(int64_t at_us, uint16_t sequence, uint16_t sender, uint32_t generation)
{
    event_t *event = &events[event_count++];
    event->at_us = at_us;
    event->packet.arrival_us = at_us;
    event->packet.sender_id = sender;
    event->packet.generation = generation;
    event->packet.frame.sequence = sequence;
    event->packet.frame.length = AUDIO_SAMPLES_PER_FRAME;
    event->packet.frame.samples[0] = 123;
}

static void add_reset(int64_t at_us)
{
    events[event_count++] = (event_t){.at_us = at_us, .reset = true};
}

static void expect_output(int64_t at_us, uint16_t sequence, bool silence)
{
    for (size_t index = 0; index < output_count; index++)
    {
        if (output_times[index] == at_us)
        {
            assert(outputs[index].sequence == sequence);
            assert(outputs[index].length == AUDIO_SAMPLES_PER_FRAME);
            assert(outputs[index].samples[0] == (silence ? 0 : 123));
            return;
        }
    }
    assert(false);
}

int main(void)
{
    assert(jitter_task_start(NULL, &output_handle) == ESP_ERR_INVALID_ARG);
    assert(jitter_task_start(&input_handle, &input_handle) == ESP_ERR_INVALID_ARG);
    assert(jitter_task_start(&input_handle, &output_handle) == ESP_ERR_NO_MEM);
    fail_creation = false;
    assert(jitter_task_start(&input_handle, &output_handle) == ESP_OK);
    assert(jitter_task_start(&input_handle, &output_handle) == ESP_ERR_INVALID_STATE);
    add_packet(0, 100, 42, 0);
    add_packet(10000, 102, 42, 0);
    add_packet(20000, 101, 42, 0);
    add_packet(21000, 101, 42, 0);
    add_packet(22000, 101, 99, 0);
    add_reset(120000);
    add_packet(121000, 200, 42, 0);
    add_packet(130000, 500, 42, 1);
    add_packet(150000, 502, 42, 1);
    add_packet(240000, 503, 42, 1);
    add_reset(250000);
    for (int64_t index = 1; index <= JITTER_CAPACITY; index++)
    {
        add_packet(250000 + index * 1000, 504, 42, 1);
    }
    add_packet(260000, UINT16_MAX, 42, 2);
    add_packet(280000, 0, 42, 2);
    add_packet(300000, 1, 42, 2);
    if (setjmp(finished) == 0)
    {
        task_entry(NULL);
    }
    expect_output(60000, 100, false);
    expect_output(80000, 101, false);
    expect_output(100000, 102, false);
    expect_output(210000, 501, true);
    expect_output(230000, 502, false);
    expect_output(320000, UINT16_MAX, false);
    expect_output(340000, 0, false);
    expect_output(360000, 1, false);
    assert(dropped == 1 && jitter_task_generation() == 2);
    assert(yielded > 0);
    for (size_t index = 0; index < output_count; index++)
    {
        assert(output_times[index] < 400000);
        assert(outputs[index].sequence != 200 && outputs[index].sequence != 503 && outputs[index].sequence != 504);
    }
    puts("PASS: real task startup, ordering, silence, backpressure, reset generation, wrap, inactivity");
    return 0;
}
