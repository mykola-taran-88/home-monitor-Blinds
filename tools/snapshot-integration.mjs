// Private restore point before a coordinated release. Never print credentials.
import { readFileSync, writeFileSync, mkdirSync, cpSync, existsSync } from 'node:fs';
import { resolve } from 'node:path';
import { execFileSync } from 'node:child_process';
const root=resolve(import.meta.dirname,'..'),workspace=resolve(root,'..');
const stamp=new Date().toISOString().replace(/[:.]/g,'-');
const out=resolve(root,'private','integration-'+stamp);mkdirSync(out,{recursive:true});
const auth=readFileSync(resolve(process.env.APPDATA,'xdg.config/.wrangler/config/default.toml'),'utf8');
const token=auth.match(/^oauth_token\s*=\s*"([^"]+)"/m)?.[1]||auth.match(/^api_token\s*=\s*"([^"]+)"/m)?.[1];
if(!token)throw Error('Configured Cloudflare credential missing');
const projects=['home-monitor-dashboard','home-monitor-bot','home-monitor-api'];
const heads={};
for(const project of projects){
  const dir=resolve(workspace,project);if(!existsSync(resolve(dir,'.git')))throw Error('Expected an independent Git repository');
  heads[project]=execFileSync('git',['rev-parse','HEAD'],{cwd:dir,encoding:'utf8'}).trim();
  for(const part of ['src','assets','test','package.json','package-lock.json','wrangler.toml','wrangler.jsonc','README.md','.gitignore']){
    if(existsSync(resolve(dir,part)))cpSync(resolve(dir,part),resolve(out,project,part),{recursive:true});
  }
}
for(const name of ['smart-home-api-v2','home-monitor-bot','home-monitor-dashboard']){
  const endpoint=`https://api.cloudflare.com/client/v4/accounts/b7518dbfd097b235560b04aaed89da16/workers/scripts/${name}`;
  for(const [suffix,file] of [['','source.multipart'],['/settings','settings.json'],['/deployments','deployments.json'],['/schedules','schedules.json']]){
    const r=await fetch(endpoint+suffix,{headers:{Authorization:'Bearer '+token},signal:AbortSignal.timeout(20000)});
    if(!r.ok)throw Error(`Snapshot ${name} ${file}: HTTP ${r.status}`);
    writeFileSync(resolve(out,name+'-'+file),await r.text(),{mode:0o600});
  }
}
writeFileSync(resolve(out,'heads.json'),JSON.stringify(heads,null,2));
console.log(JSON.stringify({private_restore_point:out,heads}));
