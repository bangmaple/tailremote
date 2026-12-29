const NAMES = { claude: 'Claude', codex: 'Codex', antigravity: 'Antigravity' };
const STATUS = { busy: 'Working', idle: 'Waiting', closed: 'Closed' };

/** Filters the sessions and groups them by folder, keeping the order of the host (newest first). */
export function groupSessions(sessions, { agent = '', status = '', text = '' } = {}) {
  const wanted = text.trim().toLowerCase();
  const groups = new Map();
  for (const session of sessions) {
    if (agent && session.agent !== agent) continue;
    if (status && (status === 'live') !== (session.status !== 'closed')) continue;
    if (wanted && !`${session.title}\n${session.cwd}`.toLowerCase().includes(wanted)) continue;
    if (!groups.has(session.cwd)) groups.set(session.cwd, []);
    groups.get(session.cwd).push(session);
  }
  return [...groups].map(([cwd, items]) => ({ cwd, sessions: items }));
}

function element(tag, className, text) {
  const node = document.createElement(tag);
  if (className) node.className = className;
  if (text) node.textContent = text;
  return node;
}

function when(value) {
  const date = new Date(value);
  return Number.isNaN(date.getTime()) ? '' : date.toLocaleString(undefined, { dateStyle: 'medium', timeStyle: 'short' });
}

/** Agent text is untrusted, so it only ever becomes text. */
export function messageView(message) {
  const view = element('article', `message ${message.role === 'user' ? 'user' : 'agent'}`);
  const tools = message.tools?.length ? `Used ${message.tools.join(', ')}` : '';
  view.append(element('p', 'meta', [message.role === 'user' ? 'You' : 'Agent', when(message.time), tools].filter(Boolean).join(' · ')));
  if (message.text) view.append(element('div', 'text', message.text));
  return view;
}

const KEYS = { esc: '\x1b', tab: '\t', backtab: '\x1b[Z', up: '\x1b[A', down: '\x1b[B', interrupt: '\x03', enter: '\r' };

/** Redraws the whole screen from one host snapshot. */
export function frame({ screen, x, y }) {
  return `\x1b[H\x1b[2J\x1b[3J${screen.replace(/\n$/, '').replace(/\n/g, '\x1b[0m\r\n')}\x1b[0m\x1b[${y + 1};${x + 1}H`;
}

async function request(path, body) {
  const headers = { 'X-TailRemote': '1' };
  const response = await fetch(path, body
    ? { method: 'POST', headers: { ...headers, 'Content-Type': 'application/json' }, body: JSON.stringify(body) }
    : { headers, cache: 'no-store' });
  const result = await response.json().catch(() => ({}));
  if (!response.ok) throw new Error(result.error || `The host answered ${response.status}.`);
  return result;
}

function start() {
  const $ = (id) => document.getElementById(id);
  let sessions = [];
  let loaded = false;
  let current = '';
  let before = 0;
  let generation = 0;
  let profiles = [];
  let started = null; // A new conversation is not in the list until the agent saves it.
  let term = null;
  let attached = '';
  let timer = 0;
  let last = '';
  let queue = Promise.resolve();

  const session = () => sessions.find(({ id }) => id === current) || (started?.id === current ? started : null);
  const route = (id, part) => `/api/agents/sessions/${encodeURIComponent(id)}/${part}`;

  function say(text) {
    $('termState').textContent = text;
    $('termState').hidden = !text;
  }

  /** One request at a time, so that keys arrive in the order typed. */
  function send(body) {
    const id = attached;
    if (!id) return;
    queue = queue.then(() => request(route(id, 'terminal'), body)).catch((error) => say(error.message));
  }

  function fit() {
    if (!term) return;
    const pen = document.createElement('canvas').getContext('2d');
    pen.font = `${term.options.fontSize}px monospace`;
    const box = $('screen').getBoundingClientRect();
    const cols = Math.max(20, Math.min(400, Math.floor(box.width / pen.measureText('W').width)));
    const rows = Math.max(5, Math.min(200, Math.floor(box.height / (term.options.fontSize * 1.25))));
    term.resize(cols, rows);
    last = '';
    send({ cols, rows });
  }

  async function poll(id) {
    try {
      await queue;
      const state = await request(route(id, 'terminal'));
      if (attached !== id) return;
      const next = frame(state);
      if (next !== last) term.write(next);
      last = next;
      say('');
    } catch (error) {
      if (attached !== id) return;
      say(error.message);
    }
    if (attached === id) timer = setTimeout(() => poll(id), document.hidden ? 3000 : 400);
  }

  function detach() {
    attached = '';
    clearTimeout(timer);
    $('term').hidden = true;
    $('scroll').hidden = false;
    drawTitle();
  }

  function attach(id) {
    attached = id;
    $('term').hidden = false;
    $('scroll').hidden = true;
    if (!term) {
      term = new window.Terminal({ fontSize: 12, scrollback: 0, theme: { background: '#09090b' } });
      term.open($('screen'));
      term.onData((input) => send({ input }));
      new ResizeObserver(() => { if (attached) fit(); }).observe($('screen'));
    }
    term.reset();
    say('');
    fit();
    drawTitle();
    term.focus();
    poll(id);
  }

  async function startSession(body) {
    $('terminal').disabled = true;
    try {
      return (await request('/api/agents/sessions', body)).id;
    } catch (error) {
      $('chatState').textContent = error.message;
      $('chatState').hidden = false;
      return '';
    } finally {
      $('terminal').disabled = false;
    }
  }

  function drawList() {
    const groups = groupSessions(sessions, { status: $('status').value, text: $('search').value });
    $('sessions').replaceChildren(...groups.flatMap(({ cwd, sessions: items }) => [
      element('h3', '', cwd),
      ...items.map((session) => {
        const link = element('a', 'session');
        link.href = `#${session.id}`;
        if (session.id === current) link.setAttribute('aria-current', 'true');
        link.append(element('strong', '', session.title), element('span', '',
          [NAMES[session.agent] || session.agent, STATUS[session.status], when(session.updated * 1000)].filter(Boolean).join(' · ')));
        return link;
      }),
    ]));
    if (loaded) $('listState').textContent = sessions.length ? 'No match' : 'No conversations on this computer';
    $('listState').hidden = loaded && groups.length > 0;
  }

  function drawTitle() {
    const found = session();
    $('title').textContent = found?.title || '';
    $('folder').textContent = found?.cwd || '';
    $('terminal').hidden = !found;
    $('terminal').textContent = attached ? 'Chat' : found?.terminal ? 'Terminal' : 'Resume';
    $('stop').hidden = !found?.terminal;
    $('composer').hidden = !found?.terminal || Boolean(attached);
  }

  async function loadList() {
    $('reload').disabled = true;
    try {
      const [{ agents }, list] = await Promise.all([request('/api/agents'), request('/api/agents/sessions')]);
      sessions = list.sessions;
      loaded = true;
      const found = agents.filter(({ installed }) => installed);
      const claude = found.find(({ id }) => id === 'claude');
      profiles = claude?.profiles || [];
      $('new').hidden = !profiles.length;
      $('installed').textContent = found.map(({ id, profiles }) =>
        `${NAMES[id] || id}${profiles?.length > 1 ? ` (${profiles.length} profiles)` : ''}`).join(', ');
      drawList();
      drawTitle();
    } catch (error) {
      loaded = false;
      sessions = [];
      drawList();
      $('listState').hidden = false;
      $('listState').textContent = error.message;
    } finally {
      $('reload').disabled = false;
    }
  }

  async function loadMessages(first) {
    const mine = generation;
    $('older').disabled = true;
    try {
      const messages = [];
      // Long stretches of tool output hold no messages, so look a few pages further.
      for (let i = 0; i < 5 && !messages.length && (first || before); i++) {
        const page = await request(`/api/agents/sessions/${encodeURIComponent(current)}/messages?before=${before}`);
        if (mine !== generation) return;
        messages.push(...page.messages);
        before = page.before;
        first = false;
      }
      const scroll = $('scroll');
      const fromEnd = scroll.scrollHeight - scroll.scrollTop;
      $('messages').prepend(...messages.map(messageView));
      $('older').hidden = !before;
      $('chatState').textContent = 'No messages';
      $('chatState').hidden = Boolean($('messages').childElementCount);
      scroll.scrollTop = scroll.scrollHeight - fromEnd;
      return true;
    } catch (error) {
      if (mine !== generation) return;
      $('chatState').textContent = error.message;
      $('chatState').hidden = false;
    } finally {
      if (mine === generation) $('older').disabled = false;
    }
  }

  async function open() {
    detach();
    current = location.hash.slice(1);
    generation++;
    before = 0;
    document.body.classList.toggle('open', Boolean(current));
    $('messages').replaceChildren();
    $('older').hidden = true;
    $('chatState').hidden = false;
    $('chatState').textContent = current ? 'Loading' : 'Choose a conversation';
    drawList();
    drawTitle();
    if (current && current === started?.id) {
      attach(current);
      return;
    }
    if (current && await loadMessages(true)) $('scroll').scrollTop = $('scroll').scrollHeight;
  }

  $('terminal').onclick = async () => {
    if (attached) {
      detach();
      if (current === started?.id) await loadList();
      open();
      return;
    }
    const found = session();
    if (!found.terminal) {
      // The folder of a saved conversation belongs to every profile; the first one can resume it.
      const id = await startSession({ profile: profiles[0]?.dir, id: found.id, cwd: found.cwd });
      if (!id) return;
      found.terminal = true;
    }
    if (current === found.id) attach(found.id);
  };
  $('stop').onclick = async () => {
    const found = session();
    if (!window.confirm(`Stop "${found.title}"? The agent ends now.`)) return;
    await request(route(found.id, 'stop'), {}).catch((error) => say(error.message));
    started = null;
    location.hash = '';
    loadList();
  };
  $('new').onclick = () => {
    $('profile').replaceChildren(...profiles.map(({ name, dir }) => new Option(name, dir)));
    $('folders').replaceChildren(...[...new Set(sessions.map(({ cwd }) => cwd))].map((cwd) => new Option(cwd)));
    $('start').returnValue = '';
    $('start').showModal();
  };
  $('start').onclose = async () => {
    if ($('start').returnValue !== 'start') return;
    const cwd = $('cwd').value;
    const id = await startSession({ profile: $('profile').value, cwd });
    if (!id) return;
    started = { id, title: 'New conversation', cwd, terminal: true, agent: 'claude', status: 'idle' };
    location.hash = id;
  };
  $('composer').onsubmit = async (event) => {
    event.preventDefault();
    const id = current;
    const button = $('composer').querySelector('button');
    button.disabled = true;
    $('sendState').textContent = '';
    try {
      await request(route(id, 'message'), { text: $('message').value });
      $('message').value = '';
      // The agent saves the message a moment after it gets it.
      setTimeout(() => { if (current === id && !attached) open(); }, 1500);
    } catch (error) {
      $('sendState').textContent = error.message;
    } finally {
      button.disabled = false;
    }
  };
  $('keys').onclick = (event) => {
    const key = event.target.dataset.key;
    if (key) send({ input: KEYS[key] });
  };

  $('reload').onclick = () => { loadList(); if (current && !attached) open(); };
  $('older').onclick = () => loadMessages(false);
  $('search').oninput = drawList;
  $('status').onchange = drawList;
  window.addEventListener('hashchange', open);
  loadList();
  open();
}

if (typeof document !== 'undefined' && document.getElementById('sessions')) start();
