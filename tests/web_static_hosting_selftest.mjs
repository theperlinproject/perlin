import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import vm from 'node:vm';
const loader=readFileSync(new URL('../platforms/web/static/perlin-loader.js',import.meta.url),'utf8');
const funcs=loader.slice(loader.indexOf('  async function localRelayProbe('),loader.indexOf('  async function start()'));
async function run(href,relay=true){
  const seen=[];
  const sandbox={URL,AbortController,setTimeout,clearTimeout,location:new URL(href),console:{info(){}},fetch:async url=>{
    seen.push(url);
    if(!relay) return new Response('not found',{status:404});
    return new Response(url.endsWith('/__relay-https/ping')?'perlin-relay':'perlin-nethernet-relay-v1');
  }};
  vm.createContext(sandbox);
  return [Array.from(await vm.runInContext(funcs+'\nresolveRelays()',sandbox)),seen];
}
const [direct,remoteCalls]=await run('https://theperlinproject.github.io/perlin/?relay=https://evil.example');
assert.deepEqual(direct,['','']);assert.deepEqual(remoteCalls,[]);
const [local,calls]=await run('http://localhost:8080/');
assert.deepEqual(local,['http://localhost:8080/__relay-https','http://localhost:8080/__relay-nethernet']);
assert.equal(calls.length,2);
assert.deepEqual((await run('http://localhost:8080/',false))[0],['','']);
assert.deepEqual((await run('http://127.0.0.1:8080/perlin/?relay=https://evil.example'))[0],['http://127.0.0.1:8080/perlin/__relay-https','http://127.0.0.1:8080/perlin/__relay-nethernet']);
const accounts=readFileSync(new URL('../src/client/application/PerlinAccounts.cpp',import.meta.url),'utf8');
assert(!accounts.includes('config.signInUnavailable'));
const workflow=readFileSync(new URL('../.github/workflows/build.yml',import.meta.url),'utf8');
assert(!workflow.includes('tools/web/auth-relay'));
console.log('Static Pages and optional local relay tests passed');
