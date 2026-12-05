#pragma once
#include "FreeRTOS.h"
typedef void *MessageBufferHandle_t;
MessageBufferHandle_t xMessageBufferCreate(size_t capacity);
void vMessageBufferDelete(MessageBufferHandle_t buffer);
size_t xMessageBufferReceive(MessageBufferHandle_t buffer, void *data, size_t size, TickType_t wait);
size_t xMessageBufferSend(MessageBufferHandle_t buffer, const void *data, size_t size, TickType_t wait);
size_t host_next_message_length(MessageBufferHandle_t buffer);
/* Match the statement-like macro in the pinned IDF 5.4 headers. */
#define xMessageBufferNextLengthBytes(buffer) host_next_message_length(buffer);
