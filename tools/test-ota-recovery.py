"""USB-only acceptance: invalid auth, corrupt-image recovery, then restore a valid OTA slot."""
import argparse,hashlib,ipaddress,json,socket,time,urllib.error,urllib.request
from datetime import datetime,timezone
from pathlib import Path
from esphome.espota2 import run_ota
p=argparse.ArgumentParser(description=__doc__)
p.add_argument('--device',required=True,choices=['blind-01','blind-02','blind-03'])
p.add_argument('--host',required=True)
p.add_argument('--hardware-dir',required=True,type=Path)
p.add_argument('--confirm-usb-only-no-motor',action='store_true')
a=p.parse_args()
if not a.confirm_usb_only_no_motor:p.error('This test requires a USB-only board with no driver/motor/buttons')
root=Path(__file__).resolve().parents[1];hw=a.hardware_dir.resolve()
if not hw.is_relative_to((root/'private').resolve()):p.error('Use a private hardware directory')
addresses={item[4][0] for item in socket.getaddrinfo(a.host,3232,type=socket.SOCK_STREAM)}
if not addresses or any(not ipaddress.ip_address(addr).is_private or ipaddress.ip_address(addr).is_loopback for addr in addresses):p.error('A trusted LAN address is required')
manifest=json.loads((root/'.build/artifacts'/a.device/'manifest.json').read_text(encoding='utf-8'))
version=manifest['firmware_version'];expected=manifest['artifacts']['firmware.elf']['sha256']
image=root/'.build/artifacts'/a.device/'firmware.ota.bin'
assert hashlib.sha256(image.read_bytes()).hexdigest()==manifest['artifacts']['firmware.ota.bin']['sha256']
values={}
for line in (root/'private'/(a.device+'.yaml')).read_text(encoding='utf-8').splitlines():
    if ':' in line:
        key,value=line.split(':',1);values[key]=json.loads(value)
url='http://'+a.host+'/taron/state'
passwords=urllib.request.HTTPPasswordMgrWithDefaultRealm();passwords.add_password(None,url,'admin',values['web_password'])
digest=urllib.request.HTTPDigestAuthHandler(passwords)
opener=urllib.request.build_opener(urllib.request.ProxyHandler({}),digest)
def state():
    digest.reset_retry_count()
    with opener.open(url,timeout=3) as response:return json.load(response)
def healthy(previous_boot=None,timeout=160):
    deadline=time.monotonic()+timeout
    while time.monotonic()<deadline:
        try:
            current=state()
            if (current.get('device_id')==a.device and current.get('firmware_elf_sha256')==expected
                and current.get('boot_healthy') and current.get('storage_verified') and current.get('clock_valid')
                and not current.get('moving') and current.get('state')=='idle'
                and (previous_boot is None or current.get('boot_id')!=previous_boot)):
                return current
        except (OSError,urllib.error.URLError,ValueError):pass
        time.sleep(.5)
    raise RuntimeError('The exact healthy image did not recover; inspect USB before continuing')
before=healthy()
assert before.get('calibration_valid') is False and before.get('position_pct') is None
assert before.get('output_guard_dispatch')=='iram_isr'
wrong_status,_=run_ota(a.host,3232,'intentionally-invalid-authentication',image,allow_plaintext_upload=True)
assert wrong_status!=0
time.sleep(2);after_auth=healthy()
assert after_auth['boot_id']==before['boot_id'],'Unauthenticated OTA caused a reboot'
assert after_auth['last_result']==before['last_result'],'Unauthenticated OTA changed motor state'
hw.mkdir(parents=True,exist_ok=True)
bad=bytearray(image.read_bytes());bad[0x10000]^=1
bad_path=hw/'corrupted-for-validation-only.bin';bad_path.write_bytes(bad)
started=time.monotonic();bad_status,_=run_ota(a.host,3232,values['ota_password'],bad_path,allow_plaintext_upload=True)
assert bad_status!=0,'Corrupt image unexpectedly accepted; recover through USB'
recovered=healthy(previous_boot=before['boot_id'])
assert recovered['config_revision']==before['config_revision']
recovery_seconds=round(time.monotonic()-started,2)
# Replace the rejected inactive image, leaving both OTA slots with valid code.
good_status,_=run_ota(a.host,3232,values['ota_password'],image,allow_plaintext_upload=True)
assert good_status==0,'Restoring the valid OTA slot failed; inspect USB'
final=healthy(previous_boot=recovered['boot_id'])
assert final['config_revision']==before['config_revision']
fields=['device_id','boot_id','firmware_version','firmware_elf_sha256','boot_healthy','storage_verified','clock_valid',
        'state','moving','position_pct','position_quality','config_revision','uptime_ms',
        'output_guard_dispatch','output_guard_heartbeat_limit_ms','output_guard_max_gap_ms','output_guard_max_work_us']
report={'checked_at':datetime.now(timezone.utc).isoformat(),'firmware_version':version,'device':a.device,
        'conditions':'USB only, no driver/motor/buttons','checks':{
        'invalid_auth_rejected_without_reboot_or_motor_change':True,'corrupt_image_rejected_by_device':True,
        'automatic_reboot_same_good_image':True,'network_and_storage_recovered':True,
        'valid_image_restored_to_inactive_slot':True,'restored_ota_new_healthy_boot':True},
        'bad_image_sha256':hashlib.sha256(bad).hexdigest(),'ota_statuses':{'invalid_auth':wrong_status,'corrupt':bad_status,'restore':good_status},
        'boot_ids':{'before':before['boot_id'],'after_rejected_image':recovered['boot_id'],'after_valid_restore':final['boot_id']},
        'corrupt_upload_to_healthy_recovery_s':recovery_seconds,'state':{key:final.get(key) for key in fields},
        'physical_output_latency_measured':False}
(hw/('ota-recovery-v'+version+'.json')).write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
bad_path.unlink();print(json.dumps(report))
