import test from 'node:test';
import assert from 'node:assert/strict';
import { cameraParts } from '../web/devices.js';

test('cameraParts splits a picture the way the host joins it', () => {
  const parts = cameraParts(0x10102, new Uint8Array(16001).fill(7));
  assert.deepEqual(parts.map((p) => p.length), [16009, 10]);
  assert.deepEqual([...parts[1]], [0x22, 2, 1, 1, 2, 0, 5, 208, 2, 7]);
  assert.deepEqual(cameraParts(1, new Uint8Array(16000 * 64 + 1)), []);
});
