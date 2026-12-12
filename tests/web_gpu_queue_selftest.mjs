import assert from 'node:assert/strict';
import fs from 'node:fs';
import vm from 'node:vm';
const loader=fs.readFileSync(new URL('../platforms/web/static/perlin-loader.js',import.meta.url),'utf8');
const source=loader.slice(loader.indexOf('  function createWebGpuFrameGate('),loader.indexOf('  async function acquireWebGpu()'));
const create=vm.runInNewContext(source+'\ncreateWebGpuFrameGate');
let pending=[], failures=[];
const device={queue:{onSubmittedWorkDone(){return new Promise((resolve,reject)=>pending.push({resolve,reject}));}}};
const gate=create(device,e=>failures.push(e));
assert.equal(gate.ready(2),true);gate.submit();assert.equal(gate.ready(2),true);gate.submit();assert.equal(gate.ready(2),false);
// A later work-done promise implies completion of all earlier submissions.
pending[1].resolve();await Promise.resolve();assert.equal(gate.ready(1),true);
pending[0].resolve();await Promise.resolve();assert.equal(gate.stats().completed,2);
for(let i=0;i<1000;i++){
  assert.equal(gate.ready(1),true);gate.submit();assert.equal(gate.ready(1),false);
  pending.at(-1).resolve();await Promise.resolve();
}
assert.equal(gate.stats().submitted,1002);assert.equal(gate.stats().completed,1002);
gate.submit();pending.at(-1).reject(new Error('device lost'));await Promise.resolve();
assert.equal(gate.ready(2),false);assert.equal(failures.length,1);gate.submit();assert.equal(gate.stats().submitted,1003);
const core=fs.readFileSync(new URL('../src/client/systems/renderer/gpu/GpuFrame.cpp',import.meta.url),'utf8');
const render=fs.readFileSync(new URL('../src/client/systems/renderer/gpu/passes/Frame.cpp',import.meta.url),'utf8');
assert.match(core,/device->end_frame\(\);\s*#ifdef __EMSCRIPTEN__\s*if \(settings.api == api::webgpu\)\s*perlin_web_gpu_submit_frame\(\)/);
assert.match(core,/emscripten_webgl_get_drawing_buffer_size\(ctx, &bw, &bh\)/);
assert.match(render,/browserReady < 0 \? nativeReady : browserReady != 0/);
console.log('Browser queue backpressure, out-of-order callbacks, low-latency ring reuse, and device loss passed');
