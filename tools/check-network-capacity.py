"""Check network admission capacity without sending motor commands."""
import urllib.request,urllib.error,http.client,json,time,re
from pathlib import Path
import argparse
from datetime import datetime,timezone
parser=argparse.ArgumentParser(description="Read-only five-client socket budget check; all test sockets are closed")
parser.add_argument('--device',choices=['blind-01','blind-02','blind-03'],required=True)
parser.add_argument('--host',required=True);parser.add_argument('--output',type=Path,required=True)
a=parser.parse_args()
if re.search(r'[/\\:@?#\s]',a.host):parser.error('Use a LAN hostname or IPv4 address')
root=Path(__file__).resolve().parents[1];host=a.host;s=(root/'private'/(a.device+'.yaml')).read_text(encoding='utf-8-sig');secret=json.loads(re.search(r'^\s*web_password:\s*(.+)$',s,re.M).group(1))
pm=urllib.request.HTTPPasswordMgrWithDefaultRealm();pm.add_password(None,'http://'+host,'admin',secret);digest=urllib.request.HTTPDigestAuthHandler(pm)
connections=[];all_connections=[];report=[]
def out(d):report.append(d);print(json.dumps(d),flush=True);a.output.parent.mkdir(parents=True,exist_ok=True);a.output.write_text(json.dumps({'device':a.device,'checked_at':datetime.now(timezone.utc).isoformat(),'steps':report},indent=2))
def opened():
 c=http.client.HTTPConnection(host,timeout=4);all_connections.append(c);c.request('GET','/taron/state',headers={'Connection':'keep-alive'});r=c.getresponse();challenge=r.getheader('WWW-Authenticate');status=r.status;r.read()
 if status!=401:raise RuntimeError('Expected authentication challenge')
 chal=urllib.request.parse_keqv_list(urllib.request.parse_http_list(challenge[7:]));req=urllib.request.Request('http://'+host+'/taron/state');header='Digest '+digest.get_authorization(req,chal)
 c.request('GET','/taron/state',headers={'Authorization':header,'Connection':'keep-alive'});r=c.getresponse();b=r.read();assert r.status==200;assert not json.loads(b)['moving'];return c
try:
 for i in range(5):
  c=opened();connections.append(c);out({'stage':'held','count':len(connections),'socket_alive':c.sock is not None});time.sleep(2)
  if i in [2,3,4]:
   t=time.monotonic();probe=None
   try:
    probe=opened();out({'stage':'extra_probe','held':len(connections),'status':200,'seconds':round(time.monotonic()-t,3)})
   except Exception as e:out({'stage':'extra_probe','held':len(connections),'error':type(e).__name__,'seconds':round(time.monotonic()-t,3)})
   finally:
    if probe:probe.close()
 time.sleep(8)
except Exception as e:out({'stage':'test_error','error':type(e).__name__})
finally:
 for c in all_connections:c.close()
 out({'stage':'released','count':len(connections)})
probes=[x for x in report if x.get('stage')=='extra_probe']
assert len(connections)==5 and len(probes)==3 and all(x.get('status')==200 for x in probes), 'Socket-capacity test failed; inspect recorded steps'
