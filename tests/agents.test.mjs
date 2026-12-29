import test from 'node:test';
import assert from 'node:assert/strict';
import { groupSessions, messageView, keyOf, parseHosts, cleanReply } from '../web/agents/agents.js';

const sessions = [
  { id: 'a', agent: 'claude', title: 'Fix login', cwd: '/x', status: 'busy' },
  { id: 'b', agent: 'codex', title: 'Docs', cwd: '/y', status: 'closed' },
  { id: 'c', agent: 'claude', title: 'Tests', cwd: '/x', status: 'idle' },
];
const ids = (filter) => groupSessions(sessions, filter).map(({ cwd, sessions: s }) => [cwd, s.map(({ id }) => id).join('')]);

test('groupSessions groups by folder and filters', () => {
  assert.deepEqual(ids(), [['/x', 'ac'], ['/y', 'b']]);
  assert.deepEqual(ids({ status: 'live' }), [['/x', 'ac']]);
  assert.deepEqual(ids({ status: 'closed' }), [['/y', 'b']]);
  assert.deepEqual(ids({ agent: 'codex' }), [['/y', 'b']]);
  assert.deepEqual(ids({ text: ' LOGIN ' }), [['/x', 'a']]);
  assert.deepEqual(ids({ text: '/y' }), [['/y', 'b']]);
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
  assert.equal(made.at(-1).textContent, '<img onerror=x>');
  assert.equal(made[1].textContent, 'Agent · Used Bash');
});

test('keeps only https addresses of other computers, and names their sessions', () => {
  assert.deepEqual(parseHosts('https://a.ts.net:7443/x\nhttp://b\njunk https://me', 'https://me'), ['https://a.ts.net:7443']);
  assert.equal(keyOf({ id: 'i' }), 'i');
  assert.equal(keyOf({ id: 'i', host: 'https://a' }), 'i@https://a');
});

test('drops ids and agents another computer must not put into request paths', () => {
  const good = { id: '11111111-1111-4111-8111-111111111111', agent: 'claude' };
  const reply = cleanReply([{ id: 'claude', installed: true, profiles: [] }, { id: 'x@y', installed: true }],
    [good, { id: 'x@/api/update/install?', agent: 'codex' }, { ...good, agent: 'constructor' }], 'https://a');
  assert.deepEqual(reply.agents, ['claude']);
  assert.deepEqual(reply.sessions, [{ ...good, host: 'https://a' }]);
});
