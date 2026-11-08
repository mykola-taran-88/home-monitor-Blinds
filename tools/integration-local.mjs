// Tests the actual local workerd/Durable Object/D1 stack, with simulated devices.
// Never points at production and never opens a physical motor connection.
import {createRequire} from 'node:module';
import {randomBytes,createHash,randomUUID} from 'node:crypto';
import {writeFileSync,readFileSync,mkdirSync,existsSync} from 'node:fs';
import {resolve,dirname} from 'node:path';
import {fileURLToPath} from 'node:url';
import assert from 'node:assert/strict';
const root=resolve(dirname(fileURLToPath(import.meta.url)),'..'),dir=resolve(root,'.build/integration');mkdirSync(dir,{recursive:true});
const secret=()=>randomBytes(32).toString('base64url'),sha=s=>createHash('sha256').update(s).digest('hex');
const configPath=resolve(dir,'environment.json');
const config=existsSync(configPath)?JSON.parse(readFileSync(configPath)): {owner:secret(),devices:Object.fromEntries(['blind-01','blind-02','blind-03'].map(id=>[id,secret()]))};
writeFileSync(configPath,JSON.stringify(config),{mode:0o600});
if(process.argv.includes('--seed')){
  writeFileSync(resolve(dir,'seed.sql'),`CREATE TABLE IF NOT EXISTS admin_sessions(id INTEGER PRIMARY KEY AUTOINCREMENT,token_hash TEXT UNIQUE NOT NULL,role TEXT DEFAULT 'owner',created_at TEXT DEFAULT CURRENT_TIMESTAMP,expires_at TEXT NOT NULL,last_seen_at TEXT DEFAULT CURRENT_TIMESTAMP);
CREATE TABLE IF NOT EXISTS admin_login_attempts(id INTEGER PRIMARY KEY,ip_hash TEXT,success INTEGER,created_at TEXT DEFAULT CURRENT_TIMESTAMP);
CREATE TABLE IF NOT EXISTS devices(device_id TEXT PRIMARY KEY,enabled INTEGER DEFAULT 1);
INSERT OR IGNORE INTO admin_sessions(token_hash,expires_at) VALUES('${sha(config.owner)}','2100-01-01 00:00:00');
${Object.entries(config.devices).map(([id,token])=>`INSERT OR IGNORE INTO blind_principals(token_hash,home_id,kind,device_id,principal_id) VALUES('${sha(token)}','home-main','device','${id}','local-test-${id}');`).join('\n')}`);
  console.log('Local-only integration seed prepared. No credentials printed.');process.exit(0);
}
const require=createRequire(new URL('../../home-monitor-dashboard/package.json',import.meta.url)),WebSocket=require('ws');
const base='http://127.0.0.1:8791/api/v1';
async function request(path,method='GET',body,key=randomUUID()){
  const r=await fetch(base+path,{method,headers:{Authorization:'Bearer '+config.owner,'Content-Type':'application/json','Idempotency-Key':key},...(body?{body:JSON.stringify(body)}:{})});const j=await r.json();if(!r.ok)throw Error(r.status+' '+JSON.stringify(j));return j.data;
}
const sleep=ms=>new Promise(r=>setTimeout(r,ms));
class Device {
  constructor(id,token){this.id=id;this.token=token;this.boot=randomUUID();this.seq=0;this.moves=0;this.acks=new Map();this.position=0;this.mode='idle';}
  fact(suffix,payload){this.ws.send(JSON.stringify({schema_version:1,type:'device_message',epoch:this.epoch,frame_id:randomUUID(),device_id:this.id,suffix,payload:{schema_version:1,...payload}}));}
  state(){this.fact('state',{device_id:this.id,boot_id:this.boot,state_seq:++this.seq,state:this.mode,moving:this.mode!=='idle',position_pct:this.position,position_quality:'estimated',clock_valid:true,calibration_valid:true,config_revision:1,fault:'ok',manual_override_until:0,observed_at_ms:Date.now()});}
  ack(c,status,seq,code){const ack={device_id:this.id,command_id:c.command_id,boot_id:this.boot,status,ack_seq:seq,code,position_pct:this.position,position_quality:'estimated',state_seq:this.seq};this.acks.set(c.command_id,ack);this.fact('ack',ack);}
  async connect(){
    this.ws=new WebSocket(base.replace('http:','ws:')+'/blind-devices/connect',['taron.device.v1'],{headers:{Authorization:'Bearer '+this.token,'X-TarON-Home':'home-main','X-TarON-Device':this.id}});
    this.ws.on('open',()=>this.ws.send(JSON.stringify({schema_version:1,type:'hello',home_id:'home-main',device_id:this.id,boot_id:this.boot})));
    this.ws.on('message',data=>{const f=JSON.parse(data);if(f.type==='welcome'){this.epoch=f.epoch;this.state();this.fact('config/reported',{revision:1,config:{motor_max_on_ms:45000,dead_time_ms:300,jog_step_ms:300,manual_override_minutes:60,group_buttons:false,publish_interval_ms:500,open_ms:20000,close_ms:18000}});}if(f.type==='command'){
      const c=f.payload;if(this.acks.has(c.command_id)){this.fact('ack',this.acks.get(c.command_id));return;}
      if(c.target_boot_id!==this.boot){this.ack(c,'rejected',1,'wrong_boot');return;}
      if(c.type==='stop'){this.mode='idle';this.ack(c,'completed',1,'motor_disabled');this.state();return;}
      this.moves++;this.ack(c,'accepted',1,'validated');this.mode=c.type==='close'?'closing':'opening';this.state();this.ack(c,'started',2,'motor_enabled');
      setTimeout(()=>{this.position=c.type==='open'?100:c.type==='close'?0:c.position_pct;this.mode='idle';this.ack(c,'completed',3,'target_estimate_reached');this.state();},120);
    }});
    await new Promise((resolve,reject)=>{this.ws.once('error',reject);const timer=setInterval(()=>{if(this.epoch){clearInterval(timer);resolve();}},20);setTimeout(()=>{clearInterval(timer);reject(Error('Device handshake timeout'));},7000).unref();});
  }
}
const devices=Object.entries(config.devices).map(([id,token])=>new Device(id,token));
try {
  for(const d of devices)await d.connect();await sleep(150);
  const list=await request('/blinds');assert.equal(list.items.filter(d=>d.connectivity==='online').length,3);
  const key=randomUUID(),first=await request('/blinds/blind-01/commands','POST',{type:'open'},key),again=await request('/blinds/blind-01/commands','POST',{type:'open'},key);assert.equal(first.id,again.id);await sleep(350);
  assert.equal((await request('/blind-commands/'+first.id)).status,'completed');assert.equal(devices[0].moves,1);
  const group=await request('/blind-groups/all-blinds/commands','POST',{type:'close'});for(let n=0;n<30;n++){const status=await request('/blind-group-commands/'+group.id);if(status.status==='completed')break;await sleep(150);}
  assert.equal((await request('/blind-group-commands/'+group.id)).status,'completed');assert.deepEqual(devices.map(d=>d.moves),[2,1,1]);
  const health=await request('/blinds/system/health');assert.equal(health.connections.length,3);
  console.log('PASS local workerd + real Durable Object/D1 + three simulated WebSockets: auth, hello, state, command, ack, idempotency, sequential group and journal.');
  if(process.argv.includes('--serve')){setInterval(()=>devices.forEach(d=>d.state()),25000);console.log('Simulated devices retained for browser review.');await new Promise(()=>{});}
} finally {for(const d of devices)d.ws?.close();}
