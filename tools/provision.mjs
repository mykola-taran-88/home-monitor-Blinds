import {randomBytes,createHash} from 'node:crypto';
import {mkdirSync,writeFileSync,existsSync} from 'node:fs';
import {resolve,dirname} from 'node:path';
import {fileURLToPath} from 'node:url';
const root=resolve(dirname(fileURLToPath(import.meta.url)),'..');
const out=resolve(root,'private');
const endpoint='wss://smart-home-api-v2.mykola-taran-88.workers.dev/api/v1/blind-devices/connect';
mkdirSync(out,{recursive:true});
const manifest=resolve(out,'provisioning.json');
if(existsSync(manifest)) {console.log('Existing provisioning retained; no credentials rotated.');process.exit(0);}
const secret=()=>randomBytes(32).toString('base64url'),sha=s=>createHash('sha256').update(s).digest('hex');
const records=[],sql=[],cards=[];
for(const id of ['blind-01','blind-02','blind-03']){
  const token=secret(),values={setup_password:secret().slice(0,20),web_password:secret().slice(0,24),ota_password:secret(),
    mqtt_host:'localhost',mqtt_username:id,mqtt_password:secret(),cloud_url:endpoint,device_token:token};
  writeFileSync(resolve(out,id+'.yaml'),Object.entries(values).map(([k,v])=>k+': '+JSON.stringify(v)).join('\n')+'\n',{mode:0o600});
  sql.push(`INSERT OR IGNORE INTO blind_principals(token_hash,home_id,kind,device_id,principal_id) VALUES('${sha(token)}','home-main','device','${id}','${id}');`);
  records.push({device_id:id,token_hash:sha(token),secret_file:id+'.yaml'});
  cards.push(`${id}\nWi-Fi налаштування: TarON-${id}-Setup\nSetup AP: відкрита мережа без пароля; локальна вебсторінка захищена\nАдреса першого налаштування: http://192.168.4.1\nЛокальний адміністратор: admin\nПароль локальної сторінки: ${values.web_password}\n`);
}
const botToken=secret();
writeFileSync(resolve(out,'bot-secret.json'),JSON.stringify({BLINDS_API_TOKEN:botToken,BLINDS_BOT_TOKEN_HASH:sha(botToken)},null,2),{mode:0o600});
writeFileSync(resolve(out,'register-devices.sql'),sql.join('\n')+'\n',{mode:0o600});
writeFileSync(resolve(out,'install-cards.txt'),cards.join('\n'),{mode:0o600});
writeFileSync(manifest,JSON.stringify({created_at:new Date().toISOString(),home_id:'home-main',endpoint,devices:records},null,2),{mode:0o600});
console.log('Generated three unique device configurations, registration hashes and local installation cards in private/. No secrets printed.');
