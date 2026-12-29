const BIN_GAMEPAD = 0x24;

// Standard mapping button index to XInput bit; 6 and 7 are the triggers.
const BUTTON_BITS = [0x1000, 0x2000, 0x4000, 0x8000, 0x0100, 0x0200, 0, 0, 0x0020, 0x0010, 0x0040, 0x0080, 0x0001, 0x0002, 0x0004, 0x0008, 0x0400];

/** Message 0x24. Without a pad it says that the pad went away. */
export function encodeGamepad(index, pad) {
  const bytes = new Uint8Array(15);
  const view = new DataView(bytes.buffer);
  bytes[0] = BIN_GAMEPAD;
  bytes[1] = index;
  if (!pad) return bytes;
  const clamp = (value, min) => Math.max(min, Math.min(1, Number(value) || 0));
  bytes[2] = 1;
  let buttons = 0;
  BUTTON_BITS.forEach((bit, i) => {
    if (pad.buttons[i]?.pressed) buttons |= bit;
  });
  view.setUint16(3, buttons, true);
  bytes[5] = Math.round(clamp(pad.buttons[6]?.value, 0) * 255);
  bytes[6] = Math.round(clamp(pad.buttons[7]?.value, 0) * 255);
  // Browsers say down is positive; XInput says up is.
  [1, -1, 1, -1].forEach((sign, axis) => view.setInt16(7 + axis * 2, Math.round(sign * clamp(pad.axes[axis], -1) * 32767), true));
  return bytes;
}

export function installGamepad({ getHost, getCurrent }) {
  const sent = new Map();
  let session = null;
  let paused = false;
  let timer = 0;

  const transmit = (data) => session?.sendInput({ type: 'gamepad', data }) ?? false;

  function release(index) {
    transmit(encodeGamepad(index));
    sent.delete(index);
  }

  function tick() {
    clearTimeout(timer);
    timer = 0;
    const current = getCurrent();
    // A new session starts without pads on the host.
    if (current !== session) {
      sent.clear();
      session = current;
    }
    const pads = [...(navigator.getGamepads?.() ?? [])].filter((pad) => pad?.connected && pad.mapping === 'standard' && pad.index < 4);
    const on = !paused && !document.hidden && getHost()?.gamepad === true && current?.pc?.connectionState === 'connected';
    for (const index of [...sent.keys()]) {
      if (!on || !pads.some((pad) => pad.index === index)) release(index);
    }
    if (on) {
      const now = performance.now();
      for (const pad of pads) {
        const bytes = encodeGamepad(pad.index, pad);
        const last = sent.get(pad.index);
        const age = last ? now - last.at : Infinity;
        if (age < 4 || (age < 1000 && bytes.every((byte, i) => byte === last.bytes[i]))) continue;
        if (transmit(bytes) !== false) sent.set(pad.index, { bytes, at: now });
      }
    }
    if (pads.length) timer = setTimeout(tick, on ? 4 : 250);
  }

  window.addEventListener('gamepadconnected', tick);
  window.addEventListener('gamepaddisconnected', tick);
  window.addEventListener('pagehide', () => [...sent.keys()].forEach(release));
  document.addEventListener('visibilitychange', tick);
  tick();
  return {
    pause(on) {
      paused = on;
      tick();
    },
  };
}
