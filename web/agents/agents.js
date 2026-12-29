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

async function get(path) {
  const response = await fetch(path, { headers: { 'X-TailRemote': '1' }, cache: 'no-store' });
  const body = await response.json().catch(() => ({}));
  if (!response.ok) throw new Error(body.error || `The host answered ${response.status}.`);
  return body;
}

function start() {
  const $ = (id) => document.getElementById(id);
  let sessions = [];
  let loaded = false;
  let current = '';
  let before = 0;
  let generation = 0;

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
    const session = sessions.find(({ id }) => id === current);
    $('title').textContent = session?.title || '';
    $('folder').textContent = session?.cwd || '';
  }

  async function loadList() {
    $('reload').disabled = true;
    try {
      const [{ agents }, list] = await Promise.all([get('/api/agents'), get('/api/agents/sessions')]);
      sessions = list.sessions;
      loaded = true;
      const found = agents.filter(({ installed }) => installed);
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
        const page = await get(`/api/agents/sessions/${encodeURIComponent(current)}/messages?before=${before}`);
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
    if (current && await loadMessages(true)) $('scroll').scrollTop = $('scroll').scrollHeight;
  }

  $('reload').onclick = () => { loadList(); if (current) open(); };
  $('older').onclick = () => loadMessages(false);
  $('search').oninput = drawList;
  $('status').onchange = drawList;
  window.addEventListener('hashchange', open);
  loadList();
  open();
}

if (typeof document !== 'undefined' && document.getElementById('sessions')) start();
