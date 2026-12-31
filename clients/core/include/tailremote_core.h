/* The connection to a TailRemote host: video frames, sound and input. Requests, decoding and screens belong to the app. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct tr_core tr_core;

enum tr_core_event {
    TR_CORE_OPEN = 0,   /* the host takes input now */
    TR_CORE_CLOSED = 1, /* text: the reason, "session-replaced" when another client took the session; the last event */
    TR_CORE_VIDEO = 2,  /* one Annex B access unit; flag 0: packets before it were lost */
    TR_CORE_SOUND = 3,  /* 32-bit float samples, 48 kHz, two channels, interleaved */
    TR_CORE_TEXT = 4,   /* a text message of the host */
    TR_CORE_BINARY = 5, /* a binary message of the host */
};

enum tr_core_channel {
    TR_CORE_INPUT = 0,  /* reliable and in order: keys, buttons, text */
    TR_CORE_MOUSE = 1,  /* may be lost: movement */
    TR_CORE_MEDIA = 2,  /* may be lost: microphone */
    TR_CORE_CAMERA = 3, /* reliable and in order: camera */
};

/* Called on the connection's own thread: return quickly, and never call tr_core_close from it. data is valid during the call only. */
typedef void (*tr_core_handler)(void *user, int32_t event, const uint8_t *data, size_t length, int32_t flag);

/* host is "name:port", codec "H265" or "H264". Looks the name up, so not for the main thread. NULL: no way to the host. */
tr_core *tr_core_open(const char *host, const char *codec, tr_core_handler handler, void *user);
/* The offer for POST /api/offer. Valid until tr_core_close. */
const char *tr_core_offer(const tr_core *core);
/* Starts the connection with the host's answer. false: the answer is not usable. Call it once. */
bool tr_core_answer(tr_core *core, const char *sdp);
/* Any thread. Input and camera messages wait for the channel; the others are dropped while it is not open. */
void tr_core_send(tr_core *core, int32_t channel, const uint8_t *data, size_t length);
/* Microphone sound, 48 kHz, one channel, from one thread at a time. */
void tr_core_voice(tr_core *core, const float *samples, size_t count);
/* Bytes of camera pictures that still wait. */
size_t tr_core_camera_waiting(const tr_core *core);
/* Ends the connection. No event comes after it returns. */
void tr_core_close(tr_core *core);

#ifdef __cplusplus
}
#endif
