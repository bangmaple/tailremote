import assert from 'node:assert/strict';
import { test } from 'node:test';
import { isImeText } from '../web/input-soft-keyboard.js';

test('isImeText', () => {
  for (const [code, key, want] of [
    ['KeyA', 'á', true], ['KeyA', 'ệ', true], ['KeyA', '\u202f', true], ['KeyA', 't', true],
    ['KeyA', 'a', false], ['KeyA', 'A', false], ['KeyS', 's', false], ['Backspace', 'Backspace', false],
  ]) assert.equal(isImeText({ code, key }), want, `${code} ${key}`);
  assert.equal(isImeText({ code: 'KeyA', key: 'á', metaKey: true }), false);
});
