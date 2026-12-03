#pragma once

#include "jitter_buffer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/message_buffer.h"

#define JITTER_INPUT_BYTES (JITTER_CAPACITY * (sizeof(jitter_packet_t) + sizeof(configMESSAGE_BUFFER_LENGTH_TYPE)))
#define JITTER_OUTPUT_BYTES (sizeof(audio_frame_t) + sizeof(configMESSAGE_BUFFER_LENGTH_TYPE))

/* Start once from startup. Input has one network writer; output has one playback
 * reader. Buffers must be distinct and remain alive until reboot. Output records
 * remain audio_frame_t. Allocates only the task; caller owns both buffers.
 */
esp_err_t jitter_task_start(MessageBufferHandle_t input, MessageBufferHandle_t output);
/* Nonblocking cross-task reset. Tag received packets with the current generation.
 * Already submitted playback/DMA samples cannot be retracted.
 */
void jitter_task_reset(void);
uint32_t jitter_task_generation(void);
