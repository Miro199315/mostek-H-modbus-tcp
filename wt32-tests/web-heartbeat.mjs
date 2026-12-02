import fs from 'node:fs';
import vm from 'node:vm';
import assert from 'node:assert/strict';
const source=fs.readFileSync('WT32_L298N_AS5600/WT32_L298N_AS5600.ino','utf8');
const start=source.indexOf('let heartbeatBusy = false;');
const end=source.indexOf('let jogGeneration =',start);
assert(start>0&&end>start);
let sent=0,release;
const context=vm.createContext({
 post:()=>{++sent;return release===false?Promise.resolve('OK'):new Promise(r=>{release=r;});},
 requestText:()=>new Promise(()=>{}),
 document:{querySelector:()=>({textContent:''})},
});
vm.runInContext('let alive=true,busy=false;'+source.slice(start,end),context);
vm.runInContext('poll()',context); // status request remains outstanding
assert.equal(vm.runInContext('busy',context),true);
release=false;
await vm.runInContext('maintainHeartbeat()',context);
assert.equal(sent,1,'status polling must not block heartbeat');
release=undefined;
const pending=vm.runInContext('maintainHeartbeat()',context);
await vm.runInContext('maintainHeartbeat()',context);
assert.equal(sent,2,'only one heartbeat may be outstanding');
release('OK');await pending;
vm.runInContext('alive=false',context);
await vm.runInContext('maintainHeartbeat()',context);
assert.equal(sent,2,'idle/stopped page must not keep a move alive');
console.log('PASS browser heartbeat: independent of blocked status, bounded concurrency, stops when inactive');
