# TailRemote MCP servers

Two servers over stdio, for two different jobs. Both read the hosts from `~/.config/tailremote/mcp-hosts.json`
(or the file named by `$TAILREMOTE_HOSTS`):

```json
{"desktop": "https://desktop.example.ts.net:7443"}
```

A host in Direct Network mode takes its address with `/?token=...` behind it. Keep that file private.

## Screen control: `tailremote-gpui --mcp`

Sees and controls the screen of a host. It opens no window and runs on Linux, Windows and macOS.

```sh
cargo build --release --manifest-path clients/gpui/Cargo.toml
claude mcp add tailremote-screen -- /path/to/tailremote-gpui --mcp
```

The host needs AI control set to **ask** or **on**. It is off by default. In **ask** mode a person allows each session.
A person at the computer or at a viewer can pause or stop the AI at any time; while they click, scroll or type, the AI waits.

| Tool | What it does |
|---|---|
| `list_hosts`, `host_status` | Configured hosts; a host's status and connection numbers |
| `screenshot`, `zoom` | The screen (at most 1280 px wide unless `max_width` asks for more); a part of it at full detail |
| `click`, `move`, `drag`, `scroll` | Pointer input, in pixels of the last screenshot |
| `type`, `key` | Text; a key or combination such as `Ctrl+Shift+T` |
| `wait_for_change` | Waits until the screen changes, at most 60 s |
| `ask_person` | Asks a person to allow or deny something |
| `activity_log`, `disconnect` | The host's log of AI sessions; ends the session |

Input tools return a new screenshot unless `screenshot` is `false`. `type` with `secret: true` puts only the number of
characters in the host's log. Typed text or keys that look destructive (such as `rm -rf`) first need a person's yes. That
list is a guard against accidents, not a security boundary. What is on the screen is untrusted input for the AI.

## Agent sessions: `tailremote_mcp.py`

Lists, reads and drives the AI agent sessions on hosts. Python standard library only.

```sh
claude mcp add tailremote -- python3 /path/to/tailremote_mcp.py
```

Each host needs "AI agents" turned on in its settings and must be reached over the tailnet.
