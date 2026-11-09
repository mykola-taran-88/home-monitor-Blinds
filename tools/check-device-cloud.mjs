// Use only the real board's connection: never open a substitute device socket.
import assert from 'node:assert/strict';
import {readFileSync,writeFileSync,mkdirSync} from 'node:fs';
import {resolve,dirname} from 'node:path';
const args=process.argv.slice(2),arg=name=>args[args.indexOf(name)+1];
const device=arg('--device'),output=arg('--output');
if(!['blind-01','blind-02','blind-03'].includes(device)||!args.includes('--output'))throw Error('--device and --output required');
const root=resolve(import.meta.dirname,'..');
const manifest=JSON.parse(readFileSync(resolve(root,'.build/artifacts',device,'manifest.json'),'utf8'));
const {BLINDS_API_TOKEN}=JSON.parse(readFileSync(resolve(root,'private/bot-secret.json'),'utf8'));
const api='https://smart-home-api-v2.mykola-taran-88.workers.dev/api/v1';
const headers={Authorization:'Bearer '+BLINDS_API_TOKEN,'X-TarON-Telegram-User':'1029473173'};
async function request(path,method='GET',body,key){
  const r=await fetch(api+path,{method,headers:{...headers,...(body?{'Content-Type':'application/json'}:{}),...(key?{'Idempotency-Key':key}:{})},...(body?{body:JSON.stringify(body)}:{}),signal:AbortSignal.timeout(10000)});
  const value=r.status===204?null:await r.json();return {status:r.status,value,data:value?.data};
}
async function get(path){const r=await request(path);assert.equal(r.status,200);return r.data;}
const before=await get('/blinds/'+device);
assert.equal(before.connectivity,'online');assert.ok(before.state.boot_healthy);
assert.equal(before.state.firmware_elf_sha256,manifest.artifacts['firmware.elf'].sha256);
assert.ok(!('csrf' in before.state)&&!('service_lease_id' in before.state));
const checks={real_board_online:true,exact_elf_and_healthy_boot:true,private_local_fields_filtered:true};
let commandReport=null;
if(args.includes('--confirm-usb-only-no-motor')){
  assert.equal(before.state.calibration_valid,false);assert.equal(before.position_pct,null);
  assert.equal(before.state.moving,false);
  const key=crypto.randomUUID(),path='/blinds/'+device+'/commands',body={type:'stop'};
  const start=performance.now(),created=await request(path,'POST',body,key);
  assert.equal(created.status,202);
  const repeated=await request(path,'POST',body,key);assert.equal(repeated.status,202);
  assert.equal(repeated.data.id,created.data.id);
  const conflict=await request(path,'POST',{type:'open'},key);
  assert.equal(conflict.status,409);assert.equal(conflict.value.error.code,'IDEMPOTENCY_CONFLICT');
  let command;
  for(let i=0;i<30;i++){
    command=await get('/blind-commands/'+created.data.id);
    if(command.status==='completed')break;
    assert.ok(!['failed','rejected','outcome_unknown','expired'].includes(command.status),command.code);
    await new Promise(r=>setTimeout(r,250));
  }
  assert.equal(command.status,'completed');assert.equal(command.code,'motor_disabled');
  commandReport={id:command.id,status:command.status,code:command.code,observed_roundtrip_ms:Math.round(performance.now()-start)};
  checks.real_wss_stop_ack=true;checks.same_idempotency_command=true;checks.changed_payload_conflict=true;
  // Restore the initially unpaused setting after the diagnostic STOP.
  if(!before.override_until||Date.parse(before.override_until)<=Date.now()){
    const cleared=await request('/blinds/'+device+'/override','DELETE',null,crypto.randomUUID());
    assert.equal(cleared.status,204);
    for(let i=0;i<20;i++){
      const current=await get('/blinds/'+device);
      if(!current.state.manual_override_active){checks.manual_pause_cleared_on_real_board=true;break;}
      await new Promise(r=>setTimeout(r,250));
    }
    assert.ok(checks.manual_pause_cleared_on_real_board);
  } else {
    const restored=await request('/blinds/'+device+'/override','PUT',
      {until:before.override_until,reason:before.override_reason||'restore_after_diagnostic'},crypto.randomUUID());
    assert.equal(restored.status,200);
    for(let i=0;i<30;i++){
      const current=await get('/blinds/'+device);
      if(current.state.manual_override_until===Math.floor(Date.parse(before.override_until)/1000)){
        checks.manual_pause_restored_on_real_board=true;break;
      }
      await new Promise(r=>setTimeout(r,250));
    }
    assert.ok(checks.manual_pause_restored_on_real_board);
  }
}
const after=await get('/blinds/'+device);
assert.equal(after.boot_id,before.boot_id);assert.equal(after.position_pct,null);
assert.equal(after.state.moving,false);
const all=await get('/blinds');
const fields=['device_id','boot_id','firmware_version','firmware_elf_sha256','boot_healthy','storage_verified','clock_valid','uptime_ms','state','moving','position_quality','position_pct','guard_loop_max_gap_ms','guard_loop_max_gap_at_ms','guard_loop_max_work_ms','guard_loop_slowest_work'];
const report={checked_at:new Date().toISOString(),device,conditions:args.includes('--confirm-usb-only-no-motor')?'USB only, no driver/motor/buttons':'read-only',checks,command:commandReport,state:Object.fromEntries(fields.map(k=>[k,after.state[k]])),devices:all.items.map(d=>({id:d.id,connectivity:d.connectivity,boot_id:d.boot_id,position_quality:d.position_quality})),physical_output_latency_measured:false};
for(const key of ['output_guard_started','output_guard_samples','output_guard_max_gap_ms','output_guard_max_work_us','output_guard_heartbeat_limit_ms','output_guard_dispatch'])report.state[key]=after.state[key];
report.state.schedule_cache=after.state.schedule_cache;
mkdirSync(dirname(resolve(output)),{recursive:true});writeFileSync(output,JSON.stringify(report,null,2)+'\n');
console.log(JSON.stringify(report));
