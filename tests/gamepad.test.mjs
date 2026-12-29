import test from 'node:test';
import assert from 'node:assert/strict';
import { encodeGamepad } from '../web/gamepad.js';

const buttons = (pressed, values = {}) => Array.from({ length: 17 }, (_, i) => ({ pressed: pressed.includes(i), value: values[i] ?? 0 }));

test('gamepad message has XInput bits, triggers and up-positive axes', () => {
  const bytes = encodeGamepad(2, { buttons: buttons([0, 3, 12, 16], { 6: 0.5, 7: 1 }), axes: [-1, -1, 0.5, 2] });
  const view = new DataView(bytes.buffer);
  assert.equal(bytes.length, 15);
  assert.deepEqual([...bytes.slice(0, 3)], [0x24, 2, 1]);
  assert.equal(view.getUint16(3, true), 0x1000 | 0x8000 | 0x0001 | 0x0400);
  assert.deepEqual([bytes[5], bytes[6]], [128, 255]);
  assert.deepEqual([7, 9, 11, 13].map((at) => view.getInt16(at, true)), [-32767, 32767, 16384, -32767]);
});

test('a pad that went away has no flags and no state', () => {
  assert.deepEqual([...encodeGamepad(1)], [0x24, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]);
});
