// Read-only application smoke; WS auth is tested without sending hello or device facts.
import {readFileSync,writeFileSync} from 'node:fs';
import {resolve} from 'node:path';
import {createRequire} from 'node:module';
import assert from 'node:assert/strict';
const root=resolve(import.meta.dirname,'..'),workspace=resolve(root,'..');
const {BLINDS_API_TOKEN}=JSON.parse(readFileSync(resolve(root,'private/bot-secret.json'),'utf8'));
const api='https://smart-home-api-v2.mykola-taran-88.workers.dev/api/v1';
const headers={Authorization:'Bearer '+BLINDS_API_TOKEN,'X-TarON-Telegram-User':'1029473173'};
async function get(path){const r=await fetch(api+path,{headers});const j=await r.json();assert.equal(r.status,200,`${path}: ${JSON.stringify(j)}`);return j.data;}
assert.equal((await fetch(api+'/blinds')).status,401);
assert.equal((await fetch(api+'/blinds',{headers:{...headers,Origin:'https://untrusted.invalid'}})).status,403);
const devices=await get('/blinds'),health=devices.transport;
assert.equal(devices.items.length,3);
assert.ok(devices.items.every(d=>d.position_pct===null&&d.position_quality==='unknown'&&d.connectivity==='offline'));
const groups=await get('/blind-groups');
assert.equal(groups.items.find(g=>g.id==='all-blinds').start_policy.max_active_motors,1);
assert.equal(health.power_parallel_verified,false);
assert.equal((await fetch(api+'/blinds/system/settings',{headers})).status,403);
assert.ok(Array.isArray((await get('/blinds/system/events?limit=1')).items));
const require=createRequire(resolve(workspace,'home-monitor-dashboard/package.json')),WebSocket=require('ws');
for(const id of ['blind-01','blind-02','blind-03']){
  const values=Object.fromEntries(readFileSync(resolve(root,'private',id+'.yaml'),'utf8').trim().split('\n').map(line=>{const i=line.indexOf(':');return [line.slice(0,i),JSON.parse(line.slice(i+1))];}));
  await new Promise((resolve,reject)=>{
    const ws=new WebSocket(values.cloud_url,['taron.device.v1'],{headers:{Authorization:'Bearer '+values.device_token,'X-TarON-Home':'home-main','X-TarON-Device':id},handshakeTimeout:10000});
    const timeout=setTimeout(()=>{reject(Error('WebSocket auth timeout for '+id));ws.terminate();},15000);
    ws.once('error',error=>{clearTimeout(timeout);reject(error);});
    ws.once('open',()=>ws.close(1000,'authentication smoke only'));
    ws.once('close',()=>{clearTimeout(timeout);resolve();});
  });
}
const after=await get('/blinds');
assert.ok(after.items.every(d=>d.position_pct===null&&d.boot_id===null&&d.connectivity==='offline'));
const report={checked_at:new Date().toISOString(),api,unauthorized:401,untrusted_origin:403,bot_settings_scope:403,devices:after.items.map(d=>({id:d.id,connectivity:d.connectivity,position_quality:d.position_quality})),websocket_auth:3,device_frames_sent:0,motor_commands_sent:0,power_parallel_verified:false,scheduler:health.scheduler};
writeFileSync(resolve(root,'private/deployment-smoke.json'),JSON.stringify(report,null,2)+'\n');
console.log('PASS production: private REST, restricted bot scope, origin, three device WSS credentials and safe sequential defaults. No device facts or motor commands sent.');
