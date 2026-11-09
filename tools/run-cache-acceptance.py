"""Coordinate the real cache test, USB-only reboots and rollback without manual polling."""
import argparse,json,os,subprocess,sys,time
from pathlib import Path
from datetime import datetime,timezone
p=argparse.ArgumentParser(description=__doc__)
p.add_argument('--host',required=True);p.add_argument('--port',required=True)
p.add_argument('--confirm-usb-only-no-motor',action='store_true')
a=p.parse_args();assert a.confirm_usb_only_no_motor
root=Path(__file__).resolve().parents[1];workspace=root.parent
hw=root/'private/hardware/blind-01-7ce8b1d1787c';logs=root/'.build/logs'
m=json.loads((root/'.build/artifacts/blind-01/manifest.json').read_text());version=m['firmware_version'];sha=m['artifacts']['firmware.elf']['sha256']
report=hw/('cache-acceptance-v'+version+'.json');bundle=hw/('ota-v'+version)
assert (bundle/'devices/blind-01/manifest.json').is_file()
if report.exists():
 old=json.loads(report.read_text());assert old['status']!='running','An acceptance run already owns this report'
 archive=hw/(report.stem+'-previous-'+datetime.now(timezone.utc).strftime('%Y%m%dT%H%M%SZ')+'.json')
 report.rename(archive)
def run(tool,args,log,timeout=600):
 with (logs/log).open('w',encoding='utf-8') as stream:
  result=subprocess.run([sys.executable,str(root/'tools'/tool),*args],cwd=workspace,stdout=stream,stderr=subprocess.STDOUT,timeout=timeout)
 assert result.returncode==0,tool+' failed; inspect '+log
def permission(action,enabled,log):
 run('cache-local-permission.py',[action,'--enabled',str(enabled),'--host',a.host],log)
 return json.loads((logs/log).read_text().strip().splitlines()[-1])
env=dict(os.environ,NODE_OPTIONS='--use-system-ca',PYTHONIOENCODING='utf-8')
with (logs/'cache-final-live-acceptance.log').open('w',encoding='utf-8') as log:
 child=subprocess.Popen(['node',str(root/'tools/test-cache-live.mjs'),'--confirm-usb-only-no-motor','--output',str(report)],cwd=workspace,env=env,stdout=log,stderr=subprocess.STDOUT)
 first=False;second=False;deadline=time.monotonic()+1500
 try:
  while child.poll() is None:
   assert time.monotonic()<deadline,'Acceptance exceeded 25 minutes'
   try:r=json.loads(report.read_text())
   except (OSError,json.JSONDecodeError):time.sleep(.5);continue
   if r['phase']=='awaiting_reboot_after_sync' and not first:
    first=True;print('Cache persisted; verifying local opt-out and first supervised reboot.',flush=True)
    permission('check',1,'cache-final-local-initial.log')
    before=permission('set',0,'cache-final-local-before.log')
    run('device-tool.py',['ota','--bundle',str(bundle),'--device','blind-01','--host',a.host,'--confirm-supervised'],'cache-persistence-first-reboot.log')
    after=permission('check',0,'cache-final-local-after.log');restored=permission('set',1,'cache-final-local-restored.log')
    assert before['boot_id']!=after['boot_id'] and after['boot_id']==restored['boot_id']
    assert all(s['firmware_elf_sha256']==sha and not s['moving'] for s in [before,after,restored])
    local={'firmware_version':version,'firmware_elf_sha256':sha,'checks':{'local_opt_out_written':True,'opt_out_survives_real_ota_reboot':True,'permission_restored_and_confirmed':True,'no_motion_during_permission_changes':True},'before':before,'after_reboot':after,'restored':restored}
    (hw/('cache-local-permission-v'+version+'.json')).write_text(json.dumps(local,indent=2),encoding='utf-8')
    print('Local opt-out survived reboot and was restored; waiting for actual scheduled event.',flush=True)
   if r['phase']=='awaiting_reboot_after_attempt' and not second:
    second=True;print('Scheduled event observed; verifying durable attempt through controlled rollback.',flush=True)
    run('test-rollback.py',['--host',a.host,'--hardware-dir',str(hw),'--port',a.port,'--confirm-usb-only-no-motor'],'cache-final-rollback.log')
   time.sleep(.5)
  assert child.returncode==0,'Live acceptance failed; inspect cache-final-live-acceptance.log'
  final=json.loads(report.read_text());assert final['status']=='passed' and first and second
  assert final['firmware_elf_sha256']==sha and all(final['checks'].values())
  print(json.dumps({'version':version,'checks':final['checks'],'status':'passed'}),flush=True)
 except Exception:
  # Let the Node runner restore its temporary rule/policy and revoke its session.
  # Do not kill it mid-cleanup; its own bounded waits terminate the run.
  print('Acceptance interrupted; child cleanup remains bounded and must be observed.',flush=True)
  raise
