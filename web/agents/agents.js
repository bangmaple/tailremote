import { extractClipboardData, readClipboardPayload } from '../clipboard-data.js';
import { createVoice } from './voice.js';

const NAMES = { claude: 'Claude', codex: 'Codex', antigravity: 'Antigravity' };
const STATUS = { busy: 'Working', idle: 'Waiting', waiting: 'Asking', closed: 'Closed' };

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
    sessions: sessions.filter(({ id, agent, title, cwd }) => UUID.test(id) && Object.hasOwn(NAMES, agent) && typeof title === 'string' && typeof cwd === 'string')
      .map((item) => ({ ...item, host })),
  };
}

/** Filters the sessions and groups them: running ones first, then by day (the list is newest first). */
export function groupSessions(sessions, { status = '', text = '' } = {}, now = Date.now()) {
  const wanted = text.trim().toLowerCase();
  const today = new Date(now).setHours(0, 0, 0, 0) / 1000;
  const groups = { Running: [], Today: [], Yesterday: [], 'Last 7 days': [], Older: [] };
  for (const session of sessions) {
    if (status && (status === 'live') !== (session.status !== 'closed')) continue;
    if (wanted && !`${session.title}\n${session.cwd}`.toLowerCase().includes(wanted)) continue;
    const { updated } = session;
    groups[session.status !== 'closed' ? 'Running' : updated >= today ? 'Today' : updated >= today - 86400 ? 'Yesterday'
      : updated >= today - 6 * 86400 ? 'Last 7 days' : 'Older'].push(session);
  }
  // Working agents write all the time; by date they would keep changing places under the finger.
  groups.Running.sort((x, y) => x.title.localeCompare(y.title) || x.id.localeCompare(y.id));
  return Object.entries(groups).filter(([, items]) => items.length).map(([label, items]) => ({ label, sessions: items }));
}

const tokens = (n) => (n >= 1e6 ? `${Number((n / 1e6).toFixed(1))}M` : `${Math.round(n / 1000)}k`);

/** "Opus 5.6, high effort, context 312k of 1M (31%)", as far as the host knows it. */
export function detail({ model, effort, context, window: most } = {}) {
  const used = context > 0 ? `context ${tokens(context)}${most > 0 ? ` of ${tokens(most)} (${Math.round((100 * context) / most)}%)` : ''}` : '';
  return [typeof model === 'string' && model, typeof effort === 'string' && effort && `${effort} effort`, used].filter(Boolean).join(', ');
}

/** Agents read files by path, so a message names them. */
export const withFiles = (text, paths) => (paths.length
  ? `${text.trim() ? `${text.trim()}\n\n` : ''}Attached files:\n${paths.map((path) => `- ${path}`).join('\n')}` : text);

/** Joins agent messages that only used tools, which can be dozens in a row. */
export function mergeTools(messages) {
  const merged = [];
  for (const message of messages) {
    const last = merged.at(-1);
    const tools = message.tools || [];
    const at = tools.length && Number.isSafeInteger(message.at) ? [message.at] : [];
    if (last && !last.text && !message.text && last.role !== 'user' && message.role !== 'user') {
      last.tools = [...last.tools, ...tools];
      last.at = [...last.at, ...at];
    } else merged.push({ ...message, tools, at });
  }
  return merged;
}

const shortFolder = (cwd) => cwd.replace(/^(\/var)?\/(home|Users)\/[^/]+/, '~');

function element(tag, className, text) {
  const node = document.createElement(tag);
  if (className) node.className = className;
  if (text) node.textContent = text;
  return node;
}

/** "5 min", then the time of today, then the date. */
function when(value) {
  const date = new Date(value);
  if (Number.isNaN(date.getTime())) return '';
  const minutes = Math.floor((Date.now() - date) / 60000);
  if (minutes < 60) return minutes < 1 ? 'Now' : `${minutes} min`;
  const day = date.toDateString() === new Date().toDateString();
  return date.toLocaleString(undefined, day ? { timeStyle: 'short' } : { month: 'short', day: 'numeric' });
}

/** `code`, **bold** and [name](https://...) inside one line. */
function inline(node, text) {
  for (const part of text.split(/(`[^`\n]+`|\*\*[^*\n]+\*\*|\[[^[\]\n]+\]\(https?:\/\/[^\s)]+\))/)) {
    const link = /^\[(.+)\]\((https?:.+)\)$/.exec(part);
    if (link) {
      const anchor = element('a', '', link[1]);
      anchor.href = link[2];
      anchor.target = '_blank';
      anchor.rel = 'noopener noreferrer';
      node.append(anchor);
    } else if (/^`.+`$/.test(part)) node.append(element('code', '', part.slice(1, -1)));
    else if (/^\*\*.+\*\*$/.test(part)) node.append(inline(element('strong'), part.slice(2, -2)));
    else if (part) node.append(part);
  }
  return node;
}

/** The Markdown that agents write: headings, lists, tables, quotes and code. Anything else stays as it is. */
export function markdown(node, text) {
  const lines = text.split('\n');
  const cells = (line) => line.trim().replace(/^\||\|$/g, '').split('|').map((cell) => cell.trim());
  let open = null; // the paragraph or list that the next line may continue
  for (let i = 0; i < lines.length; i++) {
    const line = lines[i];
    const fence = /^\s*(`{3,}|~{3,})/.exec(line)?.[1];
    const heading = /^#{1,6}\s+(.+)/.exec(line);
    const item = /^(\s*)([-*+]|\d+[.)])\s+(.*)/.exec(line);
    if (fence) {
      const code = [];
      while (++i < lines.length && !lines[i].trim().startsWith(fence)) code.push(lines[i]);
      node.append(element('pre', '', code.join('\n')));
      open = null;
    } else if (heading) {
      node.append(inline(element('h3'), heading[1]));
      open = null;
    } else if (line.trim().startsWith('|') && /^(?=.*-)[\s|:-]*$/.test(lines[i + 1] || '')) {
      const table = element('table');
      const row = (tag, value) => {
        const tr = element('tr');
        tr.append(...cells(value).map((cell) => inline(element(tag), cell)));
        table.append(tr);
      };
      row('th', line);
      for (i++; lines[i + 1]?.trim().startsWith('|'); i++) row('td', lines[i + 1]);
      const box = element('div', 'table');
      box.append(table);
      node.append(box);
      open = null;
    } else if (item) {
      const view = element('div', 'item');
      view.style.paddingLeft = `${Math.min(4, Math.floor(item[1].length / 2)) * 16}px`;
      view.append(element('span', 'mark', /\d/.test(item[2]) ? item[2] : '\u2022'), inline(element('div'), item[3]));
      node.append(view);
      open = view.lastChild;
    } else if (!line.trim()) {
      open = null;
    } else if (/^\s*([-*_])(\s*\1){2,}\s*$/.test(line)) {
      node.append(element('hr'));
      open = null;
    } else if (open) {
      open.append('\n');
      inline(open, line.trim());
    } else {
      const quote = /^>\s?(.*)/.exec(line);
      open = element(quote ? 'blockquote' : 'p');
      node.append(inline(open, quote ? quote[1] : line));
    }
  }
  return node;
}

/** Agent text is untrusted, so it only ever becomes text. `showTools(at, node)` fills in what the tools were asked to do. */
export function messageView(message, showTools) {
  const view = element('article', `message ${message.role === 'user' ? 'user' : 'agent'}`);
  if (message.text) view.append(message.role === 'user' ? element('div', 'text', message.text) : markdown(element('div', 'rich'), message.text));
  const counts = new Map();
  for (const tool of message.tools || []) counts.set(tool, (counts.get(tool) || 0) + 1);
  const tools = [...counts].map(([tool, n]) => (n > 1 ? `${tool} ${n} times` : tool)).join(', ');
  const time = message.text && when(message.time);
  if (tools && showTools && message.at.length) {
    const box = element('details', 'meta');
    const list = element('div');
    box.append(element('summary', '', `Used ${tools}`), list);
    box.ontoggle = () => { if (box.open && !list.dataset.done) showTools(message.at, list); };
    view.append(box);
  } else if (tools) view.append(element('p', 'meta', `Used ${tools}`));
  else if (time) view.append(element('p', 'meta', time));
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
  return resultOf(response);
}

async function resultOf(response) {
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
  const catalog = new Map(); // host -> { agents, profiles, sessions }
  const failed = new Map(); // host -> error
  const turns = new Map(); // host -> its polling loop
  const rows = new Map(); // key -> row in the list
  let layout = '';
  let shown = new Set(); // messages on the page
  let size = 0; // of the open conversation's file when it was last read
  let watching = 0;
  let opened = false;
  let minimized = false;
  let tabs = JSON.parse(localStorage.getItem('tr.agentTabs') || '[]');
  let sent = null; // the last message, until the agent has read it
  let about = null; // model, effort and context of the open conversation
  let agents = []; // that the open conversation started and that still run
  let agentsAt = 0;
  let viewed = null; // the one of them whose conversation is open
  let chips = '';
  let files = []; // for the next message: { file, url, path, host }
  let started = null; // A new conversation is not in the list until the agent saves it.
  let term = null;
  let attached = '';
  let timer = 0;
  let last = '';
  let queue = Promise.resolve();

  const others = () => parseHosts(localStorage.getItem('tr.agentHosts') || '', location.origin);
  const lookup = (key) => sessions.find((item) => keyOf(item) === key) || (started && keyOf(started) === key ? started : null);
  const session = () => lookup(current);
  /** Runs in a window of its own on the computer. */
  const elsewhere = (item) => Boolean(item) && !item.terminal && item.status !== 'closed';
  const hostOf = (key) => key.split('@')[1] || '';
  const place = ({ host, cwd }) => (host ? `${new URL(host).hostname.split('.')[0]}: ` : '') + shortFolder(cwd);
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
    if (!box.width) return;
    // The size of an agent's own window belongs to that window.
    if (elsewhere(lookup(attached))) { last = ''; return; }
    term.options.fontSize = 12;
    pen.font = `${term.options.fontSize}px monospace`;
    const cols = Math.max(20, Math.min(400, Math.floor(box.width / pen.measureText('W').width)));
    const rows = Math.max(5, Math.min(200, Math.floor(box.height / (term.options.fontSize * 1.25))));
    term.resize(cols, rows);
    last = '';
    send({ cols, rows });
  }

  async function poll(id) {
    const hidden = document.hidden || minimized;
    // Each look keeps the copy of an agent's own window going, which costs the agent a little time.
    if (hidden && elsewhere(lookup(id))) {
      timer = setTimeout(() => poll(id), 500);
      return;
    }
    try {
      await queue;
      const state = await api(id, 'terminal');
      if (attached !== id) return;
      const next = frame(state);
      const own = elsewhere(lookup(id));
      const first = !last;
      if (own) {
        // As large as fits, but readable: a wide window is moved with the finger.
        const size = Math.max(9, Math.min(14, Math.floor(($('screen').clientWidth - 16) / state.cols / 0.602)));
        if (term.options.fontSize !== size) term.options.fontSize = size;
        if (term.cols !== state.cols || term.rows !== state.rows) term.resize(state.cols, state.rows);
      }
      if (next !== last) term.write(next);
      last = next;
      // The prompt and the status line are at the bottom.
      if (own && first) requestAnimationFrame(() => { $('screen').scrollTop = $('screen').scrollHeight; });
      say('');
    } catch (error) {
      if (attached !== id) return;
      const old = hostOf(id) && error.message === 'Not found.' && elsewhere(lookup(id));
      say(old ? 'Update TailRemote on that computer to see this terminal.' : error.message);
    }
    if (attached === id) timer = setTimeout(() => poll(id), hidden ? 3000 : 200);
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
      term = new window.Terminal({ fontSize: 12, scrollback: 0, theme: { background: getComputedStyle(document.documentElement).getPropertyValue('--terminal').trim() } });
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
    $('new').disabled = true;
    try {
      const { id } = await request('/api/agents/sessions', body, host);
      if (!UUID.test(id)) throw new Error('The computer sent a bad session id.');
      return keyOf({ id, host });
    } catch (error) {
      ask({ title: 'Could not start the agent', text: error.message, action: 'OK', run: () => {} });
      return '';
    } finally {
      $('new').disabled = false;
    }
  }

  /** Rows stay the same elements while the list keeps its order, so a poll never takes one away under a finger. */
  function rowOf(item) {
    const key = keyOf(item);
    if (!rows.has(key)) {
      const row = element('div', 'row');
      const link = element('a', 'session');
      link.href = `#${key}`;
      link.append(element('strong'), element('span'), element('span'), element('span', 'model'));
      const more = $('more').cloneNode(true);
      more.removeAttribute('id');
      more.hidden = false;
      more.classList.add('rowMore');
      more.onclick = () => openMenu(key);
      row.append(link, more);
      rows.set(key, row);
    }
    const row = rows.get(key);
    const [link, more] = row.children;
    const [title, folder, state, model] = link.children;
    title.textContent = item.title;
    folder.textContent = (item.agent === 'claude' ? '' : `${NAMES[item.agent]} in `) + place(item);
    state.textContent = item.status === 'closed' ? when(item.updated * 1000) : STATUS[item.status];
    state.className = item.status;
    model.textContent = detail(item);
    model.hidden = !model.textContent;
    more.setAttribute('aria-label', `More for ${item.title}`);
    if (key === current) link.setAttribute('aria-current', 'true');
    else link.removeAttribute('aria-current');
    return row;
  }

  function drawList() {
    if (!loaded) return;
    const groups = groupSessions(sessions, { status: document.querySelector('[name=status]:checked').value, text: $('search').value });
    const nodes = groups.map(({ label, sessions: items }) => [label, items.map(rowOf)]);
    const next = JSON.stringify(groups.map(({ label, sessions: items }) => [label, items.map(keyOf)]));
    if (next !== layout) $('sessions').replaceChildren(...nodes.flatMap(([label, items]) => [element('h2', '', label), ...items]));
    layout = next;
    const problems = [...failed].map(([host, message]) => (host ? `${new URL(host).hostname}: ${message}` : message)).join(' ');
    // Only this computer can be turned on from here, and only when no other one has something to show.
    const off = !sessions.length && /^Turned off/.test(problems);
    $('listState').textContent = problems || (sessions.length ? 'No conversation matches.' : 'No conversations yet. Start one with New.');
    $('off').hidden = !off;
    $('filters').hidden = off;
    $('listState').hidden = off || (!problems && groups.length > 0);
  }

  function drawTabs() {
    localStorage.setItem('tr.agentTabs', JSON.stringify(tabs));
    $('tabs').hidden = tabs.length < 2;
    $('tabs').replaceChildren(...tabs.map((key) => {
      const tab = element('span', 'tab');
      const found = lookup(key);
      const link = element('a', '', found?.title || 'Conversation');
      link.href = `#${key}`;
      if (key === current) link.setAttribute('aria-current', 'page');
      const close = element('button', 'iconButton');
      close.type = 'button';
      close.append(cross());
      close.setAttribute('aria-label', `Close tab ${link.textContent}`);
      close.onclick = () => closeTab(key);
      tab.append(link, close);
      return tab;
    }));
  }
  const cross = () => {
    const svg = $('more').firstElementChild.cloneNode(true);
    svg.firstElementChild.setAttribute('d', 'M18 6 6 18M6 6l12 12');
    return svg;
  };
  function closeTab(key) {
    tabs = tabs.filter((other) => other !== key);
    if (key === current) location.hash = tabs.at(-1) || '';
    drawTabs();
  }

  function drawTitle() {
    const found = session();
    $('title').textContent = found?.title || '';
    $('folder').textContent = found ? place(found) : '';
    $('chatHeader').hidden = !current;
    $('more').hidden = !found;
    // Only Claude's messages can be read, so the others have just the terminal.
    // A running one that is open in another window goes on there; its messages show here and go to that window.
    const away = elsewhere(found);
    $('terminal').hidden = !found || (Boolean(attached) && found.agent !== 'claude');
    $('terminal').textContent = attached ? 'Chat' : found?.terminal || away ? 'Terminal' : 'Resume';
    $('composer').hidden = !(found?.terminal || away) || found.agent !== 'claude' || Boolean(attached) || Boolean(viewed);
    $('chatStatus').textContent = found ? STATUS[found.status] || '' : '';
    $('chatStatus').className = found?.status || '';
    const hint = found?.status !== 'waiting' ? (away ? 'Goes to the open window on the computer, together with anything already typed there.' : '') : 'The agent is asking a question. Open Terminal to answer it.';
    if ($('askHint').textContent !== hint) $('askHint').textContent = hint;
    $('model').textContent = detail(about || viewed || found || {});
    drawAgents();
    $('info').hidden = !current || (!$('model').textContent && $('agents').hidden);
  }

  /** The buttons stay the same elements while the same agents run, so that a tap never misses. */
  // A new row above or below the chat, or the keyboard, makes it lower: stay at the newest message.
  let height = 0;
  new ResizeObserver(() => {
    const scroll = $('scroll');
    if (scroll.scrollHeight - scroll.scrollTop - height < 80) scroll.scrollTop = scroll.scrollHeight;
    height = scroll.clientHeight;
  }).observe($('scroll'));

  function drawAgents() {
    const all = viewed && !agents.some(({ id }) => id === viewed.id) ? [...agents, { ...viewed, done: true }] : agents;
    const items = viewed ? [{ id: '', title: 'Main conversation' }, ...all] : all;
    const ids = JSON.stringify(items.map(({ id }) => id));
    $('agents').hidden = !items.length || Boolean(attached);
    if (ids !== chips) {
      $('agents').replaceChildren(...items.map(({ id }) => {
        const button = element('button');
        button.type = 'button';
        button.append(element('strong'), element('span'));
        button.onclick = () => view(id);
        return button;
      }));
    }
    chips = ids;
    items.forEach((item, i) => {
      const button = $('agents').children[i];
      button.children[0].textContent = item.title;
      button.children[1].textContent = item.done ? 'Finished' : item.id && (detail(item) || 'Starting');
      button.setAttribute('aria-pressed', String(item.id === (viewed?.id || '')));
    });
  }

  function view(id) {
    if (id === (viewed?.id || '')) return;
    stopVoice();
    viewed = agents.find((item) => item.id === id) || null;
    showChat();
  }

  async function findAgents() {
    const key = current;
    agentsAt = Date.now();
    const running = (session()?.status || 'closed') !== 'closed';
    const reply = running ? await api(key, 'agents').catch(() => null) : { agents: [] };
    if (key !== current || !Array.isArray(reply?.agents)) return;
    agents = reply.agents.filter(({ id, title }) => /^[\w-]{1,64}$/.test(id) && typeof title === 'string').sort((x, y) => (x.id < y.id ? -1 : 1));
    drawTitle();
  }

  /** Every computer has its own loop: one that is off takes 15 s to fail and must not hold up the others. */
  async function refresh(host = '') {
    const turn = {};
    turns.set(host, turn);
    if (!document.hidden && !minimized) {
      let value;
      let problem = '';
      try {
        const [{ agents }, list] = await Promise.all([request('/api/agents', null, host), request('/api/agents/sessions', null, host)]);
        value = cleanReply(agents, list.sessions, host);
      } catch (error) {
        problem = error.message;
      }
      if (turns.get(host) !== turn) return;
      // A computer that misses one answer keeps its conversations on the page.
      if (value) catalog.set(host, value);
      if (problem) failed.set(host, problem);
      else failed.delete(host);
      if (/^Turned off/.test(problem)) catalog.delete(host);
      if (!host) loaded = true;
      draw();
      if (!opened && hostOf(location.hash.slice(1)) === host) open();
    }
    setTimeout(() => { if (turns.get(host) === turn) refresh(host); }, 3000);
  }
  function refreshAll() {
    for (const host of ['', ...others()]) refresh(host);
  }

  function draw() {
    sessions = [...catalog.values()].flatMap((value) => value.sessions).sort((x, y) => y.updated - x.updated);
    $('new').hidden = ![...catalog.values()].some(({ agents }) => agents.length);
    drawList();
    drawTitle();
    if (tabs.length > 1) drawTabs();
  }

  const nameOf = (message) => JSON.stringify([message.role, message.time, message.text, message.tools]);
  /** The views of the messages that are not on the page yet. */
  function fresh(messages) {
    const added = messages.filter((message) => !shown.has(nameOf(message)));
    added.forEach((message) => shown.add(nameOf(message)));
    return mergeTools(added).map((message) => messageView(message, showTools));
  }

  /** The query part that names the open agent. */
  const who = () => (viewed ? `&agent=${encodeURIComponent(viewed.id)}` : '');

  /** Commands come when they are asked for: with the messages they would be megabytes. */
  async function showTools(at, list) {
    const from = [current, who()];
    list.textContent = 'Loading';
    try {
      const parts = [];
      for (let i = 0; i < at.length; i += 50) {
        const { tools } = await api(from[0], `tools?at=${at.slice(i, i + 50).join(',')}${from[1]}`);
        for (const { name, text, cut } of tools) parts.push(element('p', '', name), element('pre', '', text + (cut ? '\n(longer than shown here)' : '')));
      }
      list.replaceChildren(...parts);
      list.dataset.done = 'yes';
    } catch (error) {
      list.textContent = error.message;
    }
  }

  /** Adds what the agent wrote since the last look. */
  async function follow() {
    const mine = generation;
    const page = await api(current, `messages?before=0&seen=${size}${who()}`);
    if (mine !== generation || attached) return;
    const found = session();
    if (found && Object.hasOwn(STATUS, page.status) && found.status !== page.status) {
      found.status = page.status;
      drawList();
      drawTitle();
    }
    if (!page.messages) return;
    // An older host has no such field and sends all messages each time, so it is asked less often.
    size = Number(page.size) || 0;
    if (page.context) { about = page; drawTitle(); }
    const scroll = $('scroll');
    const atEnd = scroll.scrollHeight - scroll.scrollTop - scroll.clientHeight < 80;
    $('messages').append(...fresh(page.messages));
    if ($('messages').childElementCount) $('chatState').hidden = true;
    if (atEnd) scroll.scrollTop = scroll.scrollHeight;
    if (sent && page.messages.some(({ role, text, time }) => role === 'user' && text.trim() === sent.text && Date.parse(time) >= sent.after)) {
      sent = null;
      $('sendState').textContent = '';
    }
  }

  /** Follows the open conversation: twice a second while its agent runs. */
  async function watch() {
    clearTimeout(watching);
    const mine = generation;
    if (!current || attached || (session()?.agent || 'claude') !== 'claude') return;
    if (!document.hidden && !minimized) {
      if (Date.now() - agentsAt >= 3000) findAgents();
      await follow().catch(() => {});
    }
    if (mine === generation && !attached) watching = setTimeout(watch, !size || (session()?.status || 'closed') === 'closed' ? 3000 : 500);
  }

  async function loadMessages(first) {
    const mine = generation;
    $('older').disabled = true;
    try {
      const messages = [];
      // Long stretches of tool output hold no messages, so look a few pages further.
      for (let i = 0; i < 5 && !messages.length && (first || before); i++) {
        const page = await api(current, `messages?before=${before}${who()}`);
        if (mine !== generation) return;
        if (first && page.context) { about = page; drawTitle(); }
        messages.push(...page.messages);
        before = page.before;
        first = false;
      }
      const scroll = $('scroll');
      const fromEnd = scroll.scrollHeight - scroll.scrollTop;
      $('messages').prepend(...fresh(messages));
      $('older').hidden = !before;
      $('chatState').textContent = 'No messages yet';
      $('chatState').hidden = Boolean($('messages').childElementCount);
      scroll.scrollTop = scroll.scrollHeight - fromEnd;
      return true;
    } catch (error) {
      if (mine !== generation) return;
      // The agent saves a new conversation with its first message.
      $('chatState').textContent = isNew() ? 'No messages yet' : error.message;
      $('chatState').hidden = false;
    } finally {
      if (mine === generation) $('older').disabled = false;
    }
  }

  const isNew = () => Boolean(started) && current === keyOf(started) && !sessions.some((item) => keyOf(item) === current);

  async function showChat() {
    about = null;
    detach();
    generation++;
    before = 0;
    shown = new Set();
    size = 0;
    sent = null;
    $('sendState').textContent = '';
    $('messages').replaceChildren();
    $('older').hidden = true;
    $('chatState').hidden = false;
    $('chatState').textContent = current ? 'Loading' : 'Choose a conversation';
    const mine = generation;
    if (current && await loadMessages(true)) $('scroll').scrollTop = $('scroll').scrollHeight;
    if (mine === generation) watch();
  }

  function open() {
    opened = true;
    if (current !== location.hash.slice(1)) {
      stopVoice();
      agents = [];
      agentsAt = 0;
      viewed = null;
      about = null;
      dropFiles(files);
    }
    detach();
    current = location.hash.slice(1);
    if (current && !tabs.includes(current)) tabs.push(current);
    drawTabs();
    document.body.classList.toggle('open', Boolean(current));
    drawList();
    drawTitle();
    // A new conversation has no saved history yet, and other agents have none that is read.
    if (current && (isNew() || (session() && session().agent !== 'claude'))) {
      generation++;
      attach(current);
    } else {
      showChat();
    }
  }

  // The phone apps show no window.confirm(), so the page asks by itself.
  /** Runs `run(value)` when confirmed. An error stays in the dialog. */
  function ask({ title, text = '', action, danger = false, value, run }) {
    $('askTitle').textContent = title;
    $('askText').textContent = text;
    $('askState').textContent = '';
    $('askRow').hidden = value === undefined;
    $('askValue').required = value !== undefined;
    $('askValue').value = value || '';
    $('askAction').textContent = action;
    $('askAction').className = danger ? 'danger' : 'primary';
    $('ask').querySelector('form').onsubmit = async (event) => {
      event.preventDefault();
      $('askAction').disabled = true;
      $('askState').textContent = '';
      try {
        await run($('askValue').value.trim());
        $('ask').close();
      } catch (error) {
        $('askState').textContent = error.message;
      } finally {
        $('askAction').disabled = false;
      }
    };
    $('ask').showModal();
    if (value !== undefined) $('askValue').select();
  }
  $('askCancel').onclick = () => $('ask').close();

  function openMenu(key) {
    const found = lookup(key);
    if (!found) return;
    const items = [];
    if (found.agent === 'claude') items.push(['Rename', () => ask({
      title: 'Rename conversation', action: 'Save', value: found.title,
      run: async (title) => { await api(key, 'rename', { title }); refresh(found.host); },
    })]);
    if (found.terminal) {
      items.push(['Show on the computer', () => api(key, 'show', {}).catch((error) => ask({ title: error.message, action: 'OK', run: () => {} }))]);
      items.push(['Stop', () => ask({
        title: 'Stop this agent?', text: `"${found.title}" ends now. The conversation stays in the list.`, action: 'Stop', danger: true,
        run: async () => { await api(key, 'stop', {}); if (started && key === keyOf(started)) started = null; closeTab(key); refresh(found.host); },
      }), true]);
    } else if (found.status === 'closed') {
      items.push(['Delete', () => ask({
        title: 'Delete this conversation?', text: `"${found.title}" moves to the trash of the computer.`, action: 'Delete', danger: true,
        run: async () => { await api(key, 'delete', {}); closeTab(key); refresh(found.host); },
      }), true]);
    }
    $('menuTitle').textContent = found.title;
    $('menuItems').replaceChildren(...items.map(([label, run, danger]) => {
      const button = element('button', danger ? 'danger' : '', label);
      button.type = 'button';
      button.onclick = () => { $('menu').close(); run(); };
      return button;
    }));
    $('menu').showModal();
  }
  $('more').onclick = () => openMenu(current);
  $('menu').onclick = (event) => { if (event.target === $('menu')) $('menu').close(); };

  const voice = createVoice({
    language: () => $('language').value,
    say: (text, cancellable) => {
      // The newest words: a long message would push the chat off the screen.
      const heard = text.length > 160 ? `… ${text.slice(-160)}` : text;
      $('voiceState').textContent = cancellable ? `${heard} (tap to cancel)` : heard;
      $('voiceBar').hidden = !text;
    },
    send: (text) => api(current, 'message', { text }),
    poll: async () => {
      const { messages, status } = await api(current, 'messages?before=0');
      return { messages, waits: status === 'waiting' };
    },
  });
  function stopVoice() {
    voice.stop();
    $('mic').setAttribute('aria-pressed', 'false');
    $('voiceBar').hidden = true;
  }
  $('mic').onclick = () => {
    if (voice.on) { stopVoice(); return; }
    if (!voice.supported) {
      $('voiceState').textContent = "This browser has no speech recognition. Use the keyboard's dictation key.";
      $('voiceBar').hidden = false;
      return;
    }
    $('mic').setAttribute('aria-pressed', 'true');
    $('voiceState').textContent = 'Listening';
    $('voiceBar').hidden = false;
    voice.start();
  };
  $('voiceState').onclick = () => voice.cancel();
  $('language').value = localStorage.getItem('tr.voiceLanguage') || (navigator.language.startsWith('vi') ? 'vi-VN' : 'en-US');
  $('language').onchange = () => { localStorage.setItem('tr.voiceLanguage', $('language').value); if (voice.on) { stopVoice(); $('mic').click(); } };
  // A phone in a pocket must not listen. In a browser a talk goes on behind another window.
  const app = window.tailremoteDefaults || window.parent.tailremoteDefaults;
  if (app) document.addEventListener('visibilitychange', () => { if (document.hidden) stopVoice(); });
  if (app) window.parent.addEventListener('tailremote-minimized', () => stopVoice());

  function drawFiles() {
    $('files').hidden = !files.length;
    $('files').replaceChildren(...files.map((item) => {
      const chip = element('span', 'file');
      if (item.url) {
        const image = element('img');
        image.src = item.url;
        image.alt = '';
        chip.append(image);
      }
      const remove = element('button', 'iconButton');
      remove.type = 'button';
      remove.append(cross());
      remove.setAttribute('aria-label', `Remove ${item.file.name}`);
      remove.onclick = () => dropFiles([item]);
      chip.append(element('span', '', item.file.name), remove);
      return chip;
    }));
  }
  function addFiles(list) {
    files = [...files, ...[...list].map((file) => ({ file, url: file.type.startsWith('image/') ? URL.createObjectURL(file) : '' }))];
    drawFiles();
  }
  function dropFiles(list) {
    for (const { url } of list) if (url) URL.revokeObjectURL(url);
    files = files.filter((item) => !list.includes(item));
    drawFiles();
  }
  /** Saves the file on the computer that has the conversation. */
  async function upload(key, file) {
    const [id, host = ''] = key.split('@');
    const { path } = await resultOf(await fetch(`${host}/api/agents/sessions/${encodeURIComponent(id)}/file`, {
      method: 'POST', signal: AbortSignal.timeout(600000), body: file,
      headers: { 'X-TailRemote': '1', 'X-Filename': encodeURIComponent(file.name) },
    }));
    return path;
  }
  $('attach').onclick = () => $('picker').click();
  $('picker').onchange = () => { addFiles($('picker').files); $('picker').value = ''; };
  $('message').onpaste = (event) => {
    // Office programs add a picture of the copied text.
    if (event.clipboardData.getData('text/plain')) return;
    const { files: pasted } = extractClipboardData(event.clipboardData);
    if (!pasted) return;
    event.preventDefault();
    addFiles(pasted);
  };
  // The apps add a clipboard to the top page only, where the system has none or refuses to read it.
  const { clipboard } = (window.TailRemoteApp || !navigator.clipboard ? window.parent : window).navigator;
  $('paste').onclick = async () => {
    // The phone only allows this read as the first thing in the tap.
    const payload = await readClipboardPayload(clipboard);
    if (payload?.files) addFiles(payload.files);
    else if (payload?.text) $('message').setRangeText(payload.text, $('message').selectionStart, $('message').selectionEnd, 'end');
    $('sendState').textContent = payload?.files || payload?.text ? '' : 'The clipboard is empty or cannot be read.';
  };

  // Inside a remote session the back arrow hides the layer: the session and this page both stay as they are.
  // The phone app's choice. Inside the viewer's layer only the viewer has it.
  const theme = window.tailremoteDefaults?.theme ?? (window.parent !== window ? window.parent.document.documentElement.dataset.theme : '');
  if (theme) document.documentElement.dataset.theme = theme;
  if (window.parent !== window) {
    $('leave').onclick = (event) => {
      event.preventDefault();
      stopVoice();
      minimized = true;
      window.parent.postMessage('agents-close', location.origin);
    };
    window.addEventListener('message', (event) => {
      if (event.source !== window.parent || event.origin !== location.origin || event.data !== 'agents-open') return;
      minimized = false;
      refreshAll();
    });
  }

  $('terminal').onclick = async () => {
    if (attached) { showChat(); return; }
    const found = session();
    const key = keyOf(found);
    const resume = async () => {
      // The folder of a saved conversation belongs to every profile; the first one can resume it.
      const profile = catalog.get(found.host || '')?.profiles[0]?.dir;
      await request('/api/agents/sessions', { profile, id: found.id, cwd: found.cwd }, found.host);
      const latest = lookup(key);
      if (latest) latest.terminal = true;
      if (current === key) attach(key);
    };
    if (found.terminal || elsewhere(found)) { attach(key); return; }
    $('terminal').disabled = true;
    await resume().catch((error) => ask({ title: 'Could not resume', text: error.message, action: 'OK', run: () => {} }));
    $('terminal').disabled = false;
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
    const hosts = ['', ...others()];
    for (const host of [...turns.keys()].filter((name) => !hosts.includes(name))) [turns, catalog, failed].forEach((map) => map.delete(host));
    draw();
    refreshAll();
  };
  $('composer').onsubmit = async (event) => {
    event.preventDefault();
    const id = current;
    const typed = $('message').value;
    const attached = files;
    if (!typed.trim() && !attached.length) return;
    const button = $('composer').querySelector('[type=submit]');
    button.disabled = true;
    $('sendState').textContent = '';
    try {
      for (const [i, item] of attached.entries()) {
        if (item.path && item.host === hostOf(id)) continue;
        $('sendState').textContent = attached.length > 1 ? `Sending file ${i + 1} of ${attached.length}` : 'Sending the file';
        item.path = await upload(id, item.file);
        item.host = hostOf(id);
      }
      $('sendState').textContent = '';
      const text = withFiles(typed, attached.map(({ path }) => path));
      const busy = session()?.status === 'busy';
      // The computers' clocks differ a little.
      const mine = { text: text.trim(), after: Date.now() - 60000 };
      sent = mine;
      await api(id, 'message', { text });
      if ($('message').value === typed) $('message').value = '';
      dropFiles(attached);
      // It is cleared when the message already came back.
      if (busy && sent === mine) $('sendState').textContent = 'Sent. The agent reads it at its next step.';
    } catch (error) {
      sent = null;
      $('sendState').textContent = error.message;
    } finally {
      button.disabled = false;
    }
  };
  $('keys').onclick = (event) => {
    const button = event.target.closest('button');
    if (!button) return;
    if (button.dataset.key) send({ input: KEYS[button.dataset.key] });
    else button.setAttribute('aria-pressed', String(button.getAttribute('aria-pressed') !== 'true'));
    term.focus();
  };

  // xterm takes every drag for itself, so a window wider than the phone would not move.
  let finger = null;
  $('screen').addEventListener('touchstart', ({ touches }) => { finger = touches.length === 1 ? touches[0] : null; }, { capture: true, passive: true });
  $('screen').addEventListener('touchmove', (event) => {
    const [touch] = event.touches;
    if (!finger || event.touches.length > 1 || !elsewhere(lookup(attached))) return;
    $('screen').scrollBy(finger.clientX - touch.clientX, finger.clientY - touch.clientY);
    finger = touch;
    event.preventDefault();
    event.stopPropagation();
  }, { capture: true, passive: false });

  $('turnOn').onclick = async () => {
    $('turnOn').disabled = true;
    $('offState').textContent = '';
    try {
      await request('/api/settings', { agents: true });
      await refresh();
    } catch (error) {
      $('offState').textContent = error.message;
    } finally {
      $('turnOn').disabled = false;
    }
  };
  $('older').onclick = () => loadMessages(false);
  $('search').oninput = drawList;
  $('status').onchange = drawList;
  window.addEventListener('hashchange', open);
  // A phone keyboard covers the page instead of resizing it, which would hide the keys below the terminal.
  window.visualViewport?.addEventListener('resize', () => {
    document.body.style.height = `${window.visualViewport.height}px`;
    window.scrollTo(0, 0);
  });
  document.addEventListener('visibilitychange', () => { if (!document.hidden) refreshAll(); });
  document.body.classList.toggle('open', location.hash.length > 1);
  refreshAll();
}

if (typeof document !== 'undefined' && document.getElementById('sessions')) start();
