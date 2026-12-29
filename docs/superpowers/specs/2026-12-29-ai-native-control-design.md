# AI-native remote control: shared contract

Approved by the owner on 2026-12-29. Hosts: Linux, Windows, macOS. Viewers: web (also inside the Android app and
the iPhone/iPad app) and the Rust desktop client. Phones and tablets are viewers, not hosts.
Every part is built in parallel against this file. If the contract cannot work, stop and report. Do not change it alone.

## 1. AI control

An AI session is a normal WebRTC viewer session whose offer names an AI.

### Mode
`off` (default), `ask` (a person allows each AI session), `on`. Saved in the host's settings file.

`GET /api/status` gains `"aiControl": "off"|"ask"|"on"`. When the field is missing, the host does not support AI control
and the MCP server must refuse to connect.

### Offer
`POST /api/offer` with `"agent": "<name>"` (1 to 64 printable characters; anything else is 400) and a `clientId` that starts with `ai-`.
- Mode `off`: 403 `{"error":"AI control is turned off on this computer."}`
- Another `clientId` already has an AI session: 409 `{"error":"Another AI is using this computer."}`. The same `clientId` replaces its own session.
- An AI session never displaces a person. When no place is free: 409 `{"error":"Too many devices are connected."}`
- An AI session gets video only: no sound, microphone, camera, clipboard contents or gamepad.

### Session states
| State | Meaning | AI input |
|---|---|---|
| `waiting` | mode `ask`, nobody has allowed it yet | dropped |
| `active` | may act | accepted while a step is open |
| `yielding` | a person clicked, scrolled or typed in the last 3 s | dropped |
| `paused` | a person paused it | dropped |

While `waiting`, no video is sent either. A person moving the mouse does not cause `yielding`; the host drops a person's
plain mouse movement (0x01) while an AI step is open. Input at the computer itself is not detected.
When input becomes blocked, the host releases every key and button the AI holds.

### Routes
All need the header `X-TailRemote: 1`, else 403 `Native client only.`

`GET /api/ai` (person)
`{"mode":"on","session":null|{"id","name","address","seconds","state","text","x","y","stepSeconds"},"ask":null|{"id","text","seconds"}}`
`x` and `y` are 0..1 or null. With `?log=1` it also has `"log":[{"time":unix seconds,"name","address","event","text"}]`, the newest 200, oldest first.

`POST /api/ai` (person), one of:
- `{"mode":"off"|"ask"|"on"}`. Direct Network callers may only set `off`; else 403 `Tailnet access required.` Setting `off` ends the AI session. Changing `on` to `ask` puts a running session back to `waiting`.
- `{"do":"allow"|"deny","id":"<session id or ask id>"}`. `deny` on a waiting session ends it.
- `{"do":"pause"|"resume"}`
- `{"do":"stop"}`: ends the AI session and sets mode `off`, so the AI cannot come back by itself.

It answers with the same object as GET. Unknown or finished id: 404.

`POST /api/ai/step` (AI) `{"session","text" (1..200 characters),"x"?,"y"?}` returns `{"state"}`. When the state is `active`, the host logs the
text and accepts this session's input for the next 5 s. Otherwise nothing is logged and no input is accepted: the AI side tries again.
`POST /api/ai/ask` (AI) `{"session","text" (1..300)}` returns `{"id"}`. One open question at a time; a second one is 409. A session that nobody has allowed gets 403. While a question is open, a step answers `waiting` and no input passes.
`GET /api/ai/ask?id=` (AI) returns `{"answer":"pending"|"allow"|"deny"}`. After 120 s without an answer it is `deny`.

`stepSeconds` is the age of the last step in whole seconds, 0 if there was none.
When the host ends an AI session it first sends the data channel text `session-replaced`, then closes the connection. The AI side does not reconnect by itself after that.

The three AI routes check that the caller's address is the owner of that session, else 404. All text is untrusted: the host strips control
characters, viewers show it as plain text.

### Log
JSON lines, readable by the owner only, `ai-log.jsonl` beside the settings file, renamed to `ai-log.jsonl.1` at 1 MiB.
Events: `start allow deny step ask pause resume stop end`.

### On the host computer
The native panel shows the mode, the running AI session and a Stop button. A system notification says when an AI session starts (best effort).

## 2. Permissions per device

`GET /api/devices` returns `{"devices":[{"address","name","seen" (unix seconds),"off":[...]}]}`: devices that have connected, newest first, at most 64.
`POST /api/devices` `{"address","off":[...]}` returns the same object. A device that has anything off gets 403, so it cannot lift its own limits. Names in `off`: `sound input microphone camera clipboard files`.
Header as above. Direct Network callers get 403 `Tailnet access required.` All Direct Network viewers are one device with address `direct`.
What a device may not do is the union of the host's own switches (Linux) and its `off` list. A change works at once on open sessions.
A host lists only what it can enforce in `"can":[...]` beside `devices`.

## 3. Sharp picture when still (Linux only)

The macOS and Windows hosts already encode a still picture again shortly after motion; they stay as they are.
On Linux, when the captured picture has not changed for 200 ms, the host encodes the last picture again, at most 4 times at the normal frame pace,
then sends nothing until something changes. A new picture stops this at once. No keyframes, and no more than the session's bitrate.

## 4. Gamepad

Uplink message `0x24`, 15 bytes, little endian:
`[0x24, pad 0..3, flags (bit 0 = connected), buttons u16, lt u8, rt u8, lx i16, ly i16, rx i16, ry i16]`. Buttons use the XInput bits; up is positive.
`GET /api/status` gains `"gamepad": true` when the host can create a pad now. It counts as input: the input switch and per-device `input` block it.
A pad goes away with `flags` = 0, with its session, or when input is blocked. Linux: uinput, Xbox 360 identity. Windows: only when ViGEmBus is installed
already; never install a driver. macOS: `false`, because virtual pads need an Apple entitlement.

## 5. Viewers

- While connected, read `GET /api/ai` every 1 s when there is an AI session, else every 5 s. Skip it when `/api/status` has no `aiControl`.
- Bar while an AI session exists: name, current step, Pause/Resume, Stop. A marker shows the last `x`,`y` on the picture.
- Waiting session or question: a dialog with Allow and Deny, never preselected and never answered by Enter alone.
- Settings page: cards for AI control (mode, log) and devices. Each card appears only when its route exists, so the page also works on Windows and macOS hosts.
- App home pages (iOS, Android): while the app is open, a saved computer whose AI waits for an answer shows it with Allow and Deny.
- Gamepads: send on change and at most every 4 ms, plus once per second while connected.

## 6. MCP server for the desktop

`tailremote-gpui --mcp`: MCP over stdio, no window, on Linux, Windows and macOS. Hosts come from `~/.config/tailremote/mcp-hosts.json`, as in
`clients/mcp/tailremote_mcp.py`. Tools: `list_hosts host_status screenshot zoom click move drag scroll type key wait_for_change ask_person activity_log disconnect`.
- It connects on first use and calls `/api/ai/step` before each input. If the state is not `active` within 30 s, the tool returns the state as an error.
- `type` has `secret`: the step then says only how many characters are typed.
- Text or keys that match a short list of destructive commands need an allowed `/api/ai/ask` first. This is a guard against accidents, not a security boundary.
- Screen content is marked untrusted in every result.
- It never calls `POST /api/ai`, `/api/settings` or `/api/devices`.

## Known limits
A program in the owner's tailnet can pretend to be a person: the host only knows what the client says about itself. No push message when the app is closed.
