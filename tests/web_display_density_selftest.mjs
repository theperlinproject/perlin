import assert from 'node:assert/strict';
import fs from 'node:fs';
import vm from 'node:vm';
const loader = fs.readFileSync(new URL('../platforms/web/static/perlin-loader.js', import.meta.url), 'utf8');
const source = loader.slice(loader.indexOf('  function canvasViewport('), loader.indexOf('  // Downloads may be blocked'));
const measure = vm.runInNewContext(source + '\ncanvasViewport');
let bounds = {width:1083,height:776};
const canvas = {width:1354,height:970,getBoundingClientRect:()=>bounds};
for (const [width,height,dpr,expected] of [
  [1083,776,1.25,[1083,776,1354,970]],
  [748,776,1.25,[748,776,935,970]],
  [1536,776,1.25,[1536,776,1920,970]],
  [1536,776,2,[1536,776,3072,1552]],
  [700.4,776.2,1.25,[700,776,876,970]],
  [0,0,1,[0,0,0,0]],
  [100,200,NaN,[100,200,100,200]],
]) {
  bounds={width,height};
  assert.deepEqual(Array.from(measure(canvas,dpr)),expected);
  assert.equal(canvas.width,1354);assert.equal(canvas.height,970);
}
const platform=fs.readFileSync(new URL('../src/client/platform/sdl/AppPlatform_SDL.cpp',import.meta.url),'utf8');
assert.ok(!platform.includes('SDL_SetWindowFillDocument(window, true)'));
assert.match(platform,/emscripten_get_canvas_element_size\("#canvas", &canvasW, &canvasH\)/);
assert.match(platform,/next\.pixels = \{canvasW, canvasH\}/);
console.log('Web viewport and DPR polling, backing size verification, and SDL ownership passed');
