import test from 'node:test';
import assert from 'node:assert/strict';
import {readFileSync,readdirSync} from 'node:fs';
const root=new URL('../',import.meta.url);
test('HTTP client capacity leaves room for WSS, DNS/SNTP, OTA and reconnects',()=>{
 const yaml=readFileSync(new URL('firmware/base/roller.yaml',root),'utf8');
 const sockets=Number(yaml.match(/CONFIG_LWIP_MAX_SOCKETS:\s*["']?(\d+)/)?.[1]);
 // Pinned ESPHome/IDF HTTP server: seven client sessions; measured five
 // service sockets on C3. Two additional slots cover overlapping reconnect/DNS.
 assert.ok(Number.isInteger(sockets)&&sockets>=7+5+2,
  'Global socket pool must exceed HTTP admission capacity plus service/reconnect reserve');
});
test('release excludes diagnostic cloud-pause controls and worker',()=>{
 const dir=new URL('firmware/components/roller_guard/',root);
 const files=readdirSync(dir).filter(x=>/\.(cpp|h)$/.test(x));
 const source=files.map(x=>readFileSync(new URL(x,dir),'utf8')).join('\n');
 assert.ok(!source.includes('diagnostic_cloud_pause'));
 assert.ok(!source.includes('taron-diag'));
 assert.ok(!files.includes('diagnostic.cpp'));
});
test('device-reported version matches the artifact builder version',()=>{
 const source=readFileSync(new URL('firmware/components/roller_guard/roller_guard.cpp',root),'utf8');
 const builder=readFileSync(new URL('tools/build-firmware.py',root),'utf8');
 const runtime=source.match(/root\["firmware_version"\]="([^"]+)"/)[1];
 const manifest=builder.match(/'firmware_version':'([^']+)'/)[1];
 assert.match(runtime,/^\d+\.\d+\.\d+$/);assert.equal(runtime,manifest);
});
