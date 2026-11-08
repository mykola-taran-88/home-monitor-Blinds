"""USB-only real bootloader rollback acceptance, followed by restoring a valid slot."""
import argparse,hashlib,json,os,struct,subprocess,sys,time,urllib.request
from datetime import datetime,timezone
from pathlib import Path
from esphome.espota2 import run_ota
p=argparse.ArgumentParser(description=__doc__)
p.add_argument('--host',required=True);p.add_argument('--hardware-dir',required=True,type=Path)
p.add_argument('--port',required=True);p.add_argument('--confirm-usb-only-no-motor',action='store_true')
a=p.parse_args();assert a.confirm_usb_only_no_motor
root=Path(__file__).resolve().parents[1];hw=a.hardware_dir.resolve();assert hw.is_relative_to((root/'private').resolve())
values={k:json.loads(v) for k,v in (s.split(':',1) for s in (root/'private/blind-01.yaml').read_text().splitlines() if ':' in s)}
folder=root/'.build/artifacts/blind-01';manifest=json.loads((folder/'manifest.json').read_text())
expected=manifest['artifacts']['firmware.elf']['sha256'];version=manifest['firmware_version']
probe=Path('C:/taron-build/rollback-probe/build/taron_rollback_probe.bin')
data=probe.read_bytes();assert data[0]==0xe9 and int.from_bytes(data[12:14],'little')==5 and b'TEST-ONLY-ROLLBACK' in data
def layout(path):
 result=[];table=path.read_bytes()
 for offset in range(0,len(table),32):
  fields=struct.unpack('<HBBII16sI',table[offset:offset+32])
  if fields[0]!=0x50aa:break
  result.append(fields[1:])
 return result
assert layout(probe.parent/'partition_table/partition-table.bin')==layout(folder/'partitions.bin')
url='http://'+a.host+'/taron/state'
def state():
 m=urllib.request.HTTPPasswordMgrWithDefaultRealm();m.add_password(None,url,'admin',values['web_password'])
 opener=urllib.request.build_opener(urllib.request.ProxyHandler({}),urllib.request.HTTPDigestAuthHandler(m))
 with opener.open(url,timeout=3) as r:return json.load(r)
def healthy(previous=None):
 deadline=time.monotonic()+200
 while time.monotonic()<deadline:
  try:
   s=state()
   if s.get('firmware_elf_sha256')==expected and s.get('boot_healthy') and s.get('storage_verified') and s.get('clock_valid') and s.get('state')=='idle' and (previous is None or s['boot_id']!=previous):return s
  except OSError:pass
  time.sleep(.5)
 raise RuntimeError('Exact good image did not return healthy; inspect USB before another action')
before=healthy();assert not before['calibration_valid'] and before['position_pct'] is None and not before['moving']
capture_dir=hw/('rollback-serial-v'+version);capture_dir.mkdir(exist_ok=True)
with (capture_dir/'capture-summary.log').open('w',encoding='utf-8') as output:
 capture=subprocess.Popen([sys.executable,str(root/'tools/serial-capture.py'),'--device','blind-01','--port',a.port,'--seconds','420','--output-dir',str(capture_dir)],stdout=output,stderr=subprocess.STDOUT,creationflags=subprocess.CREATE_NO_WINDOW if os.name=='nt' else 0)
 try:
  time.sleep(1);assert capture.poll() is None
  status,_=run_ota(a.host,3232,values['ota_password'],probe,allow_plaintext_upload=True);assert status==0,'Probe upload failed'
  returned=healthy(before['boot_id']);assert returned['config_revision']==before['config_revision']
  log=(capture_dir/'serial-sanitized.log').read_text(encoding='utf-8')
  assert 'pending_verify=1 outputs_disabled=1' in log and 'Restarting without health confirmation' in log,'Probe boot was not observed'
  status,_=run_ota(a.host,3232,values['ota_password'],folder/'firmware.ota.bin',allow_plaintext_upload=True);assert status==0
  final=healthy(returned['boot_id']);assert final['config_revision']==before['config_revision']
 finally:
  capture.terminate();capture.wait(timeout=10)
report={'checked_at':datetime.now(timezone.utc).isoformat(),'firmware_version':version,'conditions':'USB only, no driver/motor/buttons',
 'probe_sha256':hashlib.sha256(data).hexdigest(),'checks':{'probe_was_pending_verify':True,'probe_did_not_confirm_health':True,'bootloader_returned_exact_good_image':True,'wifi_and_config_preserved':True,'probe_replaced_with_valid_image':True},
 'boot_ids':{'before':before['boot_id'],'after_rollback':returned['boot_id'],'after_valid_restore':final['boot_id']},
 'state':{k:final.get(k) for k in ['device_id','firmware_version','firmware_elf_sha256','boot_id','boot_healthy','storage_verified','clock_valid','state','moving','position_pct','config_revision']}}
(hw/('rollback-v'+version+'.json')).write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8');print(json.dumps(report))
