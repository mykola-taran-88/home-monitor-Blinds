// Live coordinated-release verification: no Telegram messages or device motion.
import assert from 'node:assert/strict';
import {readFileSync,writeFileSync} from 'node:fs';
import {resolve} from 'node:path';
import {execFileSync} from 'node:child_process';
const root=resolve(import.meta.dirname,'..'),workspace=resolve(root,'..');
const config=readFileSync(resolve(process.env.APPDATA,'xdg.config/.wrangler/config/default.toml'),'utf8');
const token=config.match(/^oauth_token\s*=\s*"([^"]+)"/m)?.[1];assert.ok(token);
const cf='https://api.cloudflare.com/client/v4/accounts/b7518dbfd097b235560b04aaed89da16/workers/scripts/';
async function request(url,options={}){return fetch(url,{...options,signal:AbortSignal.timeout(20000)});}
async function cloud(name,suffix){const r=await request(cf+name+suffix,{headers:{Authorization:'Bearer '+token}});assert.equal(r.status,200);return r;}
const report={checked_at:new Date().toISOString(),checks:{},workers:[],assets:[],google_tts_configured:false};
for(const name of ['smart-home-api-v2','home-monitor-bot','home-monitor-dashboard']){
  const j=await(await cloud(name,'/deployments')).json();assert.ok(j.success);
  const deployment=j.result.deployments[0];report.workers.push({name,created_on:deployment.created_on,versions:deployment.versions});
}
const bot=await(await cloud('home-monitor-bot','')).text();
for(const feature of ['handleBlinds','blindTick','googleSpeech','asksTemperatureExtremum','temperatureExtremumAnswer','/internal/web-chat/transcribe'])assert.ok(bot.includes(feature),feature);
const settings=await(await cloud('home-monitor-bot','/settings')).json();
assert.ok(settings.result.bindings.some(b=>b.name==='BLINDS_API'&&b.service==='smart-home-api-v2'));
for(const name of ['BLINDS_API_TOKEN','DASHBOARD_AI_INTERNAL_SECRET'])assert.ok(settings.result.bindings.some(b=>b.name===name));
const schedules=await(await cloud('home-monitor-bot','/schedules')).json();
report.bot_crons=schedules.result.schedules.map(s=>s.cron);
assert.ok(report.bot_crons.includes('* * * * *')&&report.bot_crons.includes('*/5 * * * *'));
report.checks.bot_blinds_voice_and_temperature_fix=true;
const dash='https://home-monitor-dashboard.mykola-taran-88.workers.dev';
for(const path of ['/index.html','/js/dashboard.js','/js/blinds.js','/js/blinds-help.js','/css/blinds.css','/js/voice.js','/css/dashboard.css']){
  const r=await request(dash+path);assert.equal(r.status,200,path);const data=Buffer.from(await r.arrayBuffer());
  const committed=execFileSync('git',['show','HEAD:assets'+path],{cwd:resolve(workspace,'home-monitor-dashboard')});
  let expected=committed;
  if(path==='/index.html'){
    const version=r.headers.get('X-TarON-UI-Version');assert.ok(version,'UI version metadata missing');
    assert.ok(report.workers.find(w=>w.name==='home-monitor-dashboard').versions.some(v=>v.version_id===version));
    expected=Buffer.from(committed.toString().replace(/\b(src|href)="(\/(?:js|css)\/[^"?]+)"/g,
      (_,attribute,file)=>`${attribute}="${file}?v=${encodeURIComponent(version)}"`));
    report.checks.html_assets_follow_deployed_ui_version=true;
  }
  assert.ok(data.equals(expected),path+' differs from committed source and deployment metadata');
  report.assets.push({path,bytes:data.length,exact_match:true,reference:path==='/index.html'?'Git HEAD rendered with active deployment version':'Git HEAD'});
}
report.checks.all_dashboard_assets_match=true;
// The dashboard's allow-list must forward schedule routes to API authorization.
// An invalid owner token should produce JSON 401, never the proxy's text 404.
const previewRoute=await request(dash+'/blind-api/blind-schedules/preview',{
  method:'POST',headers:{Authorization:'Bearer integration-invalid-owner','Content-Type':'application/json'},body:'{}',
});
assert.equal(previewRoute.status,401);
assert.ok(previewRoute.headers.get('Content-Type')?.includes('application/json'));
report.checks.schedule_preview_proxy_reaches_authorization=true;
const conversation=crypto.randomUUID();
async function post(path,body,type='application/json'){
  return request(dash+path,{method:'POST',headers:{'Content-Type':type},body:typeof body==='string'?body:JSON.stringify(body)});
}
const voice=await post('/assistant/voice-config?conversation='+conversation,{});assert.equal(voice.status,200);
report.google_tts_configured=Boolean((await voice.json()).googleConfigured);
const invalidAudio=await post('/assistant/transcribe?conversation='+conversation,'not an audio recording','text/plain');assert.equal(invalidAudio.status,415);
report.checks.voice_proxy_reaches_audio_validation=true;
for(const [question,pattern]of [
  ['Коли останній показник зовнішнього датчика?',/Час за Києвом/],
  ['Яка найвища температура сьогодні у спальні?',/погодинн/],
]){
  const r=await post('/assistant/chat',{conversationId:conversation,message:question});assert.equal(r.status,200);
  const j=await r.json();assert.match(j.answer,pattern);assert.doesNotMatch(j.answer,/Активні пристрої:|Поточні показники кімнат:/);
}
report.checks.live_direct_sensor_and_daily_extrema_answers=true;
const secret=JSON.parse(readFileSync(resolve(root,'private/bot-secret.json'),'utf8'));
const apiSource=await(await cloud('smart-home-api-v2','')).text();
assert.ok(apiSource.includes('/blinds/system/schedule-cache')&&apiSource.includes('cache:owned'));
const cacheEndpoint='https://smart-home-api-v2.mykola-taran-88.workers.dev/api/v1/blinds/system/schedule-cache';
assert.equal((await request(cacheEndpoint)).status,401);
assert.equal((await request(cacheEndpoint,{headers:{Authorization:'Bearer '+secret.BLINDS_API_TOKEN,'X-TarON-Telegram-User':'1029473173'}})).status,403);
report.checks.cache_routes_and_owner_scope=true;
const state=await request('https://smart-home-api-v2.mykola-taran-88.workers.dev/api/v1/blinds/blind-01',{
  headers:{Authorization:'Bearer '+secret.BLINDS_API_TOKEN,'X-TarON-Telegram-User':'1029473173'}});
assert.equal(state.status,200);const blind=(await state.json()).data;
assert.equal(blind.connectivity,'online');assert.ok(blind.state.boot_healthy);
const manifest=JSON.parse(readFileSync(resolve(root,'.build/artifacts/blind-01/manifest.json'),'utf8'));
assert.equal(blind.state.firmware_elf_sha256,manifest.artifacts['firmware.elf'].sha256);
assert.equal(blind.state.firmware_version,manifest.firmware_version);
report.blind={id:blind.id,connectivity:blind.connectivity,boot_id:blind.boot_id,firmware:blind.state.firmware_version,firmware_elf_sha256:blind.state.firmware_elf_sha256};
report.checks.real_blind_still_online=true;
report.checks.real_blind_matches_release=true;
writeFileSync(resolve(root,'private/integration-release.json'),JSON.stringify(report,null,2)+'\n');
console.log(JSON.stringify(report));
