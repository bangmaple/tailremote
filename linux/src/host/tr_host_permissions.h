#pragma once

#include "tr_json.h"

#include <stdbool.h>

#define TR_DEVICES_MAX 64

/* The devices that have connected and what each of them may not do (TR_OFF_*). */
void tr_devices_load(void);
void tr_devices_seen(const char *address, const char *name);
unsigned tr_devices_off(const char *address);
/* False for an address that has never connected, or when the file cannot be saved. */
bool tr_devices_set(const char *address, unsigned off);
/* The GET /api/devices object. */
void tr_devices_write(tr_jb_t *jb);
