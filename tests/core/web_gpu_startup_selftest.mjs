import assert from 'node:assert/strict';
import fs from 'node:fs';
import vm from 'node:vm';
const loader = fs.readFileSync(new URL('../../platforms/web/static/perlin-loader.js', import.meta.url), 'utf8');
const source = loader.slice(loader.indexOf('  function rendererPreference()'), loader.indexOf('  // Static hosting needs no relay configuration.'));
async function run({saved={}, query='', mode='good', installed=false, tint=false}={}) {
  let requests=0, canvases=0, destroyed=0, submits=0, released=0;
  const device = {
    lost:new Promise(()=>{}), addEventListener(){}, pushErrorScope(){},
    popErrorScope: async()=>mode==='validation'?{message:'validation failed'}:null,
    queue:{submit(){submits++;},onSubmittedWorkDone:async()=>{}},
    createCommandEncoder:()=>({beginRenderPass:()=>({end(){}}),finish:()=>({})}),
    destroy(){destroyed++;}
  };
  const adapter = {info:{vendor:'intel',description:'Intel GPU',isFallbackAdapter:mode==='software'},features:new Set(['shader-f16']),limits:{maxTextureDimension2D:8192},requestDevice:async(options)=>{
    assert.equal(options.requiredFeatures[0],'shader-f16'); assert.equal(options.requiredLimits.maxTextureDimension2D,8192);
    if(mode==='device-fail') throw Error('device rejected'); return device;
  }};
  const Module = {FS:{readFile:()=>JSON.stringify(saved),stat(name){if (!installed || !name.endsWith('custom.zip')) throw Error('missing'); return {}; }}, _perlin_web_has_tint:()=>tint?1:0};
  const context = vm.createContext({Module, DATA_DIR:'/perlin',location:{href:'https://example.test/perlin/'+query},URL, setTimeout,clearTimeout,performance,
    console:{info(){},warn(){}},navigator:mode==='missing'?{}:{gpu:{requestAdapter:async()=>{requests++; return mode==='no-adapter'?null:adapter;},getPreferredCanvasFormat:()=> 'bgra8unorm'}},
    document:{createElement(tag){assert.equal(tag,'canvas');canvases++;return{getContext(type){assert.equal(type,'webgpu');return{configure(){},getCurrentTexture:()=>({createView:()=>({})}),unconfigure(){released++;}};}};}},GPUTextureUsage:{RENDER_ATTACHMENT:16,COPY_SRC:1}});
  const result=await vm.runInContext(source+'\nacquireWebGpu()',context);
  return {result,requests,canvases,destroyed,submits,released,Module};
}
for(const opts of [{mode:'missing'},{mode:'no-adapter'},{mode:'software'},{mode:'device-fail'},{mode:'validation'}]) {
  const r=await run(opts); assert.equal(r.result,false); assert.equal(r.Module.preinitializedWebGPUDevice,null); assert.equal(r.Module.perlinRendererOverride,'gles');
  if(opts.mode==='validation') {assert.equal(r.destroyed,1);assert.equal(r.released,1);}
}
for(const opts of [{query:'?renderer=webgl'},{saved:{renderer:'gles'}},{saved:{renderer:'auto',shaderPack:'custom.zip'},installed:true}]) {
  const r=await run(opts);assert.equal(r.requests,0);assert.equal(r.result,false);
}
for(const opts of [{},{saved:null},{saved:{shaderPack:123}},{saved:{renderer:'auto',shaderPack:'custom.zip'}},{saved:{renderer:'auto',shaderPack:'custom.zip'},installed:true,tint:true},{query:'?renderer=webgpu',saved:{shaderPack:'custom.zip'}}]) {
  const r=await run(opts); assert.equal(r.result,true); assert.equal(r.canvases,1);assert.equal(r.submits,2);assert.equal(r.released,1);assert.equal(r.Module.perlinWebGpuInfo.name,'Intel GPU');
}
console.log('WebGPU hardware, fallback, temporary canvas and renderer preference tests passed');
