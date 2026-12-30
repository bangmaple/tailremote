import assert from 'node:assert/strict';
import test from 'node:test';
import { createVoice } from '../web/agents/voice.js';

function setup(t) {
  t.mock.timers.enable({ apis: ['setTimeout'] });
  const all = [];
  globalThis.window = {
    SpeechRecognition: class { constructor() { all.push(this); } start() {} abort() { this.onend(); } },
  };
  const seen = { text: '', state: '', ended: 0, all };
  seen.voice = createVoice({ language: () => 'vi-VN', write: (text) => { seen.text = text; }, say: (text) => { seen.state = text; }, ended: () => { seen.ended++; } });
  seen.hear = (text, isFinal) => all.at(-1).onresult({ resultIndex: 0, results: [Object.assign([{ transcript: text }], { isFinal })] });
  return seen;
}

test('words go into the box, and a pause keeps them', (t) => {
  const s = setup(t);
  s.voice.start();
  assert.equal(s.all[0].lang, 'vi-VN');
  s.hear('xin', false);
  s.hear('xin chào', false);
  assert.equal(s.text, 'xin chào');
  // The recognizer ends without a last result and starts again.
  s.all[0].onend();
  t.mock.timers.tick(300);
  assert.equal(s.all.length, 2);
  s.hear('các bạn', true);
  s.hear('nhé', false);
  assert.equal(s.text, 'xin chào các bạn nhé');
  s.voice.stop();
  s.hear('late', true);
  assert.equal(s.text, 'xin chào các bạn nhé');
  t.mock.timers.tick(1000);
  assert.equal(s.all.length, 2);
  assert.equal(s.ended, 1);
});

test('silence is told, and then the microphone goes off', (t) => {
  const s = setup(t);
  s.voice.start();
  t.mock.timers.tick(8000);
  assert.match(s.state, /Nothing heard/);
  assert.ok(s.voice.on);
  t.mock.timers.tick(22000);
  assert.ok(!s.voice.on);
  assert.equal(s.ended, 1);
});

test('a failure stops it and stays readable', (t) => {
  const s = setup(t);
  s.voice.start();
  s.all[0].onerror({ error: 'no-speech' });
  assert.ok(s.voice.on);
  s.all[0].onerror({ error: 'not-allowed' });
  assert.ok(!s.voice.on);
  assert.match(s.state, /not allowed/);
});
