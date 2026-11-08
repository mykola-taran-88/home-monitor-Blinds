"""Join the unique setup AP, verify device identity, save selected Wi-Fi, restore PC Wi-Fi."""
import argparse,json,re,subprocess,sys,time,urllib.request,urllib.parse,xml.etree.ElementTree as E
from pathlib import Path

p=argparse.ArgumentParser()
p.add_argument('--device',required=True,choices=['blind-01','blind-02','blind-03'])
p.add_argument('--hardware-dir',required=True,type=Path)
p.add_argument('--restore-profile',required=True)
p.add_argument('--device-host',help='LAN address after saving; defaults to the device mDNS hostname')
p.add_argument('--probe-only',action='store_true',help='Verify setup AP and guarded HTTP without submitting Wi-Fi credentials')
a=p.parse_args();root=Path(__file__).resolve().parents[1]
values={}
for line in (root/'private'/(a.device+'.yaml')).read_text(encoding='utf-8').splitlines():
    if ':' in line:
        key,value=line.split(':',1);values[key]=json.loads(value)
target=json.loads((a.hardware_dir/'wifi-target.json').read_text(encoding='utf-8'))
manifest=json.loads((root/'.build/artifacts'/a.device/'manifest.json').read_text(encoding='utf-8'))
ap='TarON-'+a.device+'-Setup'
ns='http://www.microsoft.com/networking/WLAN/profile/v1'
E.register_namespace('',ns)
def child(parent,name,text=None):
    element=E.SubElement(parent,'{'+ns+'}'+name)
    if text is not None:element.text=text
    return element
profile=E.Element('{'+ns+'}WLANProfile');child(profile,'name',ap)
ssid=child(child(profile,'SSIDConfig'),'SSID');child(ssid,'name',ap)
child(profile,'connectionType','ESS');child(profile,'connectionMode','manual')
security=child(child(profile,'MSM'),'security');auth=child(security,'authEncryption')
for key,value in [('authentication','open'),('encryption','none'),('useOneX','false')]:child(auth,key,value)
profile_path=a.hardware_dir/'setup-ap.xml';E.ElementTree(profile).write(profile_path,encoding='utf-8',xml_declaration=True)
def netsh(*args):
    result=subprocess.run(['netsh','wlan',*args],capture_output=True)
    if result.returncode:raise RuntimeError('Windows Wi-Fi operation failed')
    return result
plain=urllib.request.build_opener(urllib.request.ProxyHandler({}))
passwords=urllib.request.HTTPPasswordMgrWithDefaultRealm()
passwords.add_password(None,'http://192.168.4.1/','admin',values['web_password'])
digest=urllib.request.HTTPDigestAuthHandler(passwords)
authenticated=urllib.request.build_opener(urllib.request.ProxyHandler({}),digest)
result={'device':a.device,'target_ssid':target['ssid'],'submitted':False,'saved':False}
try:
    netsh('add','profile','filename='+str(profile_path.resolve()),'user=current')
    # Some WLAN drivers retain the previous 5 GHz association while a direct
    # connect to the C3's 2.4 GHz AP is pending. Explicitly leave it first.
    netsh('disconnect');time.sleep(1)
    netsh('connect','name='+ap,'ssid='+ap)
    associated=False
    for attempt in range(60):
        status=netsh('show','interfaces').stdout.decode('utf-8',errors='replace')
        current=re.search(r'^\s*SSID\s*:\s*(.*?)\s*$',status,re.MULTILINE)
        if current and current.group(1)==ap:associated=True;break
        time.sleep(.5)
    if not associated:raise RuntimeError('Windows did not associate with the selected setup AP')
    state=None;last_error=None
    for attempt in range(30):
        try:
            digest.reset_retry_count()
            with authenticated.open('http://192.168.4.1/taron/state',timeout=2) as response:state=json.load(response)
            break
        except Exception as error:
            last_error=type(error).__name__+(' HTTP '+str(error.code) if isinstance(error,urllib.error.HTTPError) else '')
            time.sleep(.5)
    if state is None:
        status=netsh('show','interfaces').stdout.decode('utf-8',errors='replace')
        current=re.search(r'^\s*SSID\s*:\s*(.*?)\s*$',status,re.MULTILINE)
        result['probe_error']=last_error;result['associated_ssid']=current.group(1) if current else None
        raise RuntimeError('Setup AP state probe failed: '+str(last_error))
    fields=['device_id','boot_id','state','position_pct','position_quality','calibration_valid','config_revision','storage_verified','provisioning_active','firmware_version','firmware_elf_sha256','uptime_ms']
    result['before']={key:state.get(key) for key in fields}
    result['expected_elf_sha256']=manifest['artifacts']['firmware.elf']['sha256']
    if state.get('device_id')!=a.device or state.get('firmware_elf_sha256')!=manifest['artifacts']['firmware.elf']['sha256']:
        raise RuntimeError('Device identity/image mismatch; Wi-Fi credentials were not sent')
    result['setup_guard_checks']={}
    for path in ['/update','/wifisave']:
        blocked=False
        for attempt in range(3):
            try:
                digest.reset_retry_count()
                with authenticated.open('http://192.168.4.1'+path,timeout=4) as response:
                    raise RuntimeError('Unguarded setup route was available')
            except urllib.error.HTTPError as error:
                status=error.code;error.read();error.close()
                if status!=403:raise RuntimeError('Setup route was not blocked with HTTP 403') from None
                blocked=True;result['setup_guard_checks'][path]=403;break
            except (TimeoutError,urllib.error.URLError):time.sleep(.5)
        if not blocked:raise RuntimeError('Setup guard probe timed out: '+path)
    result['setup_http_ota_and_url_wifi_blocked']=True
    if a.probe_only:
        result['probe_only']=True
        print(json.dumps(result));sys.exit(0)
    # Use the digest/CSRF guarded POST API; the stock portal's GET endpoint
    # would place the Wi-Fi password in a URL.
    data=urllib.parse.urlencode({'payload':json.dumps({'type':'wifi_config','ssid':target['ssid'],'password':target['password']})}).encode()
    request=urllib.request.Request('http://192.168.4.1/taron/action',data=data,headers={'Content-Type':'application/x-www-form-urlencoded','X-TarON-CSRF':state['csrf']})
    digest.reset_retry_count()
    with authenticated.open(request,timeout=5) as response:
        if response.status!=202:raise RuntimeError('Wi-Fi save was not accepted')
        result['request_id']=json.load(response)['request_id']
    result['submitted']=True
    time.sleep(2)
finally:
    netsh('connect','name='+a.restore_profile)
    (a.hardware_dir/'wifi-onboarding.json').write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8')
host=a.device_host or 'taron-'+a.device+'.local'
if re.search(r'[/\\:@?#\s]',host):raise RuntimeError('Invalid LAN device host')
passwords.add_password(None,'http://'+host+'/','admin',values['web_password'])
for attempt in range(30):
    try:
        digest.reset_retry_count()
        with authenticated.open('http://'+host+'/taron/state',timeout=2) as response:after=json.load(response)
        if after.get('device_id')==a.device and after.get('firmware_elf_sha256')==result['expected_elf_sha256'] and not after.get('provisioning_active'):
            result['saved']=True;result['lan_host']=host
            result['after']={key:after.get(key) for key in fields};break
    except Exception:pass
    time.sleep(.5)
(a.hardware_dir/'wifi-onboarding.json').write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8')
print(json.dumps(result))
if not result['saved']:raise RuntimeError('Wi-Fi submitted but LAN connection not confirmed; inspect the saved report')
