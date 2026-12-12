import assert from 'node:assert/strict';
import fs from 'node:fs';
import vm from 'node:vm';
import { createHash, webcrypto } from 'node:crypto';
const loader = fs.readFileSync(new URL('../platforms/web/static/perlin-loader.js', import.meta.url), 'utf8');
const code = loader.slice(loader.indexOf('  function programmerArtReady()'), loader.indexOf('  async function ensureClientAssets()'));
const original = Uint8Array.from([80,75,3,4,...Array(36).fill(13)]);
const hash = createHash('sha1').update(original).digest('hex');
const version = {assetIndex:{url:'https://example.invalid/index'}};
const path = '/perlin/texturepacks/perlin-programmer-art.zip';
async function run({cached, bad=false, missing=false, oldName=false, invalidHash=false}={}) {
  let bytes=cached, indexes=0, downloads=0, writes=0, opens=0, closes=0;
  const context = vm.createContext({PROGRAMMER_ART:path, version, crypto:webcrypto, Uint8Array,
    Module:{FS:{stat(p){assert.equal(p,path); if(!bytes) throw Error('missing'); return {size:bytes.length};},open(){opens++;return {};},read(f,b){b.set(bytes.slice(0,4));return 4;},close(){closes++;}}},
    fetchJson:async url=>{indexes++;assert.equal(url,version.assetIndex.url);return {objects:missing?{}:{['minecraft/resourcepacks/'+(oldName?'programer':'programmer')+'_art.zip']:{hash:invalidHash?'bad':hash,size:original.length}}};},
    fetch:async url=>{downloads++;assert.equal(url,'https://resources.download.minecraft.net/'+hash.slice(0,2)+'/'+hash);const a=original.slice();if(bad)a[5]^=1;return {ok:true,arrayBuffer:async()=>a.buffer};},
    writeFile(p,b){assert.equal(p,path);writes++;bytes=b;}
  });
  let error;try{await vm.runInContext(code+'\nensureProgrammerArt(version)',context);}catch(e){error=e;}
  return {bytes,indexes,downloads,writes,error,opens,closes};
}
for(const opts of [{},{oldName:true},{cached:new Uint8Array(40)}]){const r=await run(opts);assert.equal(r.error,undefined);assert.deepEqual(r.bytes,original);assert.equal(r.downloads,1);assert.equal(r.writes,1);assert.equal(r.opens,r.closes);}
const cached=await run({cached:original});assert.equal(cached.indexes,0);assert.equal(cached.downloads,0);assert.equal(cached.writes,0);assert.equal(cached.opens,cached.closes);
for(const opts of [{bad:true},{missing:true},{invalidHash:true}]){const r=await run(opts);assert.ok(r.error);assert.equal(r.writes,0);}
console.log('Web Programmer Art download, cache, legacy key and invalid checksum tests passed');
