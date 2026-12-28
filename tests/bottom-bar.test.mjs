import test from 'node:test';
import assert from 'node:assert/strict';
import { textChunks } from '../web/bottom-bar.js';

test('textChunks keeps whole characters and one kind of line break', () => {
  assert.deepEqual(textChunks('a😀\r\nb', 2), ['a😀', '\nb']);
  assert.deepEqual(textChunks(''), []);
});
