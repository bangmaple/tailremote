import assert from 'node:assert/strict';
import test from 'node:test';
import { asking, newReplies } from '../web/agents/voice.js';

test('only newer agent texts are read', () => {
  const page = [{ role: 'assistant', text: 'old', time: '1' }, { role: 'user', text: 'me', time: '3' },
    { role: 'assistant', text: 'new', time: '4' }, { role: 'assistant', text: '', time: '5' }];
  assert.deepEqual(newReplies(page, '1'), ['new']);
});

test('a permission prompt is recognised when wrapped and coloured', () => {
  assert.ok(asking('Run this?\n 1. Yes\n Esc to\x1b[0m can\ncel'));
  assert.ok(!asking(`Esc to cancel\n${'x\n'.repeat(20)}> `));
});
