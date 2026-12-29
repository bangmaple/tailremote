#pragma once

#include "tr_json.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Reads the AI agents and their saved sessions below a home folder. Never writes there.
 * Each writer adds one JSON value to jb. */
void tr_agents_write_list(tr_jb_t *jb, const char *home, const char *path);
void tr_agents_write_sessions(tr_jb_t *jb, const char *home);
/* `before` is the byte offset where the previous page began; 0 = newest. Returns 200, 400 or 404. */
int tr_agents_write_messages(tr_jb_t *jb, const char *home, const char *id, uint64_t before);
bool tr_agents_valid_id(const char *id);
bool tr_agents_has_profile(const char *home, const char *dir);
bool tr_agents_find_program(const char *program, const char *path, char *out, size_t cap);
/* A Claude Code process has this session open. */
bool tr_agents_is_live(const char *home, const char *id);
/* Ends the programs that have this session open and waits for them, up to 8 s. True = none is left.
 * `profile` gets the profile of the ended program, or stays as it was. */
bool tr_agents_end_live(const char *home, const char *id, char *profile, size_t cap);
/* Gives a saved conversation another title. Returns 200, 400, 404 or 500. */
int tr_agents_rename(const char *home, const char *id, const char *title);
/* The file of a saved conversation, or false. */
bool tr_agents_file(const char *home, const char *id, char *out, size_t cap);
/* Moves a saved conversation to the desktop's trash. 409 while a program has it open. */
int tr_agents_delete(const char *home, const char *id);

/* Terminals: tmux sessions on a socket of their own, each named after its conversation.
 * `id` NULL = new conversation, else resume it; `take_over` first ends the program that has it open. Writes the id used to `out` (37 bytes).
 * Returns 200, 400, 404, 409 (open in another program) or 500.
 * `agent` is "claude", "codex" or "antigravity"; only Claude has profiles and can resume. */
int tr_agents_term_start(const char *home, const char *path, const char *agent, const char *profile, const char *id,
                         bool take_over, const char *cwd, char *out);
bool tr_agents_term_exists(const char *id);
/* One line per terminal: id, agent, start time and folder, tab separated. */
void tr_agents_term_list(char *out, size_t cap);
/* Adds {"screen","x","y","cols","rows"}; `screen` keeps the colour escapes. */
int tr_agents_term_screen(tr_jb_t *jb, const char *id);
/* `text` is what a terminal would send: keys, pastes and control bytes. */
int tr_agents_term_input(const char *id, const char *text);
/* A chat message, then Enter. 409 while the agent asks something: Enter would answer it. */
int tr_agents_term_message(const char *id, const char *text);
int tr_agents_term_resize(const char *id, int cols, int rows);
int tr_agents_term_show(const char *id);
int tr_agents_term_stop(const char *id);
