// USB-only acceptance through the real owner API and the real device connection.
// A short-lived maintenance session is registered via the already-authorized Cloudflare
// control plane, audited, and revoked in finally. No user password is read or changed.
import assert from 'node:assert/strict';
import {readFileSync,writeFileSync} from 'node:fs';
import {resolve} from 'node:path';
import {randomBytes,createHash} from 'node:crypto';
import http from 'node:http';
import {execFileSync} from 'node:child_process';
const args=process.argv.slice(2),arg=n=>args[args.indexOf(n)+1];
assert.ok(args.includes('--confirm-usb-only-no-motor'));
const output=resolve(arg('--output')),root=resolve(import.meta.dirname,'..');
assert.ok(output.startsWith(resolve(root,'private')+'\\'));
const oauth=()=>{
 const config=readFileSync(resolve(process.env.APPDATA,'xdg.config/.wrangler/config/default.toml'),'utf8');
 const token=config.match(/^oauth_token\s*=\s*"([^"]+)"/m)?.[1];assert.ok(token);return token;
};
const cf='https://api.cloudflare.com/client/v4/accounts/b7518dbfd097b235560b04aaed89da16/d1/database/a572cb01-5eaa-49cf-8646-ef4fba5b59f0/query';
async function sql(query,params=[]){
 for(let attempt=0;attempt<2;attempt++){
  const r=await fetch(cf,{method:'POST',headers:{Authorization:'Bearer '+oauth(),'Content-Type':'application/json'},body:JSON.stringify({sql:query,params}),signal:AbortSignal.timeout(20000)});
  if(r.status===401&&attempt===0){
   await r.arrayBuffer();
   // Refresh the existing authorized CLI session without exposing credentials or
   // account output. Never replay a request with an ambiguous transport outcome.
   execFileSync(process.execPath,[resolve(root,'../home-monitor-dashboard/node_modules/wrangler/bin/wrangler.js'),'whoami'],{cwd:root,stdio:'ignore',timeout:60000});
   continue;
  }
  const j=await r.json();assert.ok(r.ok&&j.success,'Maintenance D1 operation failed');return j.result[0].results;
 }
}
const token=randomBytes(32).toString('hex'),hash=createHash('sha256').update(token).digest('hex');
const origin='https://smart-home-api-v2.mykola-taran-88.workers.dev/api/v1';
async function api(path,method='GET',body,etag){
 const r=await fetch(origin+path,{method,headers:{Authorization:'Bearer '+token,...(body?{'Content-Type':'application/json'}:{}),...(method!=='GET'?{'Idempotency-Key':crypto.randomUUID()}:{}),...(etag?{'If-Match':etag}:{})},...(body?{body:JSON.stringify(body)}:{}),signal:AbortSignal.timeout(20000)});
 const j=r.status===204?{}:await r.json();assert.ok(r.ok,path+': '+r.status+' '+(j.error?.code||''));return j.data;
}
const started=new Date().toISOString(),report={status:'running',phase:'initializing',started_at:started,checks:{},no_motor_connected:true};
const save=()=>writeFileSync(output,JSON.stringify(report,null,2)+'\n');save();
async function wait(label,fn,seconds=240){
 const deadline=Date.now()+seconds*1000;
 while(Date.now()<deadline){const value=await fn();if(value)return value;await new Promise(r=>setTimeout(r,2000));}
 throw Error('Timed out: '+label);
}
let ruleId=null,oldPolicy=null,sessionCreated=false,policyChanged=false;
let reviewServer=null;
try {
 await sql("INSERT INTO admin_sessions(token_hash,role,expires_at) VALUES(?,'owner',datetime('now','+30 minutes'))",[hash]);sessionCreated=true;
 await sql("INSERT INTO admin_audit_log(session_hash,action,entity_type,entity_id,new_value_json) VALUES(?,'maintenance_cache_acceptance','blind','blind-01',?)",[hash,JSON.stringify({usb_only:true,started_at:started})]);
 if(args.includes('--review-ui')){
  reviewServer=http.createServer(async(req,res)=>{try{
   const path=new URL(req.url,'http://127.0.0.1:8795').pathname;
   if(req.method!=='GET'){res.writeHead(405).end();return;}
   if(path.startsWith('/api/v1/')){const data=await api(req.url.slice(7));res.writeHead(200,{'Content-Type':'application/json','Cache-Control':'no-store'}).end(JSON.stringify({success:true,data}));return;}
   if(path==='/'){res.writeHead(200,{'Content-Type':'text/html; charset=utf-8'}).end('<!doctype html><html lang="uk"><meta name="viewport" content="width=device-width,initial-scale=1"><link rel="stylesheet" href="/dashboard.css"><link rel="stylesheet" href="/blinds.css"><body><main style="padding:16px"><p>Локальна перевірка інтерфейсу · лише читання справжнього API</p><div id="review-root"></div></main><script src="/blinds.js"></script><script>const review=window.createTarONBlinds({root:document.getElementById("review-root"),api:"http://127.0.0.1:8795/api/v1",token:()=>"local-review-only",login:()=>{}});review.setActive(true);</script>');return;}
   const file={'/blinds.js':'js/blinds.js','/blinds.css':'css/blinds.css','/dashboard.css':'css/dashboard.css'}[path];
   if(!file){res.writeHead(404).end();return;}
   res.writeHead(200,{'Content-Type':path.endsWith('.js')?'application/javascript':'text/css'}).end(readFileSync(resolve(root,'../home-monitor-dashboard/assets',file)));
  }catch{res.writeHead(502).end('Read-only review API unavailable');}});
  await new Promise(r=>reviewServer.listen(8795,'127.0.0.1',r));
 }
 const initial=await wait('healthy connected controller preflight',async()=>{
  const d=await api('/blinds/blind-01');return d.connectivity==='online'&&d.state?.boot_healthy?d:null;
 });
 const manifest=JSON.parse(readFileSync(resolve(root,'.build/artifacts/blind-01/manifest.json'),'utf8'));
 assert.equal(initial.state.firmware_elf_sha256,manifest.artifacts['firmware.elf'].sha256);
 report.firmware_version=initial.state.firmware_version;report.firmware_elf_sha256=initial.state.firmware_elf_sha256;
 assert.equal(initial.state.moving,false);assert.equal(initial.state.calibration_valid,false);assert.equal(initial.position_pct,null);
 assert.equal(initial.state.schedule_cache?.supported,true);assert.ok(initial.state.boot_healthy);
 const view=await api('/blinds/system/schedule-cache');oldPolicy=view.policy;assert.equal(oldPolicy.enabled,false,'Do not disturb an already enabled user policy');
 if(args.includes('--manual-override-only')){
  assert.ok(Date.parse(initial.override_until)>Date.now(),'This acceptance requires an existing real server pause');
  const until=Math.floor(Date.parse(initial.override_until)/1000);
  await api('/blinds/system/schedule-cache','PATCH',{enabled:true,horizon_hours:1,grace_seconds:60,expected_revision:oldPolicy.revision});policyChanged=true;
  const d=await wait('retained manual pause reaches rebooted cached executor',async()=>{
   const d=await api('/blinds/blind-01');return d.state.manual_override_active&&d.state.manual_override_until===until?d:null;
  });
  assert.equal(d.state.moving,false);report.checks.retained_server_pause_restored_to_device=true;
  report.expected_until_s=until;report.firmware_elf_sha256=d.state.firmware_elf_sha256;
  report.status='passed';report.phase='cleanup';save();
 }else{
 const schedules=await api('/blind-schedules');assert.ok(!schedules.items.some(s=>s.enabled),'Do not delegate existing active user schedules during acceptance');
 const when=Math.ceil((Date.now()+480000)/60000)*60000,date=new Date(when);
 const rule={name:'USB cache acceptance — temporary',enabled:true,target:{kind:'device',id:'blind-01'},trigger:{kind:'fixed_time',local_time:date.toISOString().slice(11,16)},timezone:'UTC',weekdays:[1,2,3,4,5,6,7],action:{type:'close'},window:null,manual_override_policy:'skip',misfire_policy:'run_within_grace',grace_seconds:60,unavailable_member:'skip'};
 ruleId=(await api('/blind-schedules','POST',rule)).id;
 await api('/blinds/system/schedule-cache','PATCH',{enabled:true,horizon_hours:1,grace_seconds:60,expected_revision:oldPolicy.revision});
 policyChanged=true;
 const synced=await wait('plan persisted and reported',async()=>{
  const v=await api('/blinds/system/schedule-cache'),d=v.devices.find(d=>d.device_id==='blind-01');return d.synchronized&&d.entries===1?d:null;
 });
 const run=synced.next_runs[0];report.occurrence=run;report.schedule_id=ruleId;
 const expectedSkip=Date.parse(initial.override_until)>Date.parse(run.run_at)?'manual_override':'calibration_required';
 report.checks.real_wss_plan_persisted=true;report.initial_boot_id=initial.boot_id;
 report.phase='awaiting_reboot_after_sync';save();console.log('Real plan synchronized; waiting for supervised same-image OTA reboot.');
 const rebooted=await wait('first supervised reboot and persisted plan',async()=>{
  const d=await api('/blinds/blind-01');return d.boot_id!==initial.boot_id&&d.state.boot_healthy&&d.state.schedule_cache?.revision>=synced.desired_revision?d:null;
 },300);
 report.checks.plan_survives_reboot=true;report.first_reboot_id=rebooted.boot_id;report.phase='waiting_for_scheduled_attempt';save();
 assert.equal(rebooted.state.firmware_elf_sha256,report.firmware_elf_sha256);
 const attempted=await wait('real uncalibrated board skips scheduled movement',async()=>{
  const d=await api('/blinds/blind-01');return d.state.schedule_cache?.last_id===run.id?d:null;
 },Math.ceil((Date.parse(run.run_at)-Date.now())/1000)+180);
 assert.equal(attempted.state.schedule_cache.last_result,expectedSkip);assert.equal(attempted.state.moving,false);
 report.checks.safety_guard_skipped_run_without_motion=true;report.expected_skip_reason=expectedSkip;report.attempt=attempted.state.schedule_cache;
 if(expectedSkip==='manual_override')report.checks.retained_server_manual_pause_respected=true;
 report.phase='awaiting_reboot_after_attempt';save();console.log('Scheduled attempt safely rejected by its safety guard; waiting for ledger reboot check.');
 const again=await wait('second supervised reboot and persisted attempt',async()=>{
  const d=await api('/blinds/blind-01');return d.boot_id!==attempted.boot_id&&d.state.boot_healthy?d:null;
 },300);
 assert.equal(again.state.schedule_cache.last_attempt_s,Math.floor(Date.parse(run.run_at)/1000));
 report.checks.attempt_ledger_survives_reboot=true;report.second_reboot_id=again.boot_id;
 const current=await api('/blinds/system/schedule-cache');
 await api('/blinds/system/schedule-cache','PATCH',{enabled:true,horizon_hours:1,grace_seconds:60,expected_revision:current.policy.revision});
 await new Promise(r=>setTimeout(r,5000));
 const events=await api('/blinds/blind-01/events?type=cached_schedule_attempt&since='+encodeURIComponent(started)+'&limit=100');
 const matching=events.items.filter(e=>(e.payload||JSON.parse(e.payload_json||'{}')).occurrence_id===run.id);
 assert.equal(matching.length,1);report.checks.no_repeat_after_reboot_and_resync=true;
 const rows=await sql("SELECT COUNT(*) n FROM blind_commands WHERE actor_ref=?",['schedule:'+ruleId]);assert.equal(rows[0].n,0);
 report.checks.no_duplicate_cloud_command=true;report.status='passed';report.phase='cleanup';save();
 }
} catch(e){report.status='failed';report.error=e.message;save();throw e;}
finally {
 if(reviewServer)await new Promise(r=>reviewServer.close(r));
 try {
  if(ruleId){const r=await api('/blind-schedules/'+ruleId);await api('/blind-schedules/'+ruleId,'DELETE',null,'"schedule-'+r.revision+'"');}
  if(policyChanged){const p=(await api('/blinds/system/schedule-cache')).policy;assert.ok(p.enabled&&p.horizon_hours===1&&p.grace_seconds===60,'Concurrent policy edit: do not overwrite it');await api('/blinds/system/schedule-cache','PATCH',{enabled:oldPolicy.enabled,horizon_hours:oldPolicy.horizon_hours,grace_seconds:oldPolicy.grace_seconds,expected_revision:p.revision});
   await wait('disabled cache acknowledged',async()=>{const v=await api('/blinds/system/schedule-cache'),d=v.devices.find(d=>d.device_id==='blind-01');return d.synchronized&&!d.reported.enabled;});
   report.checks.user_policy_restored_and_device_confirmed=true;
  }
 }catch(e){report.cleanup_error=e.message;report.status='failed';}
 if(sessionCreated)try{await sql('DELETE FROM admin_sessions WHERE token_hash=?',[hash]);report.maintenance_session_revoked=true;}catch{report.status='failed';report.session_cleanup_failed=true;}
 report.finished_at=new Date().toISOString();report.phase='complete';save();
}
console.log(JSON.stringify(report));assert.equal(report.status,'passed');
