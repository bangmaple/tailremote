import test from 'node:test';
import assert from 'node:assert/strict';
import { groupSessions, messageView } from '../web/agents/agents.js';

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
