import assert from 'node:assert/strict';
import fs from 'node:fs';
import vm from 'node:vm';
const loader = fs.readFileSync(new URL('../../platforms/web/static/perlin-loader.js', import.meta.url), 'utf8');
const from = loader.indexOf('  function lockRawMouse');
const block = loader.slice(from, loader.indexOf("  lockRawMouse(el('canvas'))", from));
function locked(answer) {
  const asked = [];
  const canvas = {requestPointerLock(options) {asked.push(options ? 'raw' : 'usual'); return answer(options);}};
  vm.runInNewContext(`${block}; lockRawMouse(canvas);`, {canvas});
  return {canvas, asked};
}
const refuse = name => Promise.reject(Object.assign(new Error(name), {name}));
let page = locked(() => Promise.resolve());
await page.canvas.requestPointerLock();
assert.deepEqual(page.asked, ['raw']);
page = locked(options => options ? refuse('NotSupportedError') : Promise.resolve());
await page.canvas.requestPointerLock();
await page.canvas.requestPointerLock();
assert.deepEqual(page.asked, ['raw', 'usual', 'usual'], 'a system without it is asked once');
page = locked(() => refuse('SecurityError'));
await page.canvas.requestPointerLock();
await page.canvas.requestPointerLock();
assert.deepEqual(page.asked, ['raw', 'raw'], 'a refusal for now keeps the raw mouse');
page = locked(() => undefined);
page.canvas.requestPointerLock();
assert.deepEqual(page.asked, ['raw'], 'older browsers answer nothing');
console.log('Raw mouse movement on the web passed');
