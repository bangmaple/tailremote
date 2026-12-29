import assert from 'node:assert/strict';
import test from 'node:test';
import { asking, createVoice, newReplies } from '../web/agents/voice.js';

test('only newer agent texts are read', () => {
  const page = [{ role: 'assistant', text: 'old', time: '1' }, { role: 'user', text: 'me', time: '3' },
    { role: 'assistant', text: 'new', time: '4' }, { role: 'assistant', text: '', time: '5' }];
  assert.deepEqual(newReplies(page, '1'), ['new']);
});

test('a permission prompt is recognised when wrapped and coloured', () => {
  assert.ok(asking('Run this?\n 1. Yes\n Esc to\x1b[0m can\ncel'));
  assert.ok(!asking(`Esc to cancel\n${'x\n'.repeat(20)}> `));
});

test('the mic stays shut until every queued reply was read', async () => {
  const spoken = [];
  let starts = 0;
  globalThis.SpeechSynthesisUtterance = class { constructor(text) { this.text = text; } };
  globalThis.window = {
    speechSynthesis: { speak: (u) => u.text && spoken.push(u), cancel() {} },
    SpeechRecognition: class { start() { starts++; } abort() { this.onend(); } },
  };
  let polls = 0;
  const reply = (time) => ({ role: 'assistant', text: time, time });
  const voice = createVoice({ language: () => 'en', say() {}, send() {},
    poll: async () => ({ screen: '', messages: polls++ ? [reply('1'), reply('2')] : [] }) });
  await voice.start();
  await new Promise((done) => setTimeout(done, 20));
  assert.equal(spoken.length, 2);
  const before = starts;
  spoken[0].onend();
  assert.equal(starts, before);
  spoken[1].onend();
  assert.equal(starts, before + 1);
  voice.stop();
});
