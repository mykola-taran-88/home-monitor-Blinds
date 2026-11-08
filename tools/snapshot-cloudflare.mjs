// Read-only backup of the currently deployed Workers; credentials stay in memory.
import {readFileSync,mkdirSync,writeFileSync} from 'node:fs';
import {resolve} from 'node:path';
const root=resolve(import.meta.dirname,'..');
const path=resolve(process.env.APPDATA,'xdg.config/.wrangler/config/default.toml');
const config=readFileSync(path,'utf8');
const token=config.match(/^oauth_token\s*=\s*"([^"]+)"/m)?.[1] || config.match(/^api_token\s*=\s*"([^"]+)"/m)?.[1];
if(!token)throw Error('Run wrangler login for the configured account');
const account='b7518dbfd097b235560b04aaed89da16';
const out=resolve(root,'private/cloudflare-before-blinds');
mkdirSync(out,{recursive:true});
for(const name of ['smart-home-api-v2','home-monitor-bot','home-monitor-dashboard']){
  const endpoint=`https://api.cloudflare.com/client/v4/accounts/${account}/workers/scripts/${name}`;
  for(const [suffix,filename] of [['','source.multipart'],['/deployments','deployments.json'],['/settings','settings.json']]){
    const response=await fetch(endpoint+suffix,{headers:{Authorization:'Bearer '+token}});
    if(!response.ok)throw Error(`Snapshot ${name} ${suffix}: HTTP ${response.status}`);
    const value=await response.text();
    const file=resolve(out,name+'-'+filename);
    if(!readExists(file))writeFileSync(file,value,{mode:0o600});
    if(!suffix)console.log(JSON.stringify({name,bytes:value.length,content_type:response.headers.get('content-type'),voice_present:/googleSpeech|createTarONVoice/.test(value),hourly_aggregates_present:/power_hourly/.test(value)}));
  }
}
function readExists(path){try{readFileSync(path);return true;}catch(error){if(error.code==='ENOENT')return false;throw error;}}
console.log('Pre-blinds Worker sources, settings and deployments saved privately. No secret values printed.');
