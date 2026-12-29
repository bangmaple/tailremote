# AI agents in TailRemote: design

Status: draft, waiting for the owner's approval. No code exists yet.

## Goal

From a TailRemote client (web page, iOS, Android, desktop), see and control the
AI agents on several hosts at once: Claude Code (every profile), Codex and
Antigravity (`agy`). An MCP server gives other agents the same control.

## Decisions

- A live terminal exists only for sessions started or resumed from TailRemote.
  A session already running in an ordinary terminal shows its status and
  history. The user resumes it in TailRemote to get a terminal.
- Terminals run in tmux on a separate TailRemote socket. One mechanism covers
  all three agents, and it does not touch the user's own tmux.
- tmux starts outside the host service's control group, so that restarting the
  host does not end running agents.
- The first version supports Linux hosts only. Other hosts show no agent page.

## Security

A remote terminal can run any command on the host.

- The feature is off by default. It is turned on in the host's settings page.
- Only local and tailnet callers may use it. Direct Network callers get 403,
  as for `/api/settings`.
- Every route requires the `X-TailRemote` header, which forces a CORS preflight.
  The terminal stream also checks `Origin`.
- The client sends an agent name, profile, session id and folder, never a
  command line. The host checks each value and starts the program without a shell.
- Agents keep their normal permission prompts. TailRemote never adds a flag that
  skips them.
- The host logs who started, resumed or stopped a session, without its content.

## Host

Detection:

- Programs: `claude`, `codex` and `agy`, looked up in the user's login `PATH`.
- Claude profiles: folders `~/.claude` and `~/.claude-*` that hold Claude Code's
  own configuration. Look-alikes such as `.claude-mem` are left out.
- Profiles can share one session store through links. The store is resolved to
  its real path, so that each session is listed once.
- Live Claude sessions come from `sessions/*.json`, checked against the process.

Routes:

| Route | Purpose |
|---|---|
| `GET /api/agents` | Installed agents, versions and profiles |
| `GET /api/agents/sessions` | Sessions with title, folder, time and status |
| `GET /api/agents/sessions/<id>/messages` | Conversation history, in pages |
| `POST /api/agents/sessions` | Start or resume a session in tmux |
| `POST /api/agents/sessions/<id>/message` | Send a message to a TailRemote session |
| `POST /api/agents/sessions/<id>/stop` | Stop a TailRemote session |
| `GET /api/agents/sessions/<id>/terminal` | Live terminal stream |

Resuming a session that is still open elsewhere would make two programs write to
one conversation. The host refuses this and offers a fork where the agent
supports it.

## Client

- An Agents page lists the sessions of all saved hosts, grouped by host, with
  filters for agent, profile and status. Each host loads separately, so one that
  is offline does not block the others.
- A session opens in a tab with two views: Chat and Terminal. Several tabs, from
  different hosts, can be open together.
- The terminal uses xterm.js, shipped with the page and not loaded from a CDN.
- The iOS and Android home pages get an Agents entry that opens this page.
- The look follows the current bar: shadcn colours and Lucide icons.

## MCP server

A stdio program on the client computer that calls the same routes. Tools:
`list_hosts`, `list_agents`, `list_sessions`, `read_session`, `start_session`,
`send_message` and `stop_session`. Hosts come from a local configuration file.
Text read from a session is marked as untrusted.

## Order of work

1. Detection, session list and history, read only.
2. Start, resume, stop and live terminal, followed by a security review.
3. Chat, and tabs across several hosts.
4. MCP server.
5. Entries in the phone apps, tested on the simulator and the real iPhone.

## Tests

- Host: fake home folders with linked profiles, look-alike folders, broken
  session files, rejected ids and folders, and refusal of Direct Network callers.
- Terminal: start, type, resize, reconnect, and survival of a host restart.
- Page: browser suite with two fake hosts, one of them offline.

## To verify first

- Codex and Antigravity session storage. This computer has no saved Codex sessions.
- How each agent behaves when text is sent while it is busy or asking permission.
- How the page reaches several hosts, because each host has its own address and login.
- Whether the host's HTTP library can carry a two-way terminal stream.
