#pragma once

#include "tr_input.h"
#include "tr_json.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* AI control: the mode, the one AI session, its steps and questions, and the log. */
typedef enum { TR_AI_OFF, TR_AI_ASK, TR_AI_ON } tr_ai_mode_t;
typedef enum { TR_AI_WAITING, TR_AI_ACTIVE, TR_AI_YIELDING, TR_AI_PAUSED, TR_AI_NONE } tr_ai_state_t;

#define TR_AI_NAME_CAP 257

void tr_ai_load(void);
tr_ai_mode_t tr_ai_mode(void);
const char *tr_ai_mode_name(tr_ai_mode_t mode);
bool tr_ai_parse_mode(const char *text, tr_ai_mode_t *out);
/* Saves the mode. The caller ends the running session when the mode is off. */
bool tr_ai_set_mode(tr_ai_mode_t mode);

/* Untrusted text: false when it is not UTF-8, is empty or has more than max_chars characters.
 * With `printable`, a control character is an error; otherwise it is removed. */
bool tr_ai_text(const char *in, size_t max_chars, bool printable, char *out, size_t cap);

void tr_ai_start(const char *session_id, const char *name, const char *address, tr_input_t *input);
/* Call before the session's input context is destroyed. No effect for another session. */
void tr_ai_end(const char *session_id);
bool tr_ai_session_id(char *out, size_t cap);
tr_ai_state_t tr_ai_state(void);
const char *tr_ai_state_name(tr_ai_state_t state);
bool tr_ai_is_owner(const char *session_id, const char *address);
bool tr_ai_waiting(const char *session_id);

/* True when the input may be injected now; then call tr_ai_input_end() after injecting it. */
bool tr_ai_input_begin(const char *session_id);
void tr_ai_input_end(void);
/* A person clicked, scrolled or typed. */
void tr_ai_person_input(void);
bool tr_ai_step_open(void);
/* Releases every key and button the AI holds and closes the step. */
void tr_ai_release(void);

/* Returns the state; the step is open and logged only when it is TR_AI_ACTIVE. x and y may be NULL. */
tr_ai_state_t tr_ai_step(const char *text, const double *x, const double *y);
/* False when a question is already open. */
bool tr_ai_ask(const char *text, char *id, size_t cap);
/* "pending", "allow" or "deny"; NULL for an unknown id. */
const char *tr_ai_answer(const char *id);
/* Allow or deny the waiting session or the open question. 0 = unknown id, 1 = done, 2 = end the session. */
int tr_ai_decide(const char *id, bool allow);
bool tr_ai_pause(bool paused);
/* Logs the person's Stop, then sets the mode off. */
bool tr_ai_stop(void);

/* The GET /api/ai object. */
void tr_ai_write(tr_jb_t *jb, bool with_log);

/* Tests only: moves the clock forward. */
void tr_ai_advance_clock(uint64_t ms);
