// Read-only verification of the current Cloudflare deployment and published UI.
import {readFileSync,writeFileSync} from 'node:fs';
import {resolve} from 'node:path';
import {execFileSync} from 'node:child_process';
const root=resolve(import.meta.dirname,'..'),workspace=resolve(root,'..');
const auth=readFileSync(resolve(process.env.APPDATA,'xdg.config/.wrangler/config/default.toml'),'utf8');
const token=auth.match(/^oauth_token\s*=\s*"([^"]+)"/m)?.[1];
if(!token)throw Error('Run wrangler login first');
const report={checked_at:new Date().toISOString(),workers:[],assets:[]};
for(const name of ['smart-home-api-v2','home-monitor-bot','home-monitor-dashboard']){
  const base=`https://api.cloudflare.com/client/v4/accounts/b7518dbfd097b235560b04aaed89da16/workers/scripts/${name}`;
  const r=await fetch(base+'/deployments',{headers:{Authorization:'Bearer '+token}});
  const data=await r.json();if(!r.ok||!data.success)throw Error('Cannot inspect '+name);
  const deployment=data.result.deployments[0];
  if(name==='home-monitor-bot'){
    const response=await fetch(base,{headers:{Authorization:'Bearer '+token}});
    if(!response.ok||!(await response.text()).includes('handleBlinds'))throw Error('Published bot lacks the blinds handler');
  }
  report.workers.push({name,created_on:deployment.created_on,versions:deployment.versions});
}
const origin='https://home-monitor-dashboard.mykola-taran-88.workers.dev';
const html=await(await fetch(origin+'/')).text();
if(!['id="blindsRoot"','data-view="blinds"','/js/blinds.js','/css/blinds.css'].every(s=>html.includes(s)))throw Error('Published blind UI missing');
const main=await(await fetch(origin+'/js/dashboard.js')).text();
if(!main.includes('window.taronBlinds'))throw Error('Published dashboard lacks blind initialization');
for(const [path,file]of [['/js/blinds.js','assets/js/blinds.js'],['/css/blinds.css','assets/css/blinds.css']]){
  const response=await fetch(origin+path),bytes=Buffer.from(await response.arrayBuffer());
  const committed=execFileSync('git',['show','HEAD:'+file],{cwd:resolve(workspace,'home-monitor-dashboard')});
  if(!response.ok||!bytes.equals(committed))throw Error('Published blind module differs from committed source: '+path);
  report.assets.push({path,bytes:bytes.length,exact_match:true,reference:'Git HEAD blob (avoids Windows checkout CRLF conversion)'});
}
writeFileSync(resolve(root,'private/deployment-report.json'),JSON.stringify(report,null,2)+'\n');
console.log(JSON.stringify(report));
