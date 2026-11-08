// Installs only the scoped blind service credentials; never logs their values.
import {readFileSync} from 'node:fs';
import {resolve} from 'node:path';
import {spawnSync} from 'node:child_process';
const root=resolve(import.meta.dirname,'..'),workspace=resolve(root,'..');
const secrets=JSON.parse(readFileSync(resolve(root,'private/bot-secret.json'),'utf8'));
const cli=resolve(workspace,'home-monitor-dashboard/node_modules/wrangler/bin/wrangler.js');
for(const [project,key] of [['home-monitor-api','BLINDS_BOT_TOKEN_HASH'],['home-monitor-bot','BLINDS_API_TOKEN']]){
  const result=spawnSync(process.execPath,[cli,'secret','put',key],{cwd:resolve(workspace,project),input:secrets[key]+'\n',encoding:'utf8',env:{...process.env,NODE_OPTIONS:[process.env.NODE_OPTIONS,'--use-system-ca'].filter(Boolean).join(' ')}});
  const redact=s=>Object.values(secrets).reduce((text,value)=>text.replaceAll(value,'[REDACTED]'),s||'');
  if(result.status!==0){console.error(redact(result.stderr));console.error(redact(result.stdout));throw Error('Scoped credential configuration failed for '+project);}
  console.log(project+': '+key+' configured; value hidden.');
}
