import assert from 'node:assert/strict';
import fs from 'node:fs';
import vm from 'node:vm';
const loader = fs.readFileSync(new URL('../../platforms/web/static/perlin-loader.js', import.meta.url), 'utf8');
const from = loader.indexOf('  // The browser takes Escape for itself');
const block = loader.slice(from, loader.indexOf('  function setStatus', from));
const canvas = {};
function page() {
  const sent = [], listeners = {};
  let now = 1000, later = [];
  const document = {pointerLockElement: null, hidden: false, focused: true,
    hasFocus() {return this.focused;}, addEventListener(type, fn) {listeners[type] = fn;},
    exitPointerLock() {this.pointerLockElement = null; listeners.pointerlockchange();}};
  const window = {addEventListener(type, fn) {listeners[type] = fn;},
    dispatchEvent(event) {sent.push(`${event.type} ${event.code}`); listeners[event.type]?.(event);}};
  class KeyboardEvent {constructor(type, init) {Object.assign(this, init, {type});}}
  vm.runInNewContext(block, {document, window, KeyboardEvent, performance: {now: () => now},
    setTimeout: fn => later.push(fn)});
  return {sent, document,
    lock() {document.pointerLockElement = canvas; listeners.pointerlockchange();},
    free() {document.pointerLockElement = null; listeners.pointerlockchange();},
    press() {listeners.keydown({type: 'keydown', code: 'Escape'});},
    settle() {const due = later; later = []; now += 30; due.forEach(fn => fn());}};
}
let p = page();
p.lock(); p.free(); p.settle();
assert.deepEqual(p.sent, ['keydown Escape', 'keyup Escape'], 'the key the browser kept');
p.lock(); p.document.exitPointerLock(); p.settle();
assert.equal(p.sent.length, 2, 'the game opened a menu itself');
p = page();
p.lock(); p.press(); p.free(); p.settle();
assert.equal(p.sent.length, 0, 'a browser that passes the key on');
p = page();
p.lock(); p.document.focused = false; p.free(); p.settle();
assert.equal(p.sent.length, 0, 'another window');
p = page();
p.document.exitPointerLock(); p.lock(); p.free(); p.settle();
assert.equal(p.sent.length, 2, 'an old request does not count');
console.log('Escape reaches the game on the web');
