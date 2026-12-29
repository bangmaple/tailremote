import { createVoice } from './voice.js';

const NAMES = { claude: 'Claude', codex: 'Codex', antigravity: 'Antigravity' };
const STATUS = { busy: 'Working', idle: 'Waiting', closed: 'Closed' };

/** "https://name[:port]" addresses of other computers, one per line. */
export function parseHosts(text, own = '') {
  return [...new Set(text.split(/\s+/).flatMap((line) => {
    try {
      const url = new URL(line);
      return url.protocol === 'https:' && url.origin !== own ? [url.origin] : [];
    } catch {
      return [];
    }
  }))];
}

/** A session is named by its id and, on another computer, that computer's address. */
export const keyOf = ({ id, host = '' }) => (host ? `${id}@${host}` : id);

const UUID = /^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/;

/** Another computer's reply is untrusted: its ids end up in request paths, so only known shapes pass. */
export function cleanReply(agents, sessions, host = '') {
  const installed = agents.filter((agent) => agent.installed && Object.hasOwn(NAMES, agent.id));
  return {
    agents: installed.map(({ id }) => id),
    profiles: installed.find(({ id }) => id === 'claude')?.profiles || [],
    sessions: sessions.filter(({ id, agent }) => UUID.test(id) && Object.hasOwn(NAMES, agent))
      .map((item) => ({ ...item, host })),
  };
}

/** Filters the sessions and groups them by folder, keeping the order of the host (newest first). */
export function groupSessions(sessions, { agent = '', status = '', text = '' } = {}) {
  const wanted = text.trim().toLowerCase();
  const groups = new Map();
  for (const session of sessions) {
    if (agent && session.agent !== agent) continue;
    if (status && (status === 'live') !== (session.status !== 'closed')) continue;
    if (wanted && !`${session.title}\n${session.cwd}`.toLowerCase().includes(wanted)) continue;
    const label = session.host ? `${new URL(session.host).hostname} · ${session.cwd}` : session.cwd;
    if (!groups.has(label)) groups.set(label, []);
    groups.get(label).push(session);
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

const KEYS = { left: '\x1b[D', right: '\x1b[C', esc: '\x1b', tab: '\t', backtab: '\x1b[Z', up: '\x1b[A', down: '\x1b[B', interrupt: '\x03', enter: '\r' };

/** Redraws the whole screen from one host snapshot. */
export function frame({ screen, x, y }) {
  return `\x1b[H\x1b[2J\x1b[3J${screen.replace(/\n$/, '').replace(/\n/g, '\x1b[0m\r\n')}\x1b[0m\x1b[${y + 1};${x + 1}H`;
}

async function request(path, body, host = '') {
  const headers = { 'X-TailRemote': '1' };
  const response = await fetch(host + path, body
    ? { signal: AbortSignal.timeout(15000), method: 'POST', headers: { ...headers, 'Content-Type': 'application/json' }, body: JSON.stringify(body) }
    : { signal: AbortSignal.timeout(15000), headers, cache: 'no-store' });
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
  let catalog = new Map(); // host -> { agents, profiles }
  let failed = [];
  let tabs = [];
  let started = null; // A new conversation is not in the list until the agent saves it.
  let term = null;
  let attached = '';
  let timer = 0;
  let last = '';
  let queue = Promise.resolve();

  const others = () => parseHosts(localStorage.getItem('tr.agentHosts') || '', location.origin);
  const lookup = (key) => sessions.find((item) => keyOf(item) === key) || (started && keyOf(started) === key ? started : null);
  const session = () => lookup(current);
  /** Calls a session route on the computer that has the session. */
  const api = (key, part, body) => {
    const [id, host = ''] = key.split('@');
    return request(`/api/agents/sessions/${encodeURIComponent(id)}/${part}`, body, host);
  };

  function say(text) {
    $('termState').textContent = text;
    $('termState').hidden = !text;
  }

  /** One request at a time, so that keys arrive in the order typed. */
  function send(body) {
    const id = attached;
    if (!id) return;
    queue = queue.then(() => api(id, 'terminal', body)).catch((error) => say(error.message));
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
      const state = await api(id, 'terminal');
      if (attached !== id) return;
      const next = frame(state);
      if (next !== last) term.write(next);
      last = next;
      say('');
    } catch (error) {
      if (attached !== id) return;
      say(error.message);
    }
    if (attached === id) timer = setTimeout(() => poll(id), document.hidden ? 3000 : 200);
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
      term.onData((input) => {
        // The Ctrl key of the row applies to the next letter.
        const ctrl = $('ctrl').getAttribute('aria-pressed') === 'true' && /^[a-z]$/i.test(input);
        $('ctrl').setAttribute('aria-pressed', 'false');
        send({ input: ctrl ? String.fromCharCode(input.toUpperCase().charCodeAt(0) - 64) : input });
      });
      new ResizeObserver(() => { if (attached) fit(); }).observe($('screen'));
    }
    term.reset();
    say('');
    fit();
    drawTitle();
    term.focus();
    poll(id);
  }

  async function startSession(body, host = '') {
    $('terminal').disabled = true;
    try {
      const { id } = await request('/api/agents/sessions', body, host);
      if (!UUID.test(id)) throw new Error('The computer sent a bad session id.');
      return keyOf({ id, host });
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
        link.href = `#${keyOf(session)}`;
        if (keyOf(session) === current) link.setAttribute('aria-current', 'true');
        link.append(element('strong', '', session.title), element('span', '',
          [NAMES[session.agent] || session.agent, STATUS[session.status], when(session.updated * 1000)].filter(Boolean).join(' · ')));
        return link;
      }),
    ]));
    if (loaded) {
      const problems = failed.join(' ');
      // Only this computer can be turned on from here, and only when no other one has something to show.
      const off = !sessions.length && /^Turned off/.test(problems);
      $('listState').textContent = problems || (sessions.length ? 'No match' : 'No conversations');
      $('off').hidden = !off;
      $('filters').hidden = off;
      $('listState').hidden = off || (!problems && groups.length > 0);
    }
  }

  function drawTabs() {
    $('tabs').hidden = tabs.length < 2;
    $('tabs').replaceChildren(...tabs.map((key) => {
      const tab = element('span', 'tab');
      const found = lookup(key);
      const link = element('a', '', [found?.host && new URL(found.host).hostname.split('.')[0], found?.title || 'Conversation']
        .filter(Boolean).join(': '));
      link.href = `#${key}`;
      if (key === current) link.setAttribute('aria-current', 'page');
      const close = element('button', '', '×');
      close.type = 'button';
      close.setAttribute('aria-label', `Close ${link.textContent}`);
      close.onclick = () => {
        tabs = tabs.filter((other) => other !== key);
        if (key === current) location.hash = tabs.at(-1) || '';
        drawTabs();
      };
      tab.append(link, close);
      return tab;
    }));
  }

  function drawTitle() {
    const found = session();
    $('title').textContent = found?.title || '';
    $('folder').textContent = found ? [found.host && new URL(found.host).hostname, found.cwd].filter(Boolean).join(' · ') : '';
    $('terminal').hidden = !found;
    $('terminal').textContent = attached ? 'Chat' : found?.terminal ? 'Terminal' : 'Resume';
    $('mic').hidden = !found?.terminal || found.agent !== 'claude';
    $('stop').hidden = !found?.terminal;
    $('composer').hidden = !found?.terminal || found.agent !== 'claude' || Boolean(attached);
    if (found && !attached && found.agent !== 'claude') $('terminal').textContent = 'Terminal';
  }

  /** Draws after every answer: a computer that is off takes 15 s to fail and must not hold up the others. */
  async function loadList() {
    $('reload').disabled = true;
    const hosts = ['', ...others()];
    const values = hosts.map((host) => catalog.get(host));
    const errors = [];
    await Promise.all(hosts.map(async (host, index) => {
      try {
        const [{ agents }, list] = await Promise.all([request('/api/agents', null, host), request('/api/agents/sessions', null, host)]);
        values[index] = cleanReply(agents, list.sessions, host);
      } catch (error) {
        values[index] = undefined;
        errors[index] = host ? `${new URL(host).hostname}: ${error.message}` : error.message;
      }
      if (!index) loaded = true;
      catalog = new Map(hosts.flatMap((name, i) => (values[i] ? [[name, values[i]]] : [])));
      failed = errors.filter(Boolean);
      sessions = [...catalog.values()].flatMap((value) => value.sessions).sort((x, y) => y.updated - x.updated);
      const local = catalog.get('');
      $('installed').textContent = (local?.agents || []).map((id) =>
        `${NAMES[id] || id}${id === 'claude' && local.profiles.length > 1 ? ` (${local.profiles.length} profiles)` : ''}`).join(', ');
      $('new').hidden = ![...catalog.values()].some(({ agents }) => agents.length);
      drawList();
      drawTitle();
      drawTabs();
    }));
    $('reload').disabled = false;
  }

  async function loadMessages(first) {
    const mine = generation;
    $('older').disabled = true;
    try {
      const messages = [];
      // Long stretches of tool output hold no messages, so look a few pages further.
      for (let i = 0; i < 5 && !messages.length && (first || before); i++) {
        const page = await api(current, `messages?before=${before}`);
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
    if (current !== location.hash.slice(1)) stopVoice();
    detach();
    current = location.hash.slice(1);
    generation++;
    before = 0;
    if (current && !tabs.includes(current)) tabs.push(current);
    drawTabs();
    document.body.classList.toggle('open', Boolean(current));
    $('messages').replaceChildren();
    $('older').hidden = true;
    $('chatState').hidden = false;
    $('chatState').textContent = current ? 'Loading' : 'Choose a conversation';
    drawList();
    drawTitle();
    // A new conversation has no saved history yet, and other agents have none that is read.
    if (current && ((started && current === keyOf(started)) || (session() && session().agent !== 'claude'))) {
      $('chatState').hidden = true;
      attach(current);
      return;
    }
    if (current && await loadMessages(true)) $('scroll').scrollTop = $('scroll').scrollHeight;
  }

  const voice = createVoice({
    language: () => $('language').value,
    say: (text, cancellable) => {
      $('voiceState').textContent = cancellable ? `${text} (tap to cancel)` : text;
      $('voiceState').hidden = !text;
    },
    send: (text) => api(current, 'message', { text }),
    poll: async () => {
      const id = current;
      const [{ messages }, { screen }] = await Promise.all([api(id, 'messages?before=0'), api(id, 'terminal')]);
      return { messages, screen };
    },
  });
  function stopVoice() {
    voice.stop();
    $('mic').setAttribute('aria-pressed', 'false');
    $('voiceState').hidden = true;
  }
  $('mic').onclick = () => {
    if (voice.on) { stopVoice(); return; }
    if (!voice.supported) {
      $('voiceState').textContent = "This browser has no speech recognition. Use the keyboard's dictation key.";
      $('voiceState').hidden = false;
      return;
    }
    $('mic').setAttribute('aria-pressed', 'true');
    voice.start();
  };
  $('voiceState').onclick = () => voice.cancel();
  $('language').value = localStorage.getItem('tr.voiceLanguage') || (navigator.language.startsWith('vi') ? 'vi-VN' : 'en-US');
  $('language').onchange = () => { localStorage.setItem('tr.voiceLanguage', $('language').value); stopVoice(); };
  // Inside a remote session the back arrow closes the layer instead of leaving the session.
  if (window.parent !== window) {
    document.querySelector('#list a.iconButton').onclick = (event) => {
      event.preventDefault();
      stopVoice();
      window.parent.postMessage('agents-close', location.origin);
    };
  }

  $('terminal').onclick = async () => {
    if (attached) {
      detach();
      if (started && current === keyOf(started)) await loadList();
      open();
      return;
    }
    const found = session();
    if (!found.terminal) {
      // The folder of a saved conversation belongs to every profile; the first one can resume it.
      const profile = catalog.get(found.host || '')?.profiles[0]?.dir;
      const id = await startSession({ profile, id: found.id, cwd: found.cwd }, found.host);
      if (!id) return;
      found.terminal = true;
    }
    if (current === keyOf(found)) attach(current);
  };
  $('stop').onclick = async () => {
    const found = session();
    if (!window.confirm(`Stop "${found.title}"? The agent ends now.`)) return;
    await api(keyOf(found), 'stop', {}).catch((error) => say(error.message));
    started = null;
    tabs = tabs.filter((key) => key !== keyOf(found));
    location.hash = '';
    loadList();
  };
  function chooseAgent() {
    const [agent, host] = $('agent').value.split('@');
    $('profileRow').hidden = agent !== 'claude';
    $('profile').replaceChildren(...(catalog.get(host)?.profiles || []).map(({ name, dir }) => new Option(name, dir)));
    $('folders').replaceChildren(...[...new Set(sessions.filter((item) => (item.host || '') === host).map(({ cwd }) => cwd))]
      .map((cwd) => new Option(cwd)));
  }

  $('new').onclick = () => {
    $('agent').replaceChildren(...[...catalog].flatMap(([host, { agents }]) => agents.map((agent) =>
      new Option(`${NAMES[agent] || agent}${host ? ` on ${new URL(host).hostname}` : ''}`, `${agent}@${host}`))));
    chooseAgent();
    $('start').returnValue = '';
    $('start').showModal();
  };
  $('agent').onchange = chooseAgent;
  $('start').onclose = async () => {
    if ($('start').returnValue !== 'start') return;
    const [agent, host] = $('agent').value.split('@');
    const cwd = $('cwd').value;
    const key = await startSession({ agent, profile: agent === 'claude' ? $('profile').value : '', cwd }, host);
    if (!key) return;
    started = { id: key.split('@')[0], host, title: 'New conversation', cwd, terminal: true, agent, status: 'idle' };
    location.hash = key;
  };
  $('hosts').onclick = () => {
    $('addresses').value = others().join('\n');
    $('computersHelp').textContent = `On each of them, turn on AI agents and add ${location.origin} under "AI agents on other computers".`;
    $('computers').returnValue = '';
    $('computers').showModal();
  };
  $('computers').onclose = () => {
    if ($('computers').returnValue !== 'save') return;
    localStorage.setItem('tr.agentHosts', parseHosts($('addresses').value, location.origin).join('\n'));
    loadList();
  };
  $('composer').onsubmit = async (event) => {
    event.preventDefault();
    const id = current;
    const button = $('composer').querySelector('button');
    button.disabled = true;
    $('sendState').textContent = '';
    try {
      await api(id, 'message', { text: $('message').value });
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
    if (event.target.id === 'ctrl') event.target.setAttribute('aria-pressed', String(event.target.getAttribute('aria-pressed') !== 'true'));
    if (event.target.id === 'onHost') api(attached, 'show', {}).then(() => say('Opened on the computer.')).catch((error) => say(error.message));
    else term.focus();
  };

  $('turnOn').onclick = async () => {
    $('turnOn').disabled = true;
    $('offState').textContent = '';
    try {
      await request('/api/settings', { agents: true });
      await loadList();
    } catch (error) {
      $('offState').textContent = error.message;
    } finally {
      $('turnOn').disabled = false;
    }
  };
  $('reload').onclick = () => { loadList(); if (current && !attached) open(); };
  $('older').onclick = () => loadMessages(false);
  $('search').oninput = drawList;
  $('status').onchange = drawList;
  window.addEventListener('hashchange', open);
  // A phone keyboard covers the page instead of resizing it, which would hide the keys below the terminal.
  window.visualViewport?.addEventListener('resize', () => {
    document.body.style.height = `${window.visualViewport.height}px`;
    window.scrollTo(0, 0);
  });
  loadList();
  open();
}

if (typeof document !== 'undefined' && document.getElementById('sessions')) start();
