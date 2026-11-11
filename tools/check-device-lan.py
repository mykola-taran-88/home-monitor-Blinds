"""Verify the real board through its guarded LAN API without fabricating facts."""
import argparse
from datetime import datetime,timezone
import gzip
import hashlib
import json
from pathlib import Path
import re
import time
import urllib.error
import urllib.parse
import urllib.request

p=argparse.ArgumentParser(description=__doc__)
p.add_argument('--device',required=True,choices=['blind-01','blind-02','blind-03'])
p.add_argument('--host',required=True)
p.add_argument('--output',required=True,type=Path)
p.add_argument('--confirm-usb-only-no-motor',action='store_true')
a=p.parse_args()
if re.search(r'[/\\:@?#\s]',a.host):p.error('Use a LAN hostname or IPv4 address')
root=Path(__file__).resolve().parents[1]
values={}
for line in (root/'private'/(a.device+'.yaml')).read_text(encoding='utf-8').splitlines():
    if ':' in line:
        key,value=line.split(':',1);values[key]=json.loads(value)
manifest=json.loads((root/'.build/artifacts'/a.device/'manifest.json').read_text(encoding='utf-8'))
base='http://'+a.host
passwords=urllib.request.HTTPPasswordMgrWithDefaultRealm()
passwords.add_password(None,base+'/','admin',values['web_password'])
plain=urllib.request.build_opener(urllib.request.ProxyHandler({}))
digest=urllib.request.HTTPDigestAuthHandler(passwords)
auth=urllib.request.build_opener(urllib.request.ProxyHandler({}),digest)

read_retries=0
def request(path,opener=auth,payload=None,csrf=None):
    # urllib does not reset its digest retry count when an authenticated
    # request intentionally ends in a 403/405. Each probe is a new exchange.
    digest.reset_retry_count()
    headers={};data=None
    if payload is not None:
        data=urllib.parse.urlencode({'payload':json.dumps(payload)}).encode()
        headers['Content-Type']='application/x-www-form-urlencoded'
    if csrf is not None:headers['X-TarON-CSRF']=csrf
    req=urllib.request.Request(base+path,data=data,headers=headers)
    global read_retries
    for attempt in range(3 if payload is None else 1):
        try:
            digest.reset_retry_count()
            with opener.open(req,timeout=5) as response:return response.status,response.read()
        except urllib.error.HTTPError as error:
            code=error.code;data=error.read();error.close();return code,data
        except (TimeoutError,urllib.error.URLError):
            if payload is not None or attempt==2:raise
            read_retries+=1;time.sleep(.25)

def state():
    code,data=request('/taron/state');assert code==200,'Authenticated state unavailable'
    return json.loads(data)

checks={};initial=state()
assert initial['device_id']==a.device
assert initial['firmware_elf_sha256']==manifest['artifacts']['firmware.elf']['sha256'],'Wrong image'
assert initial['boot_healthy'] and initial['storage_verified'] and initial['clock_valid']
assert not initial['moving'] and not initial['provisioning_active']
checks['full_elf_identity']=True;checks['storage_clock_and_boot_health']=True
assert request('/taron/state',opener=plain)[0]==401
checks['digest_required']=True
assert request('/update')[0]==403
assert request('/update',payload={'type':'noop'})[0]==403
assert request('/wifisave')[0]==403
assert request('/cover/blind/open')[0]==403
checks['http_ota_stock_cover_and_url_wifi_blocked']=True
assert request('/taron/action')[0]==405
assert request('/taron/action',payload={'type':'stop'})[0]==403
checks['method_and_csrf_gates']=True
status,html=request('/')
# The local firmware serves the exact source bytes compressed; compare after
# decompression without normalizing newlines (gzip preserves them verbatim).
if html.startswith(b'\x1f\x8b'):
    html=gzip.decompress(html)
expected_ui=hashlib.sha256((root/'firmware/local-ui/index.html').read_bytes()).hexdigest()
assert status==200 and hashlib.sha256(html).hexdigest()==expected_ui,f'Local UI mismatch: HTTP {status}, {len(html)} bytes'
checks['self_contained_local_ui']=True
assert b'cache-local' in html and b'schedule_cache_local' in html
checks['autonomous_schedule_cache_settings_present']=True

if a.confirm_usb_only_no_motor:
    assert not initial['calibration_valid'] and initial['position_pct'] is None
    assert initial['position_quality']=='unknown' and not initial['physical_presence']
    assert initial['calibration_stage']=='none'
    def action(payload,expected):
        current=state()
        code,data=request('/taron/action',payload=payload,csrf=current['csrf'])
        assert code==202,'Guarded action did not return 202'
        command=json.loads(data)['request_id']
        for _ in range(30):
            time.sleep(.1);current=state()
            result=next((op for op in current['operations'] if op['id']==command),None)
            if result is not None:
                assert result['error']==expected,'Unexpected operation result'
                assert not current['moving'] and current['position_pct'] is None
                return
        raise AssertionError('Operation result missing')
    action({'type':'service_begin'},'physical_presence_required')
    checks['service_requires_physical_presence']=True
    action({'type':'open'},'calibration_required')
    checks['uncalibrated_motion_rejected']=True
    # A scheduled-origin local STOP does not create an unnecessary manual pause.
    action({'type':'stop','source':'schedule'},'')
    checks['stop_accepted_without_motion']=True
    checks['local_action_status_202']=True

final=state()
assert final['boot_id']==initial['boot_id'] and final['config_revision']==initial['config_revision']
fields=['device_id','boot_id','firmware_version','firmware_elf_sha256','uptime_ms','state','moving',
        'position_pct','position_quality','calibration_valid','config_revision','boot_healthy',
        'storage_verified','clock_valid','provisioning_active','guard_loop_max_gap_ms',
        'guard_loop_max_gap_at_ms','guard_loop_max_work_ms','guard_loop_slowest_work',
        'output_guard_started','output_guard_samples','output_guard_max_gap_ms','output_guard_max_work_us','output_guard_heartbeat_limit_ms','output_guard_dispatch']
report={'checked_at':datetime.now(timezone.utc).isoformat(),'host':a.host,'read_retries':read_retries,
        'conditions':'USB only, no driver/motor/buttons' if a.confirm_usb_only_no_motor else 'read-only LAN checks',
        'checks':checks,'state':{key:final.get(key) for key in fields}}
a.output.parent.mkdir(parents=True,exist_ok=True)
a.output.write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
print(json.dumps(report))
