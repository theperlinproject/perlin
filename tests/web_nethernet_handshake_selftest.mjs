import assert from 'node:assert/strict';
import fs from 'node:fs';
import vm from 'node:vm';

const heap = new Uint8Array(new SharedArrayBuffer(65536));
let next = 1024, closed = [], received = [], peers = [], incomplete = false, timers = [];
class Channel {
    constructor(label, options) { this.label = label; this.options = options; this.readyState = 'connecting'; this.frames = []; }
    open() { this.readyState = 'open'; this.onopen(); }
    send(bytes) {
        assert.equal(this.readyState, 'open');
        assert.ok(bytes.buffer instanceof ArrayBuffer);
        if (this.rejectSend) throw new Error('test send failure');
        this.frames.push(Array.from(bytes));
    }
    close() { this.readyState = 'closed'; this.onclose(); }
}
class Peer {
    constructor() { this.channels = []; this.iceGatheringState = incomplete ? 'gathering' : 'complete'; this.sctp = { maxMessageSize: 65536 }; peers.push(this); }
    createDataChannel(label, options) { const ch = new Channel(label, options); this.channels.push(ch); return ch; }
    async createOffer() { return { type: 'offer', sdp: 'v=0\r\n' }; }
    async setLocalDescription(desc) { this.localDescription = desc; }
    async setRemoteDescription(desc) { this.remoteDescription = desc; }
    close() { for (const ch of this.channels) ch.close(); }
}
const library = {};
const context = vm.createContext({
    LibraryManager: { library }, mergeInto: Object.assign, RTCPeerConnection: Peer,
    HEAPU8: heap, HEAPF64: new Float64Array(heap.buffer), ArrayBuffer, Uint8Array, console,
    UTF8ToString: ptr => Buffer.from(heap.subarray(ptr, heap.indexOf(0, ptr))).toString(),
    stringToUTF8: (s, ptr, max) => { const bytes = Buffer.from(s).subarray(0, max - 1); heap.set(bytes, ptr); heap[ptr + bytes.length] = 0; return bytes.length; },
    Module: { _malloc: n => { const p = next; next += n; return p; }, _free: () => {},
        _perlin_nn_on_closed: generation => closed.push(generation),
        _perlin_nn_on_message: (generation, p, n, reliable) => received.push([generation, Array.from(heap.slice(p, p+n)), reliable]) },
    setTimeout: fn => { timers.push(fn); return timers.length; }, clearTimeout: id => { timers[id-1] = null; }
});
vm.runInContext(fs.readFileSync(new URL('../platforms/web/library_nethernet.js', import.meta.url), 'utf8'), context);
const call = (name, ...args) => library['perlin_nn_js_' + name](...args);
const settle = () => new Promise(resolve => setImmediate(resolve));
heap.set(Buffer.from('v=0\r\n\0'), 16);
call('begin', 1, 0);
await settle();
assert.equal(call('state', 1), 2);
assert.equal(call('offer', 1, 32, 64), 5);
call('set_answer', 1, 16);
await settle();
assert.equal(call('state', 1), 5);
assert.equal(call('send', 1, 16, 5, 1), 0);
peers[0].channels[0].open();
assert.equal(call('state', 1), 5);
peers[0].channels[1].open();
assert.equal(call('state', 1), 3);
assert.equal(call('max_message', 1), 65536);
heap.set([0, 6, 193, 1, 0, 0, 8, 177], 128);
assert.equal(call('send', 1, 128, 8, 1), 1);
assert.deepEqual(peers[0].channels[0].frames, [[0, 6, 193, 1, 0, 0, 8, 177]]);
peers[0].channels[0].onmessage({ data: new Uint8Array([0, 2, 143]).buffer });
assert.deepEqual(received, [[1, [0, 2, 143], 1]]);
peers[0].channels[0].rejectSend = true;
assert.equal(call('send', 1, 128, 8, 1), 0);
assert.equal(call('state', 1), 4);
assert.deepEqual(closed, [1]);
assert.ok(call('error', 1, 256, 256) > 0);
assert.match(Buffer.from(heap.subarray(256, heap.indexOf(0, 256))).toString(), /send failed.*sent=1, received=1/);
call('begin', 2, 0);
await settle();
call('close', 1);
call('begin', 1, 0);
assert.equal(call('state', 2), 2);
assert.equal(call('state', 1), 0);
peers[0].channels[0].onmessage({ data: new Uint8Array([9]).buffer });
assert.equal(received.length, 1);
call('set_answer', 2, 16);
// Channel-open events can precede the completion of setRemoteDescription.
peers[1].channels[0].open();
peers[1].channels[1].open();
await settle();
assert.equal(call('state', 2), 3);
call('close', 2);
assert.equal(call('state', 2), 0);
assert.deepEqual(closed, [1]);
incomplete = true;
call('begin', 3, 0);
await settle();
assert.equal(call('state', 3), 1);
assert.equal(call('offer', 3, 32, 64), 0);
peers.at(-1).iceGatheringState = 'complete';
peers.at(-1).onicegatheringstatechange();
assert.equal(call('state', 3), 2);
assert.equal(timers.at(-1), null);
call('close', 3);
call('begin', 4, 0);
await settle();
assert.equal(call('state', 4), 1);
timers.at(-1)();
assert.equal(call('state', 4), 4);
assert.equal(call('offer', 4, 32, 64), 0);
console.log('Web NetherNet handshake and complete-ICE timeout regression passed');
