import assert from 'node:assert/strict';
import fs from 'node:fs';
import vm from 'node:vm';
const loader=fs.readFileSync(new URL('../../platforms/web/static/perlin-loader.js',import.meta.url),'utf8');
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
// A browser that looks for finished work only when something is submitted.
const timers=[];let empty=0;
const lateCreate=vm.runInNewContext(source+'\ncreateWebGpuFrameGate',{console,setTimeout:fn=>timers.push(fn)});
pending=[];
const quiet={queue:{submit(list){assert.equal(list.length,0);empty++;pending.splice(0).forEach(p=>p.resolve());},onSubmittedWorkDone:device.queue.onSubmittedWorkDone}};
const late=lateCreate(quiet,e=>failures.push(e),true);
late.submit();late.submit();assert.equal(late.ready(2),false);assert.equal(timers.length,1);
timers.shift()();await Promise.resolve();assert.equal(late.ready(2),true);assert.equal(empty,1);
timers.shift()();assert.equal(timers.length,0);assert.equal(empty,1);
const prompt=lateCreate(quiet,e=>failures.push(e),false);prompt.submit();assert.equal(timers.length,0);
const core=fs.readFileSync(new URL('../../src/client/systems/renderer/gpu/device/GpuFrame.cpp',import.meta.url),'utf8');
const render=fs.readFileSync(new URL('../../src/client/systems/renderer/gpu/passes/Frame.cpp',import.meta.url),'utf8');
assert.match(core,/device->end_frame\(\);\s*#ifdef __EMSCRIPTEN__\s*if \(settings.api == api::webgpu\)\s*perlin_web_gpu_submit_frame\(\)/);
assert.match(core,/emscripten_webgl_get_drawing_buffer_size\(ctx, &bw, &bh\)/);
assert.match(render,/browserReady < 0 \? nativeReady : browserReady != 0/);
console.log('Browser queue backpressure, out-of-order callbacks, low-latency ring reuse, and device loss passed');
