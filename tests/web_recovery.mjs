// Simulated V0.05 loader. No serial port or radio.
import { readFileSync } from 'node:fs';
import assert from 'node:assert/strict';
import { makeRecovery } from '../web/lib/recovery.js';
import { jlCrypt, needsRescueWarning, updateModeStatus } from '../web/lib/ufw.js';
import { flashRadio, frame, CMD_BAUD, CMD_LENGTH, CMD_DATA, CMD_RESULT } from '../web/lib/flasher.js';

// The warning depends on the detected Open marker, even if its description changes.
const encoder = new TextEncoder();
const stockApp = encoder.encode('stock');
for (const [kind, ranges] of [['nrf', 'A000-7B000,FA000-FE000'], ['nrfb05', 'A000-7B000,F9000-FD000']]) {
  const [mode, detail] = updateModeStatus(encoder.encode('OPENUV5R-UPDATE-MODE/1 writes=' + ranges + ';'), stockApp, kind);
  assert.equal(mode, 'ours');
  assert.equal(needsRescueWarning([['Update mode', true, detail]]), true);
  const [stockMode, stockDetail] = updateModeStatus(stockApp, stockApp, kind);
  assert.equal(stockMode, 'stock');
  assert.equal(needsRescueWarning([['Update mode', true, stockDetail]]), false);
  assert.equal(updateModeStatus(encoder.encode('OPENUV5R-UPDATE-MODE/1 writes=0-FFFFF;'), stockApp, kind)[0], 'none');
}

const image = new Uint8Array(0x7b200);
const hdr = Buffer.alloc(0x40), rec = Buffer.alloc(0x50);
hdr.writeUInt16LE(1, 8);
rec.writeUInt32LE(0x200, 8);
rec.writeUInt32LE(0x7b000, 12);
rec.write('flash.bin', 0x40);
image.set(jlCrypt(hdr));
image.set(jlCrypt(rec), 0x40);
const read = off => {
  const request = Buffer.alloc(8);
  request.writeUInt32LE(off);
  request.writeUInt32LE(512, 4);
  return frame(CMD_DATA, request);
};
const length = frame(CMD_LENGTH, [0, 0x80, 7, 0]);
const hello = frame(CMD_BAUD), done = frame(CMD_RESULT, [0]);
const start = [hello, read(0), read(0x3200)];
let clock = 0;
Object.defineProperty(globalThis, 'performance', { value: { now: () => clock } });
async function attempt(packets, success, writes) {
  const sent = [];
  const link = {
    read(ms) { clock += ms; return packets.shift() || new Uint8Array(); },
    write(b) { sent.push(b[4]); },
    setBaud() { assert.fail('loader recovery must stay at 9600'); }
  };
  const [ok, message, offer] = await flashRadio(link, image, { recovery: true, replyDelay: 0 });
  assert.equal(ok, success, message);
  assert.ok(!offer, 'never suggest a second recovery');
  assert.equal(sent.length, writes);
}
await attempt([], false, 0);
await attempt([hello, length], false, 1);
await attempt([...start, frame(CMD_LENGTH, [0, 0, 7, 0])], false, 3);
await attempt([...start, length, read(0x7b000), done], false, 6);
await attempt([...start, length, length], false, 4);
await attempt([...start, length, hello], false, 4);
const blocks = Array.from({ length: 960 }, (_, i) => read(0x7b000 - 512 * i));
await attempt([...start, length, ...blocks, frame(CMD_RESULT, [0x88])], false, 965);
// An impossible inbound length must not stall parsing of the next valid frame.
await attempt([Uint8Array.of(0xaa, 0x55, 0xff, 0xff), ...start, length, ...blocks, done], true, 965);
console.log('Recovery session, input resynchronisation and refusal cases passed.');

// The loader accepts two full-sized hellos, asks for the first header,
// repeats it and gives up with 0x87. All timings below use the fake clock.
async function cable(name, lost = 0) {
  const events = [[0, hello]], sent = [], answers = [];
  let checked = false, cancel = false;
  const event = (ms, data) => events.push([ms, data]);
  const link = {
    read(ms) {
      if (!events.length || events[0][0] > ms) {
        if (events.length) events[0][0] -= ms;
        clock += ms;
        return new Uint8Array();
      }
      const [delay, data] = events.shift();
      clock += delay;
      return data;
    },
    write(packet) {
      if (checked) { answers.push(packet[4]); return; }
      assert.equal(packet[4], CMD_BAUD);
      assert.equal(packet.length, 527);
      assert.equal(Buffer.from(packet).readUInt32LE(5), 9600);
      assert.deepEqual(frame(CMD_BAUD, packet.slice(5, -2)), packet);
      sent.push(packet);
      const n = sent.length;
      assert.ok(n <= 50);
      if (name === 'cancel') { cancel = true; return; }
      if (name === 'silent') return;
      if (name === 'stale') return event(10, hello);
      if (name === 'erase') return event(560, length);
      if (name === 'bad length') return event(560, Uint8Array.of(0xaa, 0x55, 9, 2));
      if (name === 'early read') return event(560, read(0));
      if (n <= lost || (n - lost) % 2) return event(n <= lost ? 820 : 560, hello);
      event(560, name === 'wrong offset' ? read(0x3200) : read(0));
      event(820, read(0));
      event(820, frame(CMD_RESULT, [0x87]));
      if (n === 50 && name === 'no restart') return;
      event(850, hello);
      if (n === 50) for (const data of [...start.slice(1), length, ...blocks, done]) event(10, data);
    },
    setBaud() { assert.fail('rate changed'); }
  };
  const success = name === 'good';
  const [ok] = await flashRadio(link, image, { recovery: true, checkCable: true, replyDelay: 0,
    checked() { checked = true; }, cancelled: () => cancel
  }).catch(e => {
    if (!/cancelled|Damaged frame/i.test(e.message)) throw e;
    return [false];
  });
  assert.equal(checked, success, name);
  assert.equal(ok, success, name);
  assert.equal(answers.length, success ? 965 : 0, name);
  if (success) assert.equal(sent.length, 50);
}
await cable('good');
await cable('good', 2);
await cable('loss', 4);
for (const why of ['cancel', 'silent', 'stale', 'erase', 'bad length', 'early read', 'wrong offset', 'no restart'])
  await cable(why);
assert.equal((await flashRadio({}, image, { checkCable: true }))[0], false);
console.log('Cable check: 50/50, 48/50, gating, failure and cancellation passed.');

if (process.argv.length > 2) {
  const [, , stockPath, openPath, expectedPath] = process.argv;
  const bytes = p => Uint8Array.from(readFileSync(p));
  const stock = bytes(stockPath), normal = bytes(openPath);
  const patch = JSON.parse(readFileSync('web/vendor/mm9pdy/uv5rmini-fw-to-stock-nrfb-v0.05-hw1.7-1.1.2.patch.json'));
  const recovered = await makeRecovery(stock, patch, normal);
  assert.deepEqual(normal, bytes(openPath));
  assert.deepEqual(stock, bytes(stockPath));
  assert.ok(Buffer.from(recovered).equals(readFileSync(expectedPath)));
  await assert.rejects(makeRecovery(stock, patch, recovered));
  await assert.rejects(makeRecovery(stock, patch, stock));
  normal[0x3200] ^= 1;
  await assert.rejects(makeRecovery(stock, patch, normal));
  await assert.rejects(makeRecovery(new Uint8Array(512), patch, normal));
  console.log('Matches Python byte for byte. Original inputs intact. Invalid files refused.');
}
