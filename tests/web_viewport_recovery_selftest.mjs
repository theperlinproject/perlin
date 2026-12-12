import assert from 'node:assert/strict';
import fs from 'node:fs';
import vm from 'node:vm';
const loader=fs.readFileSync(new URL('../platforms/web/static/perlin-loader.js',import.meta.url),'utf8');
const source=loader.slice(loader.indexOf('  function canvasViewport('),loader.indexOf('  async function start()'));
let bounds={width:1083,height:776}, events=0, observed, jobs=[], clock=1, fallbacks=0, released=0, revoked=[];
function node(){ return {children:[],listeners:{},appendChild(c){this.children.push(c);c.parent=this;},remove(){this.parent.children=this.parent.children.filter(c=>c!==this);},addEventListener(k,fn){this.listeners[k]=fn;},get firstElementChild(){return this.children[0]}}; }
const canvas={getBoundingClientRect:()=>bounds,width:1354,height:970}, downloads=node();
const listeners={};
const window={devicePixelRatio:1.25,addEventListener(k,fn){listeners[k]=fn;},requestAnimationFrame(fn){jobs.push(fn);},dispatchEvent(e){events++;listeners[e.type]?.();},ResizeObserver:true,visualViewport:{addEventListener(k,fn){this[k]=fn;}}};
const document={hidden:false,pointerLockElement:canvas,exitPointerLock(){released++;this.pointerLockElement=null;},createElement:node,addEventListener(){}};
const sandbox={window,document,Module:{},ResizeObserver:class{constructor(fn){observed=fn;}observe(c){assert.equal(c,canvas);}},Event,el:id=>id==='canvas'?canvas:downloads,Blob,URL:{createObjectURL:()=> 'blob:test',revokeObjectURL:u=>revoked.push(u)},performance:{now:()=>clock},webGpuFailure:()=>fallbacks++,setTimeout:fn=>jobs.push(fn)};
vm.createContext(sandbox);vm.runInContext(source,sandbox);
function flush(){const pending=jobs;jobs=[];for(const job of pending)job();}
bounds={width:1536,height:776};assert.deepEqual(Array.from(sandbox.canvasViewport(canvas,1.25)),[1536,776,1920,970]);
window.devicePixelRatio=2;assert.deepEqual(Array.from(sandbox.canvasViewport(canvas,2)),[1536,776,3072,1552]);assert.equal(events,0);assert.equal(canvas.width,1354);
const ready=(value,elapsed)=>{clock+=elapsed;sandbox.reportGpuFrameReady(value);};
ready(false,0);for(let i=0;i<30;i++)ready(false,100);assert.equal(fallbacks,0);
ready(true,100);for(let i=0;i<190;i++)ready(false,100);assert.equal(fallbacks,0);
document.hidden=true;ready(false,100);document.hidden=false;ready(false,1500);assert.equal(fallbacks,0);
for(let i=0;i<201;i++)ready(false,100);assert.equal(fallbacks,1);
sandbox.offerDownload('shot.bmp',new Uint8Array([1,2,3]));assert.equal(downloads.children.length,1);assert.equal(downloads.children[0].children[0].download,'shot.bmp');assert.equal(released,1);assert.equal(revoked.length,0);
for(let i=0;i<5;i++)sandbox.offerDownload('shot'+i,new Uint8Array([1]));assert.equal(downloads.children.length,4);assert.equal(revoked.length,2);
downloads.children[0].children[0].listeners.click();flush();assert.equal(downloads.children.length,3);
console.log('Web viewport resize, sustained-stall watchdog, and user-activated downloads passed');
