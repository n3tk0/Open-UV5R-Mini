// Only an ordinary, complete transfer with a final 0x88 can offer recovery.
// No stock files or serial port.
import assert from 'node:assert/strict';
import { jlCrypt } from '../web/lib/ufw.js';
import { flashRadio, frame, CMD_BAUD, CMD_LENGTH, CMD_DATA, CMD_RESULT, RECOVER } from '../web/lib/flasher.js';

const image = new Uint8Array(0x7b200);
const hdr = Buffer.alloc(0x40), rec = Buffer.alloc(0x50);
hdr.writeUInt16LE(1, 8);
rec.writeUInt32LE(0x200, 8);
rec.writeUInt32LE(0x7b000, 12);
rec.write('flash.bin', 0x40);
image.set(jlCrypt(hdr));
image.set(jlCrypt(rec), 0x40);

for (const test of ['full', 'duplicate', 'new erase', 'other error', 'success', 'extra bytes', 'wrong length']) {
  const complete = test === 'full';
  const packets = [frame(CMD_BAUD), frame(CMD_LENGTH, [0, 0x80, 7, 0])];
  if (test === 'wrong length') packets[1] = frame(CMD_LENGTH, [0, 0, 7, 0]);
  for (let off = 0x7b000; off >= 0x3200; off -= 512) {
    const read = Buffer.alloc(8);
    if (test === 'new erase' && off === 0x3200) packets.push(packets[1]);
    read.writeUInt32LE(test === 'duplicate' && off === 0x3200 ? 0x7b000 : off);
    read.writeUInt32LE(512, 4);
    packets.push(frame(CMD_DATA, read));
  }
  const result = frame(CMD_RESULT, test === 'extra bytes' ? [0x88, 0] :
    [test === 'success' ? 0 : test === 'other error' ? 0x87 : 0x88]);
  packets.push(result);
  let last;
  const link = { read: () => packets.shift(), write: b => { last = b; }, setBaud: () => {} };
  const [ok, msg, offer] = await flashRadio(link, image, { replyDelay: 0 });
  assert.equal(ok, test === 'success', test);
  assert.equal(offer, complete, test);
  assert.deepEqual(last, result);
  assert.equal(msg.includes('retained resources'), complete);
  assert.equal(msg.includes(RECOVER), !complete && !ok);
}
console.log('Web flasher 0x88 with complete and incomplete transfers: OK');
