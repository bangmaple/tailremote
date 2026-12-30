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
 * Returns 200, 400 or 404. */
int tr_agents_write_messages(tr_jb_t *jb, const char *home, const char *id, const char *agent, uint64_t before, uint64_t seen);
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
