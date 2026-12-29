# Agents inside a remote session, shared terminal, voice: design

Status: draft, waiting for the owner's approval. No code exists yet.
Builds on `2026-12-29-ai-agents-design.md`.

## Intent

While viewing a remote session, open the host's Claude Code sessions from that
session's menu, see which are running, and type into them like a real terminal
while the host types into the same one. Talk to them hands-free.

## Not goals

- Taking over a session started in an ordinary terminal. It stays history only
  until it is resumed from TailRemote.
- Approving a permission prompt by voice.

## Approaches

| | What | Trade-off |
|---|---|---|
| A | Terminal layer over the remote picture, host window attached to the same tmux session | Readable on a phone, uses what exists |
| B | Virtual display on the host holding the Claude windows | Feels like a desktop, tiny text on a phone |
| C | A first, then B | **Owner's choice** |

## Phase A

1. **Menu.** The `More` menu of a session has `Agents`. It opens a layer over the
   picture; closing it returns to the session without reconnecting. If the host's
   switch is off, the layer says so and links to the host's settings.
2. **List.** Running sessions first, with title, folder and status. New and Resume
   as today.
3. **Terminal.** Full screen, keys go as typed, with a key row for Esc, Tab,
   Ctrl, arrows and Enter.
4. **Host window.** `Show on host` opens the host's terminal attached to the same
   tmux session, so both sides type into one program.
5. **Voice, hands-free.** A mic button starts it. Speech in Vietnamese or English
   is shown as text and sent 2 s after you stop talking; a tap cancels in that
   time. Claude's replies are read aloud; the mic pauses while they are. When
   Claude asks for permission, the client says so and waits for a tap.
   Uses the browser's and iOS's own recognition and speech.

## Phase B

A virtual display on the host that holds the terminal windows, chosen with the
existing display switcher. Gets its own design after A is in use.

## To verify first

- Speech recognition in an iOS home-screen web app and in the app's web view.
  It may be missing there; the iOS app would then use Apple's Speech framework
  and the web app would offer dictation from the keyboard.
- tmux sizing when a phone and a host window are attached at once.

## Owner's calls left open

- Audio goes to Apple or Google for recognition. The alternative, Whisper on the
  host's GPU, keeps it private and is more work.
