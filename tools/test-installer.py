"""Exercise installer rejection paths without opening any hardware port."""
import argparse,copy,hashlib,json,shutil,subprocess,sys,tempfile
from datetime import datetime,timezone
from pathlib import Path

p=argparse.ArgumentParser(description=__doc__)
p.add_argument('--device',required=True,choices=['blind-01','blind-02','blind-03'])
p.add_argument('--hardware-dir',required=True,type=Path)
a=p.parse_args();root=Path(__file__).resolve().parents[1];hw=a.hardware_dir.resolve()
if not hw.is_relative_to((root/'private').resolve()):p.error('Use a private workspace directory')
hw.mkdir(parents=True,exist_ok=True)
source=root/'.build/artifacts'/a.device
manifest=json.loads((source/'manifest.json').read_text(encoding='utf-8'))
checks={}
with tempfile.TemporaryDirectory(prefix='installer-test-',dir=hw) as directory:
    bundle=Path(directory);target=bundle/'devices'/a.device;target.mkdir(parents=True)
    for name in manifest['artifacts']:shutil.copyfile(source/name,target/name)
    def run(value):
        (target/'manifest.json').write_text(json.dumps(value),encoding='utf-8')
        return subprocess.run([sys.executable,str(root/'tools/device-tool.py'),'verify',
            '--bundle',str(bundle),'--device',a.device],capture_output=True,text=True)
    assert run(manifest).returncode==0
    checks['valid_package']=True
    path=target/'firmware.ota.bin';bad=bytearray(path.read_bytes());bad[0x10000]^=1;path.write_bytes(bad)
    rejected=run(manifest);assert rejected.returncode!=0 and 'checksum mismatch' in rejected.stderr
    checks['corruption_rejected_before_hardware']=True
    shutil.copyfile(source/path.name,path)
    path=target/'firmware.factory.bin';bad=bytearray(path.read_bytes());bad[12:14]=(9).to_bytes(2,'little');path.write_bytes(bad)
    changed=copy.deepcopy(manifest);changed['artifacts'][path.name]['sha256']=hashlib.sha256(bad).hexdigest()
    rejected=run(changed);assert rejected.returncode!=0 and 'not an ESP32-C3 image' in rejected.stderr
    checks['foreign_chip_rejected_with_matching_checksum']=True
    shutil.copyfile(source/path.name,path)
    changed=copy.deepcopy(manifest);changed['device']='blind-02' if a.device!='blind-02' else 'blind-03'
    rejected=run(changed);assert rejected.returncode!=0 and 'mismatched' in rejected.stderr
    checks['wrong_device_manifest_rejected']=True
report={'checked_at':datetime.now(timezone.utc).isoformat(),'device':a.device,
    'firmware_version':manifest['firmware_version'],
    'firmware_elf_sha256':manifest['artifacts']['firmware.elf']['sha256'],
    'checks':checks,'hardware_touched':False,'bad_images_uploaded':0}
(hw/('installer-check-v'+manifest['firmware_version']+'.json')).write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
print(json.dumps(report))
