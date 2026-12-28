import assert from 'node:assert/strict';
import { test } from 'node:test';
import { charToKey, isHardwareKey, isImeText } from '../web/input-soft-keyboard.js';

test('isImeText', () => {
  for (const [code, key, want] of [
    ['KeyA', 'á', true], ['KeyA', 'ệ', true], ['KeyA', '\u202f', true], ['KeyA', 't', true],
    ['KeyA', 'a', false], ['KeyA', 'A', false], ['KeyS', 's', false], ['Backspace', 'Backspace', false],
  ]) assert.equal(isImeText({ code, key }), want, `${code} ${key}`);
  assert.equal(isImeText({ code: 'KeyA', key: 'á', metaKey: true }), false);
});

test('charToKey', () => {
  assert.deepEqual(charToKey('s'), { code: 'KeyS', shift: false });
  assert.deepEqual(charToKey('W'), { code: 'KeyW', shift: true });
  assert.deepEqual(charToKey('?'), { code: 'Slash', shift: true });
  assert.deepEqual(charToKey(' '), { code: 'Space', shift: false });
  assert.equal(charToKey('\u1ec7'), null);
});

test('isHardwareKey', () => {
  const caps = { getModifierState: () => true };
  for (const [event, want] of [
    [{ code: 'KeyA', key: 'a' }, true], [{ code: 'KeyA', key: 'A', shiftKey: true }, true],
    [{ code: 'KeyA', key: 'A', ...caps }, true], [{ code: 'ArrowUp', key: 'ArrowUp' }, true],
    [{ code: 'Slash', key: '?', shiftKey: true }, true], [{ code: 'KeyC', key: 'ç', altKey: true }, true],
    [{ code: 'Slash', key: '?' }, false], [{ code: 'KeyA', key: 'ă' }, false],
    [{ code: 'KeyA', key: 'A' }, false], [{ code: '', key: 'a' }, false], [{ code: 'Unidentified', key: 'a' }, false],
  ]) assert.equal(isHardwareKey(event), want, JSON.stringify(event));
});
