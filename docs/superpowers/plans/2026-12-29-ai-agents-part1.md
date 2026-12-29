# AI Agents Part 1 (read only) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Show the installed AI agents, and the Claude sessions with their history, of one Linux host in the TailRemote page.

**Architecture:** `tr_agents.c` reads the user's home folder and knows nothing about HTTP, so tests can point it at a fake home. `tr_host_agents.c` holds the routes and access checks. A separate page, `web/agents/`, shows the result.

**Tech Stack:** C (existing `tr_json`, `tailhttp`), plain JavaScript modules, React for the settings switch that already exists in `clients/settings-web`.

**Spec:** `docs/superpowers/specs/2026-12-29-ai-agents-design.md`

## Global Constraints

- Linux hosts only. Off by default.
- Local and tailnet callers only; Direct Network callers get 403 `Tailnet access required.`
- Every agent route requires the `X-TailRemote` header, else 403 `Native client only.`
- No new dependencies. No agent program is started with a shell.
- This part never writes to an agent's files.
- Codex and Antigravity are detected only. Their session formats are unverified, because this computer has no saved sessions.
- One history page reads at most 4 MiB from the file and returns at most 50 messages of at most 16 KiB text each. Session files of 1.1 GB exist.

## Review Focus

- A 1 GB session file: listing and opening it stay fast, because only its end is read.
- A session file being written while it is read: a half-written last line is skipped.
- Profiles that link to one store: each session appears once.
- A session id such as `../../x`, or a session file that is a link out of the store: refused.
- A stale `sessions/*.json` whose process has ended, or whose pid was reused: shown as not running.

---

### Task 1: Agent and session reader

**Files:**
- Create: `linux/src/tr_agents.h`, `linux/src/tr_agents.c`
- Modify: `linux/CMakeLists.txt`
- Test: `linux/tests/test_agents.c`

**Interfaces (produces):**

```c
/* Each writes one JSON value into jb. home is the user's home folder, path a PATH-style list. */
void tr_agents_write_list(tr_jb_t *jb, const char *home, const char *path);
void tr_agents_write_sessions(tr_jb_t *jb, const char *home);
/* before = byte offset where the previous page began; 0 = newest. Returns 200, 400 or 404. */
int tr_agents_write_messages(tr_jb_t *jb, const char *home, const char *id, uint64_t before);
bool tr_agents_valid_id(const char *id);   /* lower-case UUID, 36 characters */
```

- List: `{"agents":[{"id":"claude","installed":true,"profiles":[{"name":"default","dir":".claude"}]},{"id":"codex",...},{"id":"antigravity",...}]}`. Programs: `claude`, `codex`, `agy`.
- A profile is a folder `.claude` or `.claude-*` that holds both `settings.json` and a `projects` folder, and also `history.jsonl` or `.credentials.json`. Only the existence of these files is checked. The name is the part after `.claude-`.
- Sessions: `{"sessions":[{"id","agent":"claude","title","cwd","updated","status"}]}`, newest first, at most 500. `status` is `busy`, `idle` or `closed`. The title comes from the last `custom-title`, else the last `ai-title`, else the folder name, read from the last 1 MiB.
- Messages: `{"messages":[{"role","text","tools":[names],"time"}],"before":N}`, oldest first; `before` is 0 at the start of the file. Records with `isSidechain`, thinking blocks and tool results are left out.
- A session is live when `/proc/<pid>/stat` start time equals `procStart` in its `sessions/*.json`.

- [ ] **Step 1: Write failing tests** in a temporary home: two profiles linked to one store give one session; `.claude-mem` without history is no profile; `tr_agents_valid_id("../../x")` is false; a linked session file gives 404; a half line at the end is skipped; a custom title wins over an ai title; paging through 120 messages returns each exactly once; a dead pid gives `closed`; a sparse 1 GB file opens in under one second.
- [ ] **Step 2: Run** `ctest -R test_agents`. Expected: build fails, functions missing.
- [ ] **Step 3: Implement.** Open session files with `O_NOFOLLOW` below the resolved store. A single line longer than the 4 MiB window is skipped, and paging continues before it.
- [ ] **Step 4: Run** `ctest -R test_agents`. Expected: PASS.
- [ ] **Step 5: Commit.**

### Task 2: Setting and routes

**Files:**
- Modify: `linux/src/tr_settings.h`, `linux/src/tr_settings.c`, `linux/src/host/tr_host_settings.c`, `linux/src/host/tr_host_http.c`, `linux/src/host/tr_host_internal.h`
- Create: `linux/src/host/tr_host_agents.c`
- Modify: `clients/settings-web/src` (one switch), then rebuild `web/settings`
- Test: `linux/tests/test_peers_auth.c`, the existing settings test

**Interfaces:**
- Consumes: Task 1.
- Produces: `bool agents` in `tr_server_settings_t`, JSON key `"agents"`, default false; `void tr_host_handle_agents(tr_host_t *host, tailhttp_conn_t *conn, const tailhttp_req_t *req)`; `GET /api/agents`, `GET /api/agents/sessions`, `GET /api/agents/sessions/<id>/messages?before=N`.

- [ ] **Step 1: Write failing tests:** default is off and gives 403 `Turned off in the host's settings.`; on gives 200; missing header gives 403; Direct Network gives 403 even when on; bad id gives 400; POST to these routes gives 404; the setting survives save and load.
- [ ] **Step 2: Run them.** Expected: FAIL.
- [ ] **Step 3: Implement.** Check order: Direct Network, header, setting. Replies carry `Cache-Control: no-store`.
- [ ] **Step 4: Add the switch** "AI agents" with the text "Viewers can read the AI agent conversations on this computer." Rebuild the page.
- [ ] **Step 5: Run all host tests.** Expected: 100% pass.
- [ ] **Step 6: Commit.**

### Task 3: Agents page

**Files:**
- Create: `web/agents/index.html`, `web/agents/agents.js`, `web/agents/agents.css`
- Modify: `web/bottom-bar.js` (an "AI agents" row, shown when `/api/agents` answers 200), `web/i18n.js` and the 8 packs in `web/i18n`
- Test: `tests/agents.test.mjs`, a check in `tests/web_smoke.py`

**Interfaces:**
- Consumes: Task 2 routes.
- Produces: `groupSessions(sessions, { agent, status, text })` and `messageView(message)` exported from `agents.js`.

- [ ] **Step 1: Write failing tests** for filtering, and that message text containing `<img onerror>` is shown as text.
- [ ] **Step 2: Implement.** Insert all agent text with `textContent`. Include loading, empty, turned-off and error states, "Load older", shadcn colours and Lucide icons.
- [ ] **Step 3: Run** `node --test tests/*.test.mjs` and the browser suite. Expected: PASS.
- [ ] **Step 4: Commit.**

### Task 4: Review and delivery

- [ ] **Step 1:** Security review of the branch by a fresh reviewer (sonnet, high), then fix the findings.
- [ ] **Step 2:** Run all host, page and browser tests once.
- [ ] **Step 3:** Try it in the Fedora VM, then on the iPhone simulator and the real iPhone.
- [ ] **Step 4:** Push to the fork. Installing on the live host drops open sessions, so ask the owner first.
