import test from 'node:test';
import assert from 'node:assert/strict';
import { groupSessions, mergeTools, messageView, keyOf, parseHosts, cleanReply } from '../web/agents/agents.js';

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

test('messageView only ever sets text', () => {
  const made = [];
  globalThis.document = {
    createElement: (tag) => {
      const node = { tag, children: [], append(...c) { this.children.push(...c); } };
      Object.defineProperty(node, 'innerHTML', { set() { throw new Error('innerHTML used'); } });
      made.push(node);
      return node;
    },
  };
  try {
    messageView({ role: 'assistant', text: '<img onerror=x>', tools: ['Bash'], time: '' });
  } finally { delete globalThis.document; }
  assert.equal(made[1].textContent, '<img onerror=x>');
  assert.equal(made[2].textContent, 'Used Bash');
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
