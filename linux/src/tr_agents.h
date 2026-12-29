#pragma once

#include "tr_json.h"

#include <stdbool.h>
#include <stdint.h>

/* Reads the AI agents and their saved sessions below a home folder. Never writes there.
 * Each writer adds one JSON value to jb. */
void tr_agents_write_list(tr_jb_t *jb, const char *home, const char *path);
void tr_agents_write_sessions(tr_jb_t *jb, const char *home);
/* `before` is the byte offset where the previous page began; 0 = newest. Returns 200, 400 or 404. */
int tr_agents_write_messages(tr_jb_t *jb, const char *home, const char *id, uint64_t before);
bool tr_agents_valid_id(const char *id);
