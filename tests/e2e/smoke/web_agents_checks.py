"""The page that lists AI agent conversations."""

from .web_harness import close_cdp_target, open_cdp_target


def run_agents_page_check(cdp, base_url, wait_until):
    target, sid = open_cdp_target(cdp)

    def wait(expression):
        wait_until(lambda: cdp.evaluate(expression, sid), f"Agents page timeout: {expression}")

    try:
        cdp.call("Emulation.setDeviceMetricsOverride",
                 {"width": 390, "height": 844, "deviceScaleFactor": 1, "mobile": True}, session_id=sid)
        # Turned off, the page says so in the middle of the screen and can turn it on.
        script = cdp.call("Page.addScriptToEvaluateOnNewDocument", {"source": """
          const real = window.fetch; let on = false;
          window.fetch = (url, options) => {
            if (url === '/api/settings' && options?.method === 'POST') {
              on = JSON.parse(options.body).agents === true;
              return Promise.resolve(new Response('{}'));
            }
            return on ? real(url, options)
              : Promise.resolve(new Response('{"error":"Turned off in the settings."}', { status: 403 }));
          };"""}, session_id=sid)["identifier"]
        cdp.call("Page.navigate", {"url": f"{base_url}/agents/"}, session_id=sid)
        wait("document.getElementById('off')?.checkVisibility() && !document.getElementById('filters').checkVisibility()")
        cdp.evaluate("document.getElementById('turnOn').click()", sid)
        wait("document.querySelectorAll('.session').length === 2 && !document.getElementById('off').checkVisibility()")
        cdp.call("Page.removeScriptToEvaluateOnNewDocument", {"identifier": script}, session_id=sid)
        # Another computer that never answers does not hold up the list of this one.
        script = cdp.call("Page.addScriptToEvaluateOnNewDocument", {"source": """
          localStorage.setItem('tr.agentHosts', 'https://silent.invalid');
          const real = window.fetch;
          window.fetch = (url, options) => (String(url).startsWith('https://silent') ? new Promise(() => {}) : real(url, options));"""},
                          session_id=sid)["identifier"]
        cdp.call("Page.navigate", {"url": f"{base_url}/agents/"}, session_id=sid)
        wait("document.querySelectorAll('.session').length === 2 && document.getElementById('reload').disabled")
        cdp.evaluate("localStorage.removeItem('tr.agentHosts')", sid)
        cdp.call("Page.removeScriptToEvaluateOnNewDocument", {"identifier": script}, session_id=sid)
        cdp.call("Page.navigate", {"url": f"{base_url}/agents/"}, session_id=sid)
        wait("document.querySelectorAll('.session').length === 2")
        cdp.evaluate("document.querySelector('.session').click()", sid)
        wait("document.querySelector('.message .text')?.textContent.startsWith('<img')")
        wait("!document.getElementById('older').disabled")
        cdp.evaluate("document.getElementById('older').click()", sid)
        wait("document.querySelectorAll('.message').length === 2")
        state = cdp.evaluate("""[
          document.querySelector('.message .text').textContent, document.getElementById('older').hidden,
          window.__bad === undefined, getComputedStyle(document.getElementById('list')).display,
          document.documentElement.scrollWidth <= innerWidth]""", sid)
        if state != ["older", True, True, "none", True]:
            raise RuntimeError(f"Agents page check failed: {state!r}")
        cdp.evaluate("document.getElementById('terminal').click()", sid)
        wait("document.querySelector('.xterm-rows')?.textContent.includes('red')")
        cdp.evaluate("document.querySelector('[data-key=enter]').click()", sid)
        wait("!document.getElementById('stop').hidden")
        cdp.evaluate("document.getElementById('terminal').click()", sid)
        wait("document.getElementById('term').hidden && !document.getElementById('scroll').hidden")
        cdp.evaluate("document.getElementById('toList').click()", sid)
        wait("getComputedStyle(document.getElementById('list')).display !== 'none'")
    finally:
        close_cdp_target(cdp, target, sid)
