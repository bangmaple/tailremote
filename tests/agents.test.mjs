import test from 'node:test';
import assert from 'node:assert/strict';
import { duration, rewoundTo, tidy, changed, turnStart, matching, detail, withFiles, groupSessions, mergeTools, messageView, keyOf, parseHosts, cleanReply, markdown } from '../web/agents/agents.js';

const now = new Date(2026, 0, 10, 12).getTime();
const at = (days) => now / 1000 - days * 86400;
const sessions = [
  { id: 'd', agent: 'claude', title: 'Zebra', cwd: '/x', status: 'busy', updated: at(0) },
  { id: 'a', agent: 'claude', title: 'Fix login', cwd: '/x', status: 'closed', updated: at(0) },
  { id: 'b', agent: 'codex', title: 'Docs', cwd: '/y', status: 'closed', updated: at(1) },
  { id: 'c', agent: 'claude', title: 'Tests', cwd: '/x', status: 'idle', updated: at(40) },
  { id: 'e', agent: 'claude', title: 'Old', cwd: '/z', status: 'closed', updated: at(40) },
];

const ids = (filter) => groupSessions(sessions, filter, now).map(({ label, sessions: s }) => [label, s.map(({ id }) => id).join('')]);

test('running sessions come first, in a fixed order, then the closed ones by day', () => {
  assert.deepEqual(ids(), [['Running', 'cd'], ['Today', 'a'], ['Yesterday', 'b'], ['Older', 'e']]);
  assert.deepEqual(ids({ status: 'live' }), [['Running', 'cd']]);
  assert.deepEqual(ids({ status: 'closed', text: ' LOGIN ' }), [['Today', 'a']]);
  assert.deepEqual(ids({ text: '/y' }), [['Yesterday', 'b']]);
});

test('joins agent messages that only used tools', () => {
  const tool = { role: 'assistant', text: '', tools: ['Bash'] };
  const merged = mergeTools([{ role: 'user', text: 'x' }, tool, tool, { ...tool, text: 'done' }, tool]);
  assert.deepEqual(merged.map(({ tools }) => tools.length), [0, 2, 1, 1]);
  assert.deepEqual(tool.tools, ['Bash']);
});

function fakeDocument(made = []) {

  globalThis.document = {
    createElement: (tag) => {
      const node = { tag, style: {}, children: [], get lastChild() { return this.children.at(-1); }, append(...c) { this.children.push(...c); } };
      Object.defineProperty(node, 'innerHTML', { set() { throw new Error('innerHTML used'); } });
      made.push(node);
      return node;
    },
  };
  return made;
}

test('messageView only ever sets text', () => {
  const made = fakeDocument();
  try {
    messageView({ role: 'assistant', text: '<img onerror=x>', tools: ['Bash'], time: '' });
  } finally { delete globalThis.document; }
  assert.deepEqual(made.find(({ tag }) => tag === 'p').children, ['<img onerror=x>']);
  assert.equal(made.at(-1).textContent, 'Used Bash');
  assert.ok(!made.some(({ tag }) => tag === 'img'));
});

test('joined tool messages keep the places of their commands', () => {
  const merged = mergeTools([{ role: 'assistant', tools: ['Bash'], at: 0 }, { role: 'assistant', tools: ['Read'], at: 90 },
    { role: 'assistant', tools: ['Read'], at: '9&x' }, { role: 'user', text: 'x', at: 200 }]);
  assert.deepEqual(merged.map(({ at }) => at), [[0, 90], []]);
});

test('the commands load on the first look only', () => {
  const made = fakeDocument();
  const asked = [];
  try {
    messageView({ role: 'assistant', tools: ['Bash', 'Bash'], at: [5] }, (at, list) => { asked.push(at); list.dataset.done = 'yes'; });
  } finally { delete globalThis.document; }
  const box = made.find(({ tag }) => tag === 'details');
  box.children[1].dataset = {};
  assert.equal(box.children[0].textContent, 'Used Bash 2 times');
  for (const open of [true, false, true]) { box.open = open; box.ontoggle(); }
  assert.deepEqual(asked, [[5]]);
});

test('the model line shows what is known', () => {
  assert.equal(detail({ model: 'Opus 5.6', effort: 'high', context: 312400, window: 1000000 }), 'Opus 5.6, high effort, context 312k of 1M (31%)');
  assert.equal(detail({ model: 'x', effort: '', context: 1234567 }), 'x, context 1.2M');
  assert.equal(detail({ model: {}, context: '<b>' }), '');
});

test('files are named in the message', () => {
  assert.equal(withFiles(' look ', ['/a b.png', '/c']), 'look\n\nAttached files:\n- /a b.png\n- /c');
  assert.equal(withFiles('', ['/c']), 'Attached files:\n- /c');
  assert.equal(withFiles(' x', []), ' x');
});

test('formats the Markdown of agents', () => {
  const made = fakeDocument();
  const flat = (node) => (typeof node === 'string' ? node : [node.tag, node.textContent || node.children.map(flat)]);
  try {
    const node = { children: [], append(...c) { this.children.push(...c); } };
    markdown(node, '# Title\n\nUse `a*b` and **bold**\nnext\n- one\n2. [x](https://a.b/c) [y](javascript:z)\n```js\n# <b>\n```\n| a | b |\n|---|---|\n| 1 | 2 |\n---\n```\nopen');
    assert.deepEqual(node.children.map(flat), [
      ['h3', ['Title']],
      ['p', ['Use ', ['code', 'a*b'], ' and ', ['strong', ['bold']], '\n', 'next']],
      ['div', [['span', '\u2022'], ['div', ['one']]]],
      ['div', [['span', '2.'], ['div', [['a', 'x'], ' [y](javascript:z)']]]],
      ['pre', '# <b>'],
      ['div', [['table', [['tr', [['th', ['a']], ['th', ['b']]]], ['tr', [['td', ['1']], ['td', ['2']]]]]]]],
      ['hr', []], ['pre', 'open'],
    ]);
    assert.equal(made.find(({ tag }) => tag === 'a').href, 'https://a.b/c');
  } finally { delete globalThis.document; }
});

test('keeps only https addresses of other computers, and names their sessions', () => {
  assert.deepEqual(parseHosts('https://a.ts.net:7443/x\nhttp://b\njunk https://me', 'https://me'), ['https://a.ts.net:7443']);
  assert.equal(keyOf({ id: 'i' }), 'i');
  assert.equal(keyOf({ id: 'i', host: 'https://a' }), 'i@https://a');
});

test('drops ids and agents another computer must not put into request paths', () => {
  const good = { id: '11111111-1111-4111-8111-111111111111', agent: 'claude', title: 'T', cwd: '/x' };
  const reply = cleanReply([{ id: 'claude', installed: true, profiles: [] }, { id: 'x@y', installed: true }],
    [good, { id: 'x@/api/update/install?', agent: 'codex' }, { ...good, agent: 'constructor' }, { ...good, title: 5 }, { ...good, cwd: null }], 'https://a');
  assert.deepEqual(reply.agents, ['claude']);
  assert.deepEqual(reply.sessions, [{ ...good, host: 'https://a' }]);
});

const command = (name, args) => ({ role: 'user', time: '2026-01-10T10:00:00Z', text: `<command-name>/${name}</command-name>\n <command-message>${name}</command-message>\n <command-args>${args}</command-args>` });
const output = (text) => ({ role: 'user', text: `<local-command-stdout>${text}</local-command-stdout>` });

test('commands read as typed and their answers as plain text', () => {
  const list = tidy([command('effort', 'high'), output('\x1b[1mSet\x1b[22m it'), output(''), { role: 'user', text: '<local-command-caveat>x</local-command-caveat>' }, { role: 'user', text: 'say <command-name>' }, { role: 'user', text: '[Request interrupted by user for tool use]' }]);
  assert.deepEqual(list.map(({ role, text }) => [role, text]), [['user', '/effort high'], ['output', 'Set it'], ['user', 'say <command-name>'], ['output', 'Interrupted']]);
});

test('a chosen model counts until the agent answers', () => {
  const set = [output('Set model to Haiku 5.5 and saved as your default for new sessions'), output('Set effort level to high (saved as your default for new sessions): x')];
  assert.deepEqual(changed(set), { model: 'Haiku 5.5', effort: 'high' });
  assert.deepEqual(changed([...set, { role: 'assistant', text: 'x', error: true }]), { model: 'Haiku 5.5', effort: 'high' });
  assert.deepEqual(changed([...set, { role: 'assistant', text: 'x' }]), {});
});

test('a turn starts with the first own message after the last end', () => {
  const said = (time) => ({ role: 'user', text: 'x', time });
  assert.equal(turnStart([said('2026-01-10T09:00:00Z'), { role: 'done', ms: 1 }, command('effort', 'high'), said('2026-01-10T10:01:00Z'), said('2026-01-10T10:02:00Z')]), Date.parse('2026-01-10T10:01:00Z'));
  assert.equal(turnStart([said('2026-01-10T09:00:00Z'), { role: 'done', ms: 1 }]), 0);
  assert.deepEqual([4400, 91303, 7500000].map(duration), ['4s', '1m 31s', '2h 5m']);
});

test('commands that start with the typed letters come first', () => {
  const list = [{ name: 'remodel' }, { name: 'model' }, { name: 'mcp' }];
  assert.deepEqual(matching(list, '/mod').map(({ name }) => name), ['model', 'remodel']);
  assert.equal(matching(list, '/').length, 3);
  assert.deepEqual(matching(list, '/model x'), []);
  assert.deepEqual(matching(list, 'mod'), []);
});

test('a rewind in the terminal is found on its screen', () => {
  const items = [
    { at: 1, user: true, text: 'Reply only: one' }, { at: 2, user: false, text: 'one' },
    { at: 3, user: true, text: 'Reply only: two' }, { at: 4, user: false, text: 'two' },
    { at: 5, user: true, text: 'Reply only: three' }, { at: 6, user: false, text: 'three' },
  ];
  const screen = (shown, draft = '') => rewoundTo({ conversation: `\n Claude Code v2.1.358\n\n${shown}\n`, draft }, items);
  assert.equal(screen('❯ Reply only: one\n\n● one', ' Reply only: two \n'), 3);
  assert.equal(screen('❯ Reply only: two\n\n● two'), 5);
  assert.equal(screen('', 'Reply only: one'), 1);
  assert.equal(screen('❯ Reply only: three\n\n● three', 'Reply only: two'), null);
  assert.equal(screen('❯ something else'), null);
  assert.equal(screen(''), null);
  assert.equal(rewoundTo({ conversation: '', draft: '' }, []), null);
});
