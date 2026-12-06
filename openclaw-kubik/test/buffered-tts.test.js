import assert from 'node:assert/strict';
import test from 'node:test';
import { DeviceSession } from '../src/session.js';
import { resolveAccount, channelSchema } from '../src/config.js';

const tick = () => new Promise(resolve => setImmediate(resolve));
const deferred = () => { let resolve; const promise = new Promise(r => { resolve = r; }); return { promise, resolve }; };
async function until(predicate) {
  for (let i = 0; i < 200; i++) {
    if (predicate()) return;
    await new Promise(resolve => setTimeout(resolve, 5));
  }
  assert.fail('condition not reached');
}
function fixture(t, { mode = 'buffered', scope = 'all', speak, dispatch, maxBufferSeconds = 120, voiceMode = 'classic' } = {}) {
  const events = [], frames = [], logs = [];
  let session;
  const ws = { readyState: 1, bufferedAmount: 0, close() { this.readyState = 3; }, send(data) {
    if (typeof data !== 'string') { frames.push(data); return; }
    const event = JSON.parse(data); events.push(event);
    if (event.t === 'speak_end') queueMicrotask(() => session.handleMessage({ t: 'played', gen: event.gen, ms: session.pacer.sentMs }));
    if (event.t === 'text') queueMicrotask(() => session.handleMessage({ t: 'shown', receipt: event.receipt }));
  } };
  const engine = { voiceMode, canSpeak: true, canListen: true, beginTurn() {}, append() {}, commit: async () => 'question',
    speak: speak ?? (async (_text, { onAudio }) => { onAudio(Buffer.alloc(4800)); return { cancelled: false }; }) };
  session = new DeviceSession({ ws, device: { id: 'kubik-test' }, engine, dispatch: dispatch ?? (async () => {}),
    sessionId: 's-1', volume: 100, playback: { mode, scope, maxBufferSeconds }, log: line => logs.push(line) });
  t.after(() => session.close());
  return { session, events, frames, logs };
}
test('buffered notification waits for all emotional segments before any speech', async t => {
  const gate = deferred();
  let calls = 0;
  const { session, events, frames, logs } = fixture(t, { speak: async (_text, { onAudio }) => {
    onAudio(Buffer.alloc(4800));
    if (++calls === 2) await gate.promise;
    onAudio(Buffer.alloc(4800)); return { cancelled: false };
  } });
  const done = session.notify('[[happy]] First sentence. [[sad]] Second sentence.');
  await until(() => calls === 2);
  assert.equal(frames.length, 0);
  assert.equal(events.some(e => e.t === 'speak'), false);
  gate.resolve();
  assert.equal((await done).status, 'played');
  assert.equal(session.pacer.sentMs, 400);
  assert.equal(events.filter(e => e.t === 'speak').length, 1);
  assert.ok(logs.some(l => l.includes('tts buffer ready') && l.includes('segments=2')));
});
test('buffered classic reply waits for agent completion even after TTS finishes', async t => {
  const gate = deferred();
  let generated = false;
  const { session, events, frames } = fixture(t, { dispatch: async ({ deliver }) => {
    await deliver('First sentence.'); await gate.promise; await deliver('Second sentence.');
  }, speak: async (_text, { onAudio }) => {
    onAudio(Buffer.alloc(4800)); generated = true; return { cancelled: false };
  } });
  session.handleMessage({ t: 'ptt', on: true, turn: 1 });
  session.handleMessage({ t: 'ptt', on: false, turn: 1 });
  await until(() => generated);
  await tick();
  assert.equal(frames.length, 0);
  gate.resolve();
  await until(() => events.some(e => e.t === 'speak_end'));
  assert.equal(session.pacer.sentMs, 200);
});
test('streaming mode sends audio before synthesis completes', async t => {
  const gate = deferred();
  const { session, frames } = fixture(t, { mode: 'streaming', speak: async (_text, { onAudio }) => {
    onAudio(Buffer.alloc(4800)); await gate.promise; return { cancelled: false };
  } });
  const done = session.notify('Hello.');
  await until(() => frames.length > 0);
  gate.resolve();
  assert.equal((await done).status, 'played');
});
test('cancelled buffered synthesis cannot play stale audio', async t => {
  const gate = deferred();
  let started = false;
  const { session, events, frames } = fixture(t, { speak: async (_text, { onAudio }) => {
    onAudio(Buffer.alloc(4800)); started = true; await gate.promise;
    onAudio(Buffer.alloc(4800)); return { cancelled: false };
  } });
  const done = session.notify('Cancel me.');
  await until(() => started);
  session.handleMessage({ t: 'cancel' });
  gate.resolve();
  assert.equal((await done).status, 'interrupted');
  assert.equal(frames.length, 0);
  assert.equal(events.some(e => e.t === 'speak'), false);
});
for (const failure of ['overflow', 'empty', 'error']) {
  test('buffered ' + failure + ' falls back to text without partial audio', async t => {
    const { session, frames } = fixture(t, { maxBufferSeconds: 5, speak: async (_text, { onAudio }) => {
      if (failure === 'overflow') onAudio(Buffer.alloc(5 * 48000 + 2));
      if (failure === 'error') { onAudio(Buffer.alloc(4800)); throw Error('provider failed'); }
      return { cancelled: false };
    } });
    assert.equal((await session.notify('Show this.')).status, 'shown');
    assert.equal(frames.length, 0);
  });
}
test('playback defaults to original streaming and exposes bounded configuration', () => {
  assert.deepEqual(resolveAccount({ channels: { kubik: {} } }).playback, { mode: 'streaming', scope: 'all', maxBufferSeconds: 120 });
  assert.equal(channelSchema.properties.playback.properties.maxBufferSeconds.maximum, 120);
});
