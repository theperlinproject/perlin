import assert from 'node:assert/strict';
import fs from 'node:fs';
import vm from 'node:vm';
const loader = fs.readFileSync(new URL('../platforms/web/static/perlin-loader.js', import.meta.url), 'utf8');
const canvas = {}, other = {};
let handler;
const document = {pointerLockElement: null, addEventListener(type, fn, capture) {
  assert.equal(type, 'contextmenu'); assert.equal(capture, true); handler = fn;
}};
const block = loader.slice(loader.indexOf("  document.addEventListener('contextmenu'"), loader.indexOf('  var statusEl'));
vm.runInNewContext(block, {document, el: id => id === 'canvas' ? canvas : null});
function cancelled(target) {let result=false; handler({target, preventDefault(){result=true;}}); return result;}
assert.equal(cancelled(canvas), true);
assert.equal(cancelled(other), false);
document.pointerLockElement=canvas;
assert.equal(cancelled(other), true);
console.log('Game canvas context menu policy passed');
