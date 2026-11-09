"""Set/check the real board's persisted local cache opt-out through Digest/CSRF."""
import argparse,json,time,urllib.request,urllib.parse
from pathlib import Path
p=argparse.ArgumentParser(description=__doc__)
p.add_argument('action',choices=['set','check']);p.add_argument('--enabled',required=True,choices=['0','1'])
p.add_argument('--host',required=True);p.add_argument('--device',default='blind-01',choices=['blind-01','blind-02','blind-03'])
a=p.parse_args();root=Path(__file__).resolve().parents[1]
v={k:json.loads(s) for k,s in (line.split(':',1) for line in (root/'private'/(a.device+'.yaml')).read_text().splitlines() if ':' in line)}
base='http://'+a.host;m=urllib.request.HTTPPasswordMgrWithDefaultRealm();m.add_password(None,base+'/','admin',v['web_password'])
d=urllib.request.HTTPDigestAuthHandler(m);opener=urllib.request.build_opener(urllib.request.ProxyHandler({}),d)
def read():
 for n in range(4):
  try:
   d.reset_retry_count()
   with opener.open(base+'/taron/state',timeout=5) as r:return json.load(r)
  except (TimeoutError,OSError):
   if n==3:raise
   time.sleep(.25)
s=read();assert s['device_id']==a.device and not s['moving'] and s['schedule_cache']['supported']
expected=a.enabled=='1'
if a.action=='set':
 body=urllib.parse.urlencode({'payload':json.dumps({'type':'schedule_cache_local','enabled':expected})}).encode()
 d.reset_retry_count()
 with opener.open(urllib.request.Request(base+'/taron/action',data=body,headers={'Content-Type':'application/x-www-form-urlencoded','X-TarON-CSRF':s['csrf']}),timeout=10) as r:
  assert r.status==202;operation=json.load(r)['request_id']
 for n in range(30):
  s=read();result=next((o for o in s['operations'] if o['id']==operation),None)
  if result:assert not result['error'],result['error'];break
  time.sleep(.25)
 else:raise RuntimeError('Local permission result unconfirmed; do not repeat blindly')
assert s['schedule_cache']['local_enabled']==expected
print(json.dumps({'device':a.device,'boot_id':s['boot_id'],'firmware_elf_sha256':s['firmware_elf_sha256'],'local_enabled':expected,'cache_revision':s['schedule_cache']['revision'],'last_attempt_s':s['schedule_cache']['last_attempt_s'],'moving':s['moving']}))
