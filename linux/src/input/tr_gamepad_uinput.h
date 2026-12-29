#pragma once

#include <linux/input.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TR_GAMEPAD_COUNT 4
#define TR_GAMEPAD_MSG_LEN 15
#define TR_GAMEPAD_EVENTS 20

/* One viewer's virtual Xbox 360 pads. All zero means none. */
typedef struct {
    int fd1[TR_GAMEPAD_COUNT]; /* file descriptor + 1 */
} tr_gamepads_t;

bool tr_gamepad_available(void);
/* Events for the state in a valid 0x24 message; returns how many, or 0 for an invalid message. */
size_t tr_gamepad_events(const uint8_t *msg, size_t len, struct input_event out[TR_GAMEPAD_EVENTS]);
void tr_gamepads_message(tr_gamepads_t *pads, const uint8_t *msg, size_t len);
void tr_gamepads_close(tr_gamepads_t *pads);
