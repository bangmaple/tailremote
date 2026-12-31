#pragma once

#include "tr_json.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define TR_AGENTS_MIRROR "--agents-mirror"
#define TR_AGENTS_ASK "--agents-ask"

/* Reads the AI agents and their saved sessions below a home folder. Never writes there.
 * Each writer adds one JSON value to jb. */
void tr_agents_write_list(tr_jb_t *jb, const char *home, const char *path);
void tr_agents_write_sessions(tr_jb_t *jb, const char *home);
/* `before` is the byte offset where the previous page began; 0 = newest. `seen` is the "size" of the last answer:
 * nothing new since then leaves out "messages". `agent` names a subagent of that conversation; "" = none.
 * `chain` is the "chain" of the newer page, so that rewound messages stay out; "" = newest page.
 * Besides "user" and "assistant" a role can be "done" (a turn ended after "ms") or "retry" (a request failed).
 * "queue" holds the messages that the agent has not read yet.
 * Returns 200, 400 or 404. */
int tr_agents_write_messages(tr_jb_t *jb, const char *home, const char *id, const char *agent, uint64_t before, uint64_t seen,
                             const char *chain);
/* The n-th picture that a tool gave back in the record that starts at "at". The caller frees data. */
int tr_agents_read_picture(const char *home, const char *id, const char *agent, uint64_t at, int n, unsigned char **data, size_t *size,
                           const char **type);
/* The tool calls of the messages whose "at" are in the comma separated list: {"tools":[{"name","text","cut"}]}. */
int tr_agents_write_tools(tr_jb_t *jb, const char *home, const char *id, const char *agent, const char *at);
/* The subagents that work now: {"agents":[{"id","title","model","effort","context","window"}]}. */
int tr_agents_write_subagents(tr_jb_t *jb, const char *home, const char *id);
/* Adds "text" and "cut": the command, else every argument. */
void tr_agents_put_tool_text(tr_jb_t *jb, const char *tool, const tr_jv_t *input);
bool tr_agents_valid_id(const char *id);
bool tr_agents_has_profile(const char *home, const char *dir);
bool tr_agents_find_program(const char *program, const char *path, char *out, size_t cap);
/* The Claude Code process that has this session open, or 0.
 * `status` (may be NULL) gets "busy", "idle", "waiting" (it asks something) or "closed". */
pid_t tr_agents_live(const char *home, const char *id, const char **status);
/* Whether an idle session still runs a command in the background. */
bool tr_agents_has_shell(const char *home, const char *id);
/* What Claude Code calls the running session, else its folder. False when it is not running. */
bool tr_agents_live_name(const char *home, const char *id, char *out, size_t cap);
/* Gives a saved conversation another title. Returns 200, 400, 404 or 500. */
int tr_agents_rename(const char *home, const char *id, const char *title);
/* The file of a saved conversation, or false. */
bool tr_agents_file(const char *home, const char *id, char *out, size_t cap);
/* Moves a saved conversation to the desktop's trash. 409 while a program has it open. */
int tr_agents_delete(const char *home, const char *id);

/* Terminals: tmux sessions on a socket of their own, each named after its conversation.
 * `id` NULL = new conversation, else resume it. Writes the id used to `out` (37 bytes).
 * Returns 200, 400, 404, 409 (open in another program) or 500.
 * `agent` is "claude", "codex" or "antigravity"; only Claude has profiles and can resume. */
int tr_agents_term_start(const char *home, const char *path, const char *agent, const char *profile, const char *id,
                         const char *cwd, char *out);
bool tr_agents_term_exists(const char *id);
/* One line per terminal: id, agent, start time and folder, tab separated. */
void tr_agents_term_list(char *out, size_t cap);
/* Adds {"screen","x","y","cols","rows"}; `screen` keeps the colour escapes. An agent in a window of its own is
 * mirrored while someone looks; 500 = that window cannot be read. */
int tr_agents_term_screen(tr_jb_t *jb, const char *home, const char *id);
/* `text` is what a terminal would send: keys, pastes and control bytes. */
int tr_agents_term_input(const char *home, const char *id, const char *text);
/* The process behind that mirror: prints what `pid` writes to its terminal, until nobody looks. */
int tr_agents_mirror(pid_t pid);
/* A chat message, then Enter. 409 while the agent asks something: Enter would answer it.
 * An agent outside these terminals gets it in its own window; 500 = that window cannot be reached. */
int tr_agents_term_message(const char *home, const char *id, const char *text);
/* A Claude Code command such as "/model opus". 400 = not one line that starts with "/". */
int tr_agents_term_command(const char *home, const char *id, const char *text);
/* Goes back to before a message, through Claude Code's own /rewind menu. `newer` = the texts of all later messages.
 * `choice` "" adds {"choices":[label]} and leaves everything as it is; else that choice is made.
 * 404 = the menu does not list it, 409 = the agent is not idle, 500 = the menu did not answer. */
int tr_agents_term_rewind(tr_jb_t *jb, const char *home, const char *id, const char *text, const tr_jv_t *newer, const char *choice);
/* Ends the agent and goes on with the same conversation in the same place under another profile.
 * 409 = not idle, 400 = it could not go on there, so it was not ended, 500 = it did not end or start. */
int tr_agents_term_switch(const char *home, const char *path, const char *id, const char *profile);
/* Adds {"line","question","choices"}, read from the agent's screen: what it says about its work now, such as
 * "Thinking… (12s)", and the text and numbered choices ({"key","label"}) of a dialog that is open there. */
int tr_agents_term_working(tr_jb_t *jb, const char *home, const char *id);
/* Runs argv without a shell; true on exit status 0. `input` (may be NULL) stays open until `until` is in the output. */
bool tr_agents_run(char *const argv[], const char *input, const char *until, char *out, size_t cap);
/* Adds what the running session can be set to: {"profile","commands","models","config","plugins","mcp"}. */
int tr_agents_write_choices(tr_jb_t *jb, const char *home, const char *path, const char *id);
/* Turns a plugin on or off in the profile of a running session, which then loads its plugins again. */
int tr_agents_set_plugin(const char *home, const char *path, const char *id, const char *plugin, const char *scope, bool on);
/* The profile folder a running agent uses, such as ".claude-work". False when it is not one in the home folder. */
bool tr_agents_profile_of(const char *home, pid_t agent, char *out, size_t cap);
int tr_agents_term_resize(const char *id, int cols, int rows);
int tr_agents_term_show(const char *id);
int tr_agents_term_stop(const char *id);

/* A PermissionRequest hook of Claude Code: puts the question on stdin up for the phone apps and prints their answer.
 * Prints nothing once it was answered on this computer. */
int tr_agents_ask(const char *home);
/* Adds {"key","asks":[{"id","session","name","tool","text","cut"}]}, or "questions" for AskUserQuestion.
 * False and nothing added when `seen` is the current key. */
bool tr_agents_write_asks(tr_jb_t *jb, const char *seen);
/* {"allow":bool,"answers":{question: label}}. Returns 200, 400, 404, 409 (answered already) or 500. */
int tr_agents_answer(const char *id, const tr_jv_t *body);
/* The running Android emulators. */
void tr_agents_write_devices(tr_jb_t *jb);
/* The H.264 video of an emulator's screen from a position on, after waiting for something new. The caller frees out:
 * the next position (8 bytes), width and height (2 each), 1 when it starts over (4), then whole pictures. */
int tr_agents_read_video(const char *id, uint64_t from, int wait_ms, uint8_t **out, size_t *size);
/* {touch: [[0 down, 1 move or 2 up, x, y], ...]} with 0 to 10000 across the screen, {key} or {text}. */
int tr_agents_device_input(const char *id, const tr_jv_t *body);

