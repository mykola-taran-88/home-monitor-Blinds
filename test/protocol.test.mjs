import test from 'node:test';
import assert from 'node:assert/strict';
import { validateCommand, parsePayload, topic, CommandLedger, ServiceLease } from '../src/protocol.mjs';
const boot='9cf705a6-cfbb-4a70-99d3-91f2578b6651';
const id='0fb6c063-861c-4c02-a026-8de058d0d190';
const now=Date.parse('2026-11-07T16:30:00Z');
const context={homeId:'home-main',deviceId:'blind-01',bootId:boot,clockValid:true,utcMs:now,configRevision:4};
const command=(extra={})=>({schema_version:1,home_id:'home-main',device_id:'blind-01',command_id:id,target_boot_id:boot,
  type:'set_position',position_pct:60,source:'dashboard',actor_ref:'owner',issued_at:new Date(now).toISOString(),
  expires_at:new Date(now+15000).toISOString(),expected_config_revision:4,...extra});
test('valid command and topic use the spec contract',()=>{
  assert.equal(validateCommand(command(),context).ok,true);
  assert.equal(topic('home-main','blind-01','command'),'taron/v1/home-main/blinds/blind-01/command');
  assert.throws(()=>topic('home/#','blind-01','command'));
});
test('foreign boot, home, device, retained packets, stale config are rejected',()=>{
  for(const [extra,ctx,code] of [
    [{home_id:'other'},context,'WRONG_DEVICE'],[{device_id:'blind-02'},context,'WRONG_DEVICE'],
    [{target_boot_id:'aaaaaaaa-aaaa-aaaa-aaaa-aaaaaaaaaaaa'},context,'WRONG_BOOT'],
    [{}, {...context,retained:true},'RETAINED_COMMAND'],[{expected_config_revision:3},context,'CONFIG_REVISION_MISMATCH'],
  ]) assert.equal(validateCommand(command(extra),ctx).code,code);
});
test('strict types, limits, JSON size and unexpected fields',()=>{
  for(const v of [-1,101,1.5,'50',null]) assert.equal(validateCommand(command({position_pct:v}),context).ok,false);
  assert.equal(validateCommand(command({execute:'arbitrary'}),context).ok,false);
  assert.equal(parsePayload('null').ok,false); assert.equal(parsePayload('{').ok,false);
  assert.equal(parsePayload(JSON.stringify({x:'ї'.repeat(2050)})).code,'PAYLOAD_TOO_LARGE');
  assert.equal(validateCommand(command({command_id:{toString:null}}),context).ok,false);
  assert.equal(validateCommand(command({type:{toString:null}}),context).ok,false);
  assert.equal(validateCommand(command({issued_at:'2026-02-30T16:30:00Z'}),context).ok,false);
});
test('expiry, clock loss and future issue do not authorize new movement',()=>{
  assert.equal(validateCommand(command(),{...context,utcMs:now+15000}).code,'EXPIRED');
  assert.equal(validateCommand(command(),{...context,clockValid:false}).code,'CLOCK_UNSYNCED');
  assert.equal(validateCommand(command({issued_at:new Date(now+3000).toISOString()}),context).code,'ISSUED_IN_FUTURE');
});
test('stop remains boot scoped but works without UTC, calibration and a fresh time window',()=>{
  const c=command({type:'stop'}); delete c.position_pct; delete c.expected_config_revision;
  assert.equal(validateCommand(c,{...context,clockValid:false,utcMs:now+60000}).ok,true);
  assert.equal(validateCommand({...c,target_boot_id:'aaaaaaaa-aaaa-aaaa-aaaa-aaaaaaaaaaaa'},context).code,'WRONG_BOOT');
});
test('canonical duplicate returns ack; changed payload is a conflict',()=>{
  const ledger=new CommandLedger(); const c=command();
  assert.equal(ledger.reserve(c,0).duplicate,false);
  ledger.acknowledge(id,{status:'started'});
  const reordered=Object.fromEntries(Object.entries(c).reverse());
  assert.deepEqual(ledger.reserve(reordered,100).ack,{status:'started'});
  assert.equal(ledger.reserve(command({position_pct:50}),200).code,'COMMAND_ID_CONFLICT');
});
test('active records are not evicted; a full ledger cannot block stop',()=>{
  const ledger=new CommandLedger({capacity:1}); ledger.reserve(command(),0);
  assert.equal(ledger.reserve(command({command_id:'aaaaaaaa-aaaa-aaaa-aaaa-aaaaaaaaaaaa'}),130000).code,'RATE_LIMITED');
  assert.equal(ledger.reserve(command({command_id:'bbbbbbbb-bbbb-bbbb-bbbb-bbbbbbbbbbbb',type:'stop'}),130000).ok,true);
  ledger.acknowledge(id,{status:'completed'},true);
  assert.equal(ledger.reserve(command({command_id:'aaaaaaaa-aaaa-aaaa-aaaa-aaaaaaaaaaaa'}),130001).ok,true);
});
test('terminal result cannot regress',()=>{
  const ledger=new CommandLedger(); ledger.reserve(command(),0);
  ledger.acknowledge(id,{status:'completed'},true);
  assert.equal(ledger.acknowledge(id,{status:'started'}),false);
  assert.equal(ledger.reserve(command(),100).ack.status,'completed');
});
test('more than 128 renewals neither create commands nor change the absolute deadline',()=>{
  const lease=new ServiceLease(id,boot,0); const ledger=new CommandLedger();
  for(let i=1;i<=200;i++) assert.equal(lease.renew({service_lease_id:id,target_boot_id:boot,valid_for_ms:750,lease_seq:i},i*250),true);
  assert.equal(ledger.entries.size,0); assert.equal(lease.expired(50750),true);
  assert.equal(lease.renew({service_lease_id:id,target_boot_id:boot,valid_for_ms:750,lease_seq:201},50750),false);
});
test('old or repeated renewals and renewals after stop cannot extend a lease',()=>{
  const lease=new ServiceLease(id,boot,0), m={service_lease_id:id,target_boot_id:boot,valid_for_ms:750,lease_seq:1};
  assert.equal(lease.renew(m,100),true); assert.equal(lease.renew(m,600),false);
  assert.equal(lease.expired(850),true);
  lease.stop(); assert.equal(lease.renew({...m,lease_seq:2},200),false);
});
