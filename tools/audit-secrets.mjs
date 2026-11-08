// Exact-value audit. Only filenames/key names can be reported, never values.
import {readFileSync,readdirSync,existsSync} from 'node:fs';
import {resolve,extname} from 'node:path';
const root=resolve(import.meta.dirname,'..'),workspace=resolve(root,'..');
const needles=[];
for(const id of ['blind-01','blind-02','blind-03']){
  for(const line of readFileSync(resolve(root,'private',id+'.yaml'),'utf8').split('\n')){
    const i=line.indexOf(':');if(i<0)continue;
    const key=line.slice(0,i),value=JSON.parse(line.slice(i+1));
    if(/password|device_token/.test(key)&&value.length>=8)needles.push({key:id+':'+key,value});
  }
}
const bot=JSON.parse(readFileSync(resolve(root,'private/bot-secret.json'),'utf8'));
needles.push({key:'BLINDS_API_TOKEN',value:bot.BLINDS_API_TOKEN});
const extensions=new Set(['.js','.mjs','.json','.jsonc','.yaml','.yml','.py','.h','.cpp','.md','.css','.html','.sql','.log','.toml']);
const files=[];
const hardware=resolve(root,'private/hardware');
function sanitizedLogs(folder){
  for(const entry of readdirSync(folder,{withFileTypes:true})){
    const path=resolve(folder,entry.name);
    if(entry.isDirectory())sanitizedLogs(path);
    else if(entry.name.startsWith('serial-')&&entry.name.endsWith('.log'))files.push(path);
  }
}
if(existsSync(hardware))for(const entry of readdirSync(hardware,{withFileTypes:true}))if(entry.isDirectory()){
  const folder=resolve(hardware,entry.name),wifi=resolve(folder,'wifi-target.json');
  if(existsSync(wifi)){
    const value=JSON.parse(readFileSync(wifi,'utf8')).password;
    if(typeof value==='string'&&value.length>=8)needles.push({key:'selected_wifi_password',value});
  }
  sanitizedLogs(folder);
}
function visit(path){if(!existsSync(path))return;for(const entry of readdirSync(path,{withFileTypes:true})){const full=resolve(path,entry.name);if(entry.isDirectory()){if(!['.git','node_modules','.esphome','__pycache__'].includes(entry.name))visit(full);}else if(extensions.has(extname(full)))files.push(full);}}
for(const part of ['firmware','src','test','tools','docs','.build/logs'])visit(resolve(root,part));
for(const project of ['home-monitor-api','home-monitor-bot','home-monitor-dashboard'])for(const part of ['src','assets','test','.wrangler/blinds-release-dry'])visit(resolve(workspace,project,part));
let matches=0;
for(const file of files){const text=readFileSync(file,'utf8');for(const needle of needles)if(text.includes(needle.value)){console.error('Credential found in '+file+' ('+needle.key+')');matches++;}}
if(matches)throw Error('Credential audit failed');
console.log(`PASS exact credential audit: ${files.length} source, contract, UI, test, build-log and bundle text files; no production raw key values found.`);
