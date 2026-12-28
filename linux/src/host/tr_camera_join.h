/* One camera frame arrives as JPEG parts over a lossy, unordered channel:
 * [0x22, seq u16, part, parts, width u16, height u16, bytes]; parts == 0 turns the camera off. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define TR_CAMERA_PART   16000u
#define TR_CAMERA_PARTS  64u
#define TR_CAMERA_HEADER 9u

typedef struct {
    uint8_t *data; /* TR_CAMERA_PART * TR_CAMERA_PARTS bytes */
    uint64_t got;
    size_t   len;
    uint16_t seq, width, height;
} tr_camera_join_t;

/* True when this part completes a frame of j->len bytes. */
static inline bool tr_camera_join(tr_camera_join_t *j, const uint8_t *msg, size_t len) {
    if (!j->data || len <= TR_CAMERA_HEADER) return false;
    unsigned part = msg[3], parts = msg[4];
    size_t n = len - TR_CAMERA_HEADER;
    if (part >= parts || parts > TR_CAMERA_PARTS || n > TR_CAMERA_PART ||
        (part + 1u < parts && n != TR_CAMERA_PART)) {
        return false;
    }
    uint16_t seq = (uint16_t)(msg[1] | msg[2] << 8);
    if (seq != j->seq) {
        j->seq = seq;
        j->got = 0;
    }
    j->width = (uint16_t)(msg[5] | msg[6] << 8);
    j->height = (uint16_t)(msg[7] | msg[8] << 8);
    memcpy(j->data + (size_t)part * TR_CAMERA_PART, msg + TR_CAMERA_HEADER, n);
    j->got |= 1ull << part;
    if (part + 1u == parts) j->len = (size_t)part * TR_CAMERA_PART + n;
    if (j->got != (parts == 64u ? ~0ull : (1ull << parts) - 1u)) return false;
    j->got = 0;
    return true;
}
