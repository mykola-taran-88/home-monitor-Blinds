"""Verify the new device credential, retired credential and healthy persisted Wi-Fi."""
import argparse,json,time,urllib.request,urllib.error
from pathlib import Path
from datetime import datetime,timezone
p=argparse.ArgumentParser(description=__doc__)
p.add_argument('--device',required=True);p.add_argument('--host',required=True)
p.add_argument('--old-secrets',required=True,type=Path);p.add_argument('--output',required=True,type=Path)
a=p.parse_args();root=Path(__file__).resolve().parents[1]
def values(path):return {k:json.loads(v) for k,v in (s.split(':',1) for s in path.read_text(encoding='utf-8').splitlines() if ':' in s)}
new=values(root/'private'/(a.device+'.yaml'));old=values(a.old_secrets)
assert new['web_password']!=old['web_password']
assert new['ota_password']==old['ota_password'] and new['device_token']==old['device_token']
manifest=json.loads((root/'.build/artifacts'/a.device/'manifest.json').read_text(encoding='utf-8'))
url='http://'+a.host+'/taron/state'
def opener(password):
 m=urllib.request.HTTPPasswordMgrWithDefaultRealm();m.add_password(None,url,'admin',password)
 return urllib.request.build_opener(urllib.request.ProxyHandler({}),urllib.request.HTTPDigestAuthHandler(m))
deadline=time.monotonic()+180;state=None
while time.monotonic()<deadline:
 try:
  with opener(new['web_password']).open(url,timeout=3) as r:current=json.load(r)
  if (current.get('device_id')==a.device and current.get('firmware_elf_sha256')==manifest['artifacts']['firmware.elf']['sha256']
      and current.get('boot_healthy') and current.get('clock_valid') and current.get('storage_verified') and not current.get('provisioning_active')):
   state=current;break
 except (OSError,ValueError):pass
 time.sleep(.5)
assert state is not None,'New credential / healthy home Wi-Fi not confirmed'
# One explicit Digest attempt: urllib's automatic retries otherwise repeat
# an intentionally incorrect password until the embedded server closes it.
plain=urllib.request.build_opener(urllib.request.ProxyHandler({}))
try:
 with plain.open(url,timeout=5) as r:raise AssertionError('Authentication missing')
except urllib.error.HTTPError as e:
 assert e.code==401;challenge=e.headers['WWW-Authenticate'];e.read();e.close()
manager=urllib.request.HTTPPasswordMgrWithDefaultRealm();manager.add_password(None,url,'admin',old['web_password'])
handler=urllib.request.HTTPDigestAuthHandler(manager)
req=urllib.request.Request(url)
fields=urllib.request.parse_keqv_list(urllib.request.parse_http_list(challenge.split(' ',1)[1]))
req.add_header('Authorization','Digest '+handler.get_authorization(req,fields))
try:
 with plain.open(req,timeout=5) as r:raise AssertionError('Retired credential still accepted')
except urllib.error.HTTPError as e:
 assert e.code==401;e.read();e.close()
assert not state['moving'] and state['position_pct'] is None
fields=['device_id','boot_id','firmware_version','firmware_elf_sha256','boot_healthy','storage_verified','clock_valid','provisioning_active','state','moving','position_pct','uptime_ms']
report={'checked_at':datetime.now(timezone.utc).isoformat(),'checks':{'new_web_credential_accepted':True,'retired_web_credential_rejected':True,'wifi_persisted_without_reprovisioning':True,'ota_and_device_credentials_preserved':True},'state':{k:state.get(k) for k in fields}}
a.output.write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8');print(json.dumps(report))
