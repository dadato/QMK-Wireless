#include "ring_buffer.h"

#include <stddef.h>

void ring_buffer_init(ring_buffer_t *rb, uint8_t *storage, uint16_t capacity)
{
    if (rb == NULL || storage == NULL || capacity <= 1u) {
        return;
    }
    rb->buffer = storage;
    rb->capacity = capacity;
    rb->head = 0u;
    rb->tail = 0u;
    rb->count = 0u;
    rb->overflow_count = 0u;
}

void ring_buffer_reset(ring_buffer_t *rb)
{
    if (rb == NULL) {
        return;
    }
    rb->head = 0u;
    rb->tail = 0u;
    rb->count = 0u;
}

bool ring_buffer_push(ring_buffer_t *rb, uint8_t byte)
{
    if (rb == NULL || rb->buffer == NULL) {
        return false;
    }
    if (rb->count >= rb->capacity) {
        ++rb->overflow_count;
        return false;
    }
    rb->buffer[rb->head] = byte;
    rb->head = (uint16_t)((rb->head + 1u) % rb->capacity);
    ++rb->count;
    return true;
}

bool ring_buffer_pop(ring_buffer_t *rb, uint8_t *out_byte)
{
    if (rb == NULL || out_byte == NULL || rb->buffer == NULL) {
        return false;
    }
    if (rb->count == 0u) {
        return false;
    }
    *out_byte = rb->buffer[rb->tail];
    rb->tail = (uint16_t)((rb->tail + 1u) % rb->capacity);
    --rb->count;
    return true;
}

bool ring_buffer_peek(const ring_buffer_t *rb, uint8_t *out_byte)
{
    if (rb == NULL || out_byte == NULL || rb->buffer == NULL) {
        return false;
    }
    if (rb->count == 0u) {
        return false;
    }
    *out_byte = rb->buffer[rb->tail];
    return true;
}

uint16_t ring_buffer_count(const ring_buffer_t *rb)
{
    return (rb == NULL) ? 0u : rb->count;
}

bool ring_buffer_is_empty(const ring_buffer_t *rb)
{
    return (rb == NULL) || (rb->count == 0u);
}

bool ring_buffer_is_full(const ring_buffer_t *rb)
{
    return (rb != NULL) && (rb->count >= rb->capacity);
}
