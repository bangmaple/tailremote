"""AI control in the viewer and on the settings page, and the gamepad uplink, against a fake host."""

from .web_harness import close_cdp_target, open_cdp_target

# The input channel records what would go to the host, and the picture is 1600 x 1000 without a stream.
FAKE_RTC = """
  window.__sent = []; window.__pads = [];
  navigator.getGamepads = () => window.__pads;
  RTCPeerConnection.prototype.setRemoteDescription = () => Promise.resolve();
  Object.defineProperty(RTCPeerConnection.prototype, 'connectionState', { configurable: true, get: () => 'connected' });
  const create = RTCPeerConnection.prototype.createDataChannel;
  RTCPeerConnection.prototype.createDataChannel = function (label, options) {
    if (label !== 'input') return create.call(this, label, options);
    return { readyState: 'open', bufferedAmount: 0, addEventListener() {}, removeEventListener() {}, close() {},
      send(data) { if (typeof data !== 'string') window.__sent.push([...new Uint8Array(data.buffer || data, data.byteOffset || 0, data.byteLength)]); } };
  };
  Object.defineProperty(HTMLVideoElement.prototype, 'videoWidth', { configurable: true, get: () => 1600 });
  Object.defineProperty(HTMLVideoElement.prototype, 'videoHeight', { configurable: true, get: () => 1000 });
"""
KEYS = "window.__sent.filter((m) => m[0] === 5 || m[0] === 6).map((m) => [m[0], String.fromCharCode(...m.slice(4))])"
OPEN = "document.getElementById('aiDialog')?.open === true"


def run_ai_control_check(cdp, base_url, status_state, race_hooks, wait_until):
    previous = dict(status_state)
    status_state.clear()
    status_state.update(previous, platform="linux", codecs=["H264"], aiControl="ask", gamepad=True, update=None, displays=[{
        "id": "ai-disp", "name": "AI", "width": 1600, "height": 1000, "pixelWidth": 1600, "pixelHeight": 1000,
        "primary": True, "isVirtual": False}])
    session = {"id": "s1", "name": "<img src=x onerror=window.__bad=1>", "address": "100.0.0.2", "seconds": 5,
               "state": "waiting", "text": "", "x": None, "y": None, "stepSeconds": 0}
    posts = []
    race_hooks.update(ai={"mode": "ask", "session": None, "ask": None}, ai_posts=posts, devices={
        "can": ["sound", "input"], "devices": [{"address": "100.0.0.3", "name": "Phone", "seen": 1, "off": []}]})
    target, sid = open_cdp_target(cdp)

    def ev(expression):
        return cdp.evaluate(expression, sid)

    def wait(expression):
        wait_until(lambda: ev(expression), f"AI control timeout: {expression}")

    def expect(label, actual, wanted):
        if actual != wanted:
            raise RuntimeError(f"AI control check failed, {label}: {actual!r} != {wanted!r}")

    def key(name, code, number, text=""):
        for kind in ("keyDown", "keyUp"):
            cdp.call("Input.dispatchKeyEvent", {"type": kind, "key": name, "code": code, "windowsVirtualKeyCode": number,
                                                **({"text": text} if kind == "keyDown" and text else {})}, session_id=sid)

    def click(element):
        x, y = ev(f"(() => {{ const r = document.getElementById('{element}').getBoundingClientRect(); return [r.x + r.width / 2, r.y + r.height / 2]; }})()")
        for kind in ("mousePressed", "mouseReleased"):
            cdp.call("Input.dispatchMouseEvent", {"type": kind, "x": x, "y": y, "button": "left", "clickCount": 1}, session_id=sid)

    try:
        cdp.call("Emulation.setDeviceMetricsOverride",
                 {"width": 1200, "height": 900, "deviceScaleFactor": 1, "mobile": False}, session_id=sid)
        cdp.call("Page.addScriptToEvaluateOnNewDocument", {"source": FAKE_RTC}, session_id=sid)
        cdp.call("Page.navigate", {"url": f"{base_url}/display/ai-disp"}, session_id=sid)
        wait("Boolean(document.getElementById('aiDialog'))")
        ev("document.getElementById('connection').style.display = 'none';"
           "document.getElementById('screen').dispatchEvent(new Event('resize')); document.getElementById('stage').focus()")

        # A key is held when the question arrives.
        cdp.call("Input.dispatchKeyEvent", {"type": "keyDown", "key": "x", "code": "KeyX", "windowsVirtualKeyCode": 88}, session_id=sid)
        race_hooks["ai"]["session"] = session
        wait(OPEN)
        expect("held key released", ev(KEYS), [[5, "KeyX"], [6, "KeyX"]])
        expect("nothing preselected", ev("document.activeElement.id"), "aiDialog")
        ev("window.__sent.length = 0")
        key("Enter", "Enter", 13, "\r")
        key("Escape", "Escape", 27)
        key("a", "KeyA", 65, "a")
        key("Tab", "Tab", 9)
        expect("focus stays in the dialog", ev("document.activeElement.id"), "aiDeny")
        key("Enter", "Enter", 13, "\r")
        expect("Enter and Escape answer nothing", [ev(OPEN), posts], [True, []])
        expect("no keys reach the host", ev(KEYS), [])
        click("aiAllow")
        wait(f"!({OPEN})")
        expect("allow", posts[-1], {"do": "allow", "id": "s1"})
        expect("focus returns", ev("document.activeElement.id"), "stage")

        session.update(text="Opening the editor", x=0.25, y=0.5)
        wait("document.querySelector('#aiBar .aiStep').textContent === 'Opening the editor'")
        expect("host text stays text", ev("[document.querySelector('#aiBar .aiName').textContent, window.__bad === undefined]"),
               [session["name"], True])
        marker = """(() => { const m = document.getElementById('aiMarker').getBoundingClientRect();
          const v = document.getElementById('screen').getBoundingClientRect();
          return [Math.abs(m.x + m.width / 2 - (v.x + (v.width - 1) * 0.25)) < 1, Math.abs(m.y + m.height / 2 - (v.y + (v.height - 1) * 0.5)) < 1, v.y > 0]; })()"""
        expect("marker on the letterboxed picture", ev(marker), [True, True, True])

        click("aiPause")
        wait("document.getElementById('aiPause').getAttribute('aria-label') === 'Resume'")
        click("aiPause")
        wait("document.getElementById('aiPause').getAttribute('aria-label') === 'Pause'")
        expect("pause and resume", posts[-2:], [{"do": "pause"}, {"do": "resume"}])

        ev("window.__sent.length = 0; window.__pads = [{ index: 0, connected: true, mapping: 'standard', axes: [1, 1, 0, 0],"
           " buttons: Array.from({ length: 17 }, (_, i) => ({ pressed: i === 0, value: i === 7 ? 1 : 0 })) }];"
           "window.dispatchEvent(new Event('gamepadconnected'))")
        wait("window.__sent.some((m) => m[0] === 36)")
        expect("gamepad message", ev("window.__sent.find((m) => m[0] === 36)"),
               [36, 0, 1, 0x00, 0x10, 0, 255, 0xff, 0x7f, 0x01, 0x80, 0, 0, 0, 0])

        race_hooks["ai"]["ask"] = {"id": "q1", "text": "Delete <b>all</b>?", "seconds": 1}
        wait(OPEN)
        expect("question text", ev("document.getElementById('aiDialogText').textContent"), "Delete <b>all</b>?")
        expect("pad released for the dialog", ev("window.__sent.filter((m) => m[0] === 36).at(-1).slice(0, 3)"), [36, 0, 0])
        click("aiDeny")
        wait(f"!({OPEN})")
        expect("deny", posts[-1], {"do": "deny", "id": "q1"})

        click("aiStop")
        wait("document.getElementById('aiBar').hidden && document.getElementById('aiMarker').hidden")
        expect("stop", posts[-1], {"do": "stop"})

        race_hooks["ai"].update(mode="ask", log=[{"time": 1, "name": "bot", "address": "100.0.0.2", "event": "step", "text": "<i>hi</i>"}])
        cdp.call("Page.navigate", {"url": f"{base_url}/settings/"}, session_id=sid)
        wait("document.body.textContent.includes('Permissions per device') && document.body.textContent.includes('<i>hi</i>')")
        expect("no Linux cards", ev("document.body.textContent.includes('Picture limits')"), False)
        expect("switches from can", ev("document.querySelectorAll('[role=switch]').length"), 2)
        ev("document.querySelector('[role=switch]').click()")
        wait("document.querySelector('[role=switch]').getAttribute('aria-checked') === 'false'")
        expect("device switch", posts[-1], {"address": "100.0.0.3", "off": ["sound"]})
    finally:
        close_cdp_target(cdp, target, sid)
        for name in ("ai", "ai_posts", "devices"):
            race_hooks.pop(name, None)
        status_state.clear()
        status_state.update(previous)
