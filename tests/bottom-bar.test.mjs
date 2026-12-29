import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { textChunks } from '../web/bottom-bar.js';

test('textChunks keeps whole characters and one kind of line break', () => {
  assert.deepEqual(textChunks('a😀\r\nb', 2), ['a😀', '\nb']);
  assert.deepEqual(textChunks(''), []);
});

test('the bar never calls window.close(), which blanks the agents layer in the iPhone app', () => {
  const source = readFileSync(new URL('../web/bottom-bar.js', import.meta.url), 'utf8');
  assert.doesNotMatch(source, /(?<![.\w$])close\(\)|window\.close\(/);
});
