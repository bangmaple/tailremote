import { icon } from './bottom-bar.js';
import { onLanguageChange, t } from './i18n.js';

const STATES = { waiting: 'aiControl.waiting', yielding: 'aiControl.yielding', paused: 'aiControl.paused', active: '' };

/** Keeps only what has the contract's shape; everything from the host is untrusted. */
export function readAi(data) {
  const text = (value) => (typeof value === 'string' ? value : '');
  const unit = (value) => (typeof value === 'number' && value >= 0 && value <= 1 ? value : null);
  const s = data?.session;
  const a = data?.ask;
  return {
    session: s && text(s.id)
      ? { id: s.id, name: text(s.name), address: text(s.address), state: text(s.state), text: text(s.text), x: unit(s.x), y: unit(s.y) }
      : null,
    ask: a && text(a.id) ? { id: a.id, text: text(a.text) } : null,
  };
}

/** What a person has to answer now, if anything. */
export function pendingQuestion(ai) {
  if (ai.session?.state === 'waiting') return { key: 'session:' + ai.session.id, id: ai.session.id, ask: false };
  return ai.ask ? { key: 'ask:' + ai.ask.id, id: ai.ask.id, ask: true } : null;
}

/** The inverse of input.js pointAt: 0..1 on the picture to page coordinates, or null when panned out of view. */
export function markerPosition(frame, viewport, x, y) {
  if (!frame || !viewport || x === null || y === null) return null;
  const left = frame.left + x * Math.max(1, frame.width - 1);
  const top = frame.top + y * Math.max(1, frame.height - 1);
  const inside = left >= viewport.left && left <= viewport.left + viewport.width &&
    top >= viewport.top && top <= viewport.top + viewport.height;
  return inside ? { left, top } : null;
}

async function request(body) {
  const response = await fetch('/api/ai', {
    method: body ? 'POST' : 'GET',
    cache: 'no-store',
    headers: { 'X-TailRemote': '1', ...(body && { 'Content-Type': 'application/json' }) },
    body: body && JSON.stringify(body),
    signal: AbortSignal.timeout?.(8000),
  });
  if (!response.ok) throw Object.assign(new Error('HTTP ' + response.status), { status: response.status });
  return readAi(await response.json());
}

export function installAiControl({ viewer, stage, zoom, input, getHost, getCurrent, showToast, onDialog }) {
  const element = (tag, props, ...children) => {
    const node = Object.assign(document.createElement(tag), props);
    node.append(...children);
    return node;
  };
  const marker = element('div', { id: 'aiMarker', hidden: true });
  marker.setAttribute('aria-hidden', 'true');
  const nameLine = element('div', { className: 'aiName' });
  const stepLine = element('div', { className: 'aiStep' });
  const pause = element('button', { type: 'button', id: 'aiPause' });
  const stopLabel = element('span');
  const stop = element('button', { type: 'button', id: 'aiStop' }, icon('square'), stopLabel);
  const bar = element('div', { id: 'aiBar', hidden: true }, icon('bot'), element('div', { className: 'aiInfo' }, nameLine, stepLine), pause, stop);
  bar.setAttribute('role', 'region');
  const title = element('h2', { id: 'aiDialogTitle' });
  const body = element('p', { id: 'aiDialogText' });
  const deny = element('button', { type: 'button', id: 'aiDeny' });
  const allow = element('button', { type: 'button', id: 'aiAllow' });
  const dialog = element('dialog', { id: 'aiDialog', tabIndex: -1 }, title, body, element('div', { className: 'aiActions' }, deny, allow));
  dialog.setAttribute('role', 'alertdialog');
  dialog.setAttribute('aria-labelledby', title.id);
  dialog.setAttribute('aria-describedby', body.id);
  viewer.append(marker, bar, dialog);

  let ai = readAi(null);
  let session = null;
  let shown = null;
  let previousFocus = null;
  let version = 0;
  let nextPoll = 0;
  let polling = false;
  let frameRequest = 0;

  const connected = () => {
    const current = getCurrent();
    return !document.hidden && getHost()?.aiControl !== undefined && current?.id && current.pc?.connectionState === 'connected'
      ? current
      : null;
  };

  function placeMarker() {
    frameRequest = 0;
    const s = ai.session;
    if (!s || s.state === 'waiting' || s.x === null || s.y === null) {
      marker.hidden = true;
      return;
    }
    const at = markerPosition(zoom.frame, zoom.viewport, s.x, s.y);
    marker.hidden = !at;
    if (at) {
      const origin = viewer.getBoundingClientRect();
      marker.style.transform = `translate(${at.left - origin.left}px, ${at.top - origin.top}px)`;
    }
    // Zoom, pan and scroll move the picture without an event.
    frameRequest = requestAnimationFrame(placeMarker);
  }

  function closeDialog() {
    if (!shown) return;
    shown = null;
    dialog.close();
    onDialog?.(false);
    const target = previousFocus?.isConnected && previousFocus !== document.body ? previousFocus : stage;
    previousFocus = null;
    target.focus({ preventScroll: true });
  }

  function fillDialog() {
    const s = ai.session;
    const name = s?.name || 'AI';
    title.textContent = shown.ask ? t('aiControl.askTitle', { name }) : t('aiControl.sessionTitle');
    body.textContent = shown.ask ? ai.ask.text : t('aiControl.sessionText', { address: s.address, name });
    deny.textContent = t('aiControl.deny');
    allow.textContent = t('aiControl.allow');
  }

  function renderDialog() {
    const question = pendingQuestion(ai);
    if (!question) return closeDialog();
    if (shown?.key === question.key) return fillDialog();
    if (shown) {
      // Reopened, so that a screen reader reads the new question.
      shown = question;
      dialog.close();
    } else {
      previousFocus = document.activeElement;
      shown = question;
      onDialog?.(true);
      input.releaseAll();
    }
    fillDialog();
    // A click or key meant for the remote computer must not answer a question that just appeared.
    deny.disabled = allow.disabled = true;
    setTimeout(() => {
      if (shown === question) deny.disabled = allow.disabled = false;
    }, 500);
    dialog.showModal();
    dialog.focus();
  }

  function render() {
    const s = ai.session;
    bar.hidden = !s;
    document.body.classList.toggle('ai-bar', Boolean(s));
    if (s) {
      const state = STATES[s.state] ? t(STATES[s.state]) : '';
      bar.setAttribute('aria-label', t('bar.aiControl'));
      nameLine.textContent = state ? `${s.name} · ${state}` : s.name;
      stepLine.textContent = s.text;
      stepLine.hidden = !s.text;
      const paused = s.state === 'paused';
      const label = t(paused ? 'aiControl.resume' : 'aiControl.pause');
      if (pause.getAttribute('aria-label') !== label) {
        pause.replaceChildren(icon(paused ? 'play' : 'pause'));
        pause.setAttribute('aria-label', label);
        pause.title = label;
      }
      pause.hidden = s.state === 'waiting';
      stopLabel.textContent = t('aiControl.stop');
    }
    renderDialog();
    if (!frameRequest) placeMarker();
  }

  function apply(next) {
    ai = next;
    render();
  }

  async function poll() {
    const current = connected();
    if (current !== session) {
      session = current;
      version++;
      nextPoll = 0;
      apply(readAi(null));
    }
    if (!current || polling || performance.now() < nextPoll) return;
    polling = true;
    const started = version;
    try {
      const next = await request();
      if (started === version) apply(next);
    } catch (error) {
      // A lost packet keeps the last picture of things; a refusal does not.
      if (started === version && error.status) apply(readAi(null));
    } finally {
      polling = false;
      nextPoll = performance.now() + (ai.session ? 950 : 4950);
    }
  }

  async function send(change) {
    const current = session;
    version++;
    try {
      const next = await request(change);
      if (session !== current) return;
      version++;
      apply(next);
    } catch (error) {
      if (session !== current) return;
      deny.disabled = allow.disabled = false;
      nextPoll = 0;
      // 404: it ended or was answered elsewhere; the next read shows that.
      if (error.status !== 404) showToast(t('aiControl.failed'), 4000);
    }
  }

  const answer = (verdict) => {
    if (!shown) return;
    deny.disabled = allow.disabled = true;
    send({ do: verdict, id: shown.id });
  };
  deny.onclick = () => answer('deny');
  allow.onclick = () => answer('allow');
  const control = (action) => (event) => {
    send({ do: action() });
    if (event.detail > 0) stage.focus({ preventScroll: true });
  };
  pause.onclick = control(() => (ai.session?.state === 'paused' ? 'resume' : 'pause'));
  stop.onclick = control(() => 'stop');

  // While the question is open no key reaches the remote computer, and Enter and Escape answer nothing.
  const guard = (event) => {
    if (!shown) return;
    event.stopImmediatePropagation();
    if (event.key === 'Enter' || event.key === 'Escape') event.preventDefault();
  };
  window.addEventListener('keydown', guard, true);
  window.addEventListener('keyup', guard, true);
  dialog.addEventListener('cancel', (event) => event.preventDefault());
  dialog.addEventListener('close', () => {
    // Closed by the browser, not by an answer: ask again at the next read.
    if (!dialog.open && shown) {
      shown = null;
      onDialog?.(false);
    }
  });

  setInterval(poll, 250);
  document.addEventListener('visibilitychange', poll);
  onLanguageChange(render);
}
