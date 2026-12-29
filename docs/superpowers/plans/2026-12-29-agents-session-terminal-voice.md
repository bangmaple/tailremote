# Agents in the session, shared terminal, voice: plan

Spec: `docs/superpowers/specs/2026-12-29-agents-session-terminal-voice-design.md`. Executed natively.

1. **Layer in the session.** `web/bottom-bar.js`: the `Agents` row opens `/agents/` in a same-origin frame
   over the picture; the page's back arrow posts `agents-close`. Only `/agents/` may be framed, by itself.
2. **Terminal.** `web/agents`: Ctrl (one-shot), left and right keys; poll every 200 ms while visible.
3. **Show on host.** `POST /api/agents/sessions/<id>/show` opens a host terminal attached to that tmux session.
4. **Voice.** `web/agents/voice.js`: recognition, send 2 s after speech ends through the `message` route (which
   refuses while Claude is asking, so voice cannot approve), read new replies aloud. Test `newReplies`, `asking`.
5. **Review** (remote terminal, framing), deploy, try on the VM.
6. **Phase B.** Check what the host's virtual display support allows, then design it.

## Review Focus
- A permission prompt answered by speech: must be impossible.
- The page framed by another site: must stay refused.
- Keys typed in the layer also reaching the remote desktop: must not happen.
- No speech recognition in the browser: say so, leave typing working.
