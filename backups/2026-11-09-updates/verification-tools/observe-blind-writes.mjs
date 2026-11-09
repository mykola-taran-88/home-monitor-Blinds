import fs from 'node:fs';import path from 'node:path';import assert from 'node:assert/strict';
const root=process.cwd(),out=path.join(root,'home-monitor-blinds/private/write-optimization-production.json');
const authPath=path.join(process.env.APPDATA,'xdg.config/.wrangler/config/default.toml');
const service=JSON.parse(fs.readFileSync('home-monitor-blinds/private/bot-secret.json','utf8'));
const account='b7518dbfd097b235560b04aaed89da16',dbid='a572cb01-5eaa-49cf-8646-ef4fba5b59f0';
function cfHeaders(){const token=fs.readFileSync(authPath,'utf8').match(/^(?:oauth_token|api_token)\s*=\s*"([^"]+)"/m)?.[1];assert.ok(token);return {Authorization:'Bearer '+token,'Content-Type':'application/json'};}
async function cf(url,options={}){const r=await fetch('https://api.cloudflare.com/client/v4/'+url,{...options,headers:cfHeaders(),signal:AbortSignal.timeout(15000)});const j=await r.json();assert.ok(r.ok&&j.success!==false,'Cloud read failed '+r.status);return j;}
async function usage(){const date=new Date().toISOString().slice(0,10);return cf('graphql',{method:'POST',body:JSON.stringify({query:`query { viewer { accounts(filter:{accountTag:"${account}"}) { d1AnalyticsAdaptiveGroups(limit:100,filter:{date_geq:"${date}",date_leq:"${date}"}) { sum { rowsRead rowsWritten writeQueries } dimensions { databaseId date } } } } }`})});}
const started=Date.now(),since=new Date(started).toISOString(),hour=new Date(Math.floor(started/3600000)*3600000).toISOString();
const report={started_at:since,status:'running',duration_target_s:660,api_commit:'eb87ac8',api_version:'7bbda28f-fc5e-4f9c-8921-b6aff8c739ff',samples:[],motor_commands_sent:0,device_frames_sent:0,firmware_updates:0,checks:{}};
report.usage_before=await usage();
const src=await fetch(`https://api.cloudflare.com/client/v4/accounts/${account}/workers/scripts/smart-home-api-v2`,{headers:cfHeaders()});assert.ok(src.ok);assert.ok((await src.text()).includes('live_wss_checkpoint_v1'));report.checks.deployed_worker_has_new_policy=true;
const policyResponse=await fetch('https://smart-home-api-v2.mykola-taran-88.workers.dev/api/v1/blinds',{headers:{Authorization:'Bearer '+service.BLINDS_API_TOKEN,'X-TarON-Telegram-User':'1029473173'}});
const policyBody=await policyResponse.json();assert.equal(policyResponse.status,200);
assert.equal(policyBody.data.transport.persistence?.strategy,'live_wss_checkpoint_v1');
report.checks.active_coordinator_has_new_policy=true;report.policy=policyBody.data.transport.persistence;
for(const name of ['home-monitor-bot','home-monitor-dashboard']){const j=await cf(`accounts/${account}/workers/scripts/${name}/deployments`);report[name]=j.result.deployments[0].versions;}
while(true){
 const sample={at:new Date().toISOString()};
 const result=await Promise.allSettled([
  (async()=>{const r=await fetch('https://smart-home-api-v2.mykola-taran-88.workers.dev/api/v1/blinds/blind-01',{headers:{Authorization:'Bearer '+service.BLINDS_API_TOKEN,'X-TarON-Telegram-User':'1029473173'},signal:AbortSignal.timeout(10000)});const j=await r.json();assert.equal(r.status,200);const d=j.data;return {connectivity:d.connectivity,boot_id:d.boot_id,seq:d.state?.state_seq,last_seen_at:d.last_seen_at,boot_healthy:d.state?.boot_healthy,firmware:d.state?.firmware_version,firmware_elf_sha256:d.state?.firmware_elf_sha256,clock_skew_ms:Number.isFinite(d.state?.observed_at_ms)?Date.now()-d.state.observed_at_ms:null};})(),
  (async()=>{const j=await cf(`accounts/${account}/d1/database/${dbid}/query`,{method:'POST',body:JSON.stringify({sql:"SELECT id,boot_id,state_seq,last_seen_at,updated_at,(SELECT COUNT(*) FROM blind_bridge_events WHERE home_id='home-main' AND received_at>=?) new_frame_receipts,(SELECT SUM(samples) FROM blind_diagnostics WHERE device_id='blind-01' AND hour_start>=?) diagnostic_samples FROM blind_devices WHERE id='blind-01'",params:[since,hour]})});assert.equal(j.result[0].meta.rows_written,0);return j.result[0].results[0];})()
 ]);
 for(let i=0;i<result.length;i++){const r=result[i];if(r.status==='fulfilled')sample[i?'d1':'live']=r.value;else sample[i?'d1_error':'live_error']=r.reason?.message||String(r.reason);}
 report.samples.push(sample);report.elapsed_s=Math.round((Date.now()-started)/1000);fs.writeFileSync(out,JSON.stringify(report,null,2)+'\n');
 console.log(JSON.stringify({elapsed_s:report.elapsed_s,connectivity:sample.live?.connectivity,live_seq:sample.live?.seq,d1_seq:sample.d1?.state_seq,diagnostic_samples:sample.d1?.diagnostic_samples,frame_receipts:sample.d1?.new_frame_receipts,error:sample.live_error||sample.d1_error}));
 if(Date.now()-started>=660000)break;
 await new Promise(r=>setTimeout(r,20000));
}
report.usage_after=await usage();
const ok=report.samples.filter(s=>s.live&&s.d1);assert.ok(ok.length>=20,'Insufficient observations');
report.online_samples=ok.filter(s=>s.live.connectivity==='online').length;
report.clock_skew_samples=ok.filter(s=>s.live.clock_skew_ms>45000).length;
report.checks.stale_device_clock_remains_fail_closed=ok.every(s=>!(s.live.clock_skew_ms>60000)||s.live.connectivity!=='online');
report.checks.real_state_advances_without_d1_writes=ok.some(s=>s.live.seq>s.d1.state_seq&&s.live.boot_id===s.d1.boot_id);
report.checks.real_board_not_rebooted=new Set(ok.map(s=>s.live.boot_id)).size===1;
report.checks.exact_firmware_unchanged=ok.every(s=>s.live.firmware==='1.1.2'&&s.live.firmware_elf_sha256==='a9e3be74adbbe3975ebd26525278429a75edd34c023231295defdd839cf576e0');
report.real_diagnostic_batch_observed=ok.some((s,i)=>i>0&&s.d1.diagnostic_samples>ok[i-1].d1.diagnostic_samples+1);
report.checks.real_diagnostic_flush_observed=ok.at(-1).d1.diagnostic_samples>ok[0].d1.diagnostic_samples;
report.observed_checkpoint_changes=ok.filter((s,i)=>i>0&&s.d1.state_seq!==ok[i-1].d1.state_seq).length;
report.successful_samples=ok.length;report.completed_at=new Date().toISOString();report.status=Object.values(report.checks).every(Boolean)?'passed':'needs_review';fs.writeFileSync(out,JSON.stringify(report,null,2)+'\n');console.log(JSON.stringify({status:report.status,checks:report.checks,successful_samples:ok.length,checkpoint_changes:report.observed_checkpoint_changes}));if(report.status!=='passed')process.exitCode=1;
