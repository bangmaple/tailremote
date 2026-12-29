import test from 'node:test';
import assert from 'node:assert/strict';
import { markerPosition, pendingQuestion, readAi } from '../web/ai-control.js';

test('readAi drops what does not have the contract shape', () => {
  assert.deepEqual(readAi({ session: { id: 7 }, ask: 'x' }), { session: null, ask: null });
  const { session } = readAi({ session: { id: 's', name: {}, x: 2, y: 0.5 } });
  assert.deepEqual([session.name, session.x, session.y], ['', null, 0.5]);
});

test('a waiting session is asked about before a question', () => {
  const ask = { id: 'q', text: 'ok?' };
  assert.equal(pendingQuestion(readAi({ session: { id: 's', state: 'waiting' }, ask })).key, 'session:s');
  assert.equal(pendingQuestion(readAi({ session: { id: 's', state: 'active' }, ask })).key, 'ask:q');
  assert.equal(pendingQuestion(readAi({ session: { id: 's', state: 'paused' } })), null);
});

test('markerPosition follows the picture and hides outside the view', () => {
  const viewport = { left: 0, top: 0, width: 100, height: 100 };
  const zoomed = { left: -101, top: 10, width: 201, height: 51 };
  assert.deepEqual(markerPosition(zoomed, viewport, 1, 1), { left: 99, top: 60 });
  assert.equal(markerPosition(zoomed, viewport, 0, 0), null);
  assert.equal(markerPosition(null, viewport, 0.5, 0.5), null);
  assert.equal(markerPosition(zoomed, viewport, null, 0.5), null);
});
