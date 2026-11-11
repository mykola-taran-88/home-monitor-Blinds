"""Reproducible full ESP32-C3 compile, isolated from production secrets."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import getpass
from datetime import datetime, timezone
from importlib.metadata import version

root = Path(__file__).resolve().parents[1]
subprocess.run(['node',str(root/'tools'/'embed-ui.mjs')],check=True)
parser = argparse.ArgumentParser()
parser.add_argument('--device', choices=['blind-01','blind-02','blind-03'], default='blind-01')
parser.add_argument('--secrets-dir', type=Path)
args = parser.parse_args()
dest = Path(os.environ.get('TARON_BUILD_ROOT', str(root / '.build' / 'target'))) / 'firmware'
dest.parent.mkdir(parents=True,exist_ok=True)
if args.secrets_dir and os.name=='nt':
    account=os.environ.get('USERDOMAIN','')+'\\'+getpass.getuser()
    subprocess.run(['icacls',str(dest.parent),'/inheritance:r','/grant:r',account+':(OI)(CI)F',
                    '*S-1-5-18:(OI)(CI)F','*S-1-5-32-544:(OI)(CI)F'],
                   check=True,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
shutil.copytree(root / 'firmware', dest, dirs_exist_ok=True,
                ignore=shutil.ignore_patterns('secrets.yaml','.esphome','__pycache__'))
def source_inventory(directory):
    return {'firmware/'+path.relative_to(directory).as_posix():hashlib.sha256(path.read_bytes()).hexdigest()
            for path in sorted(directory.rglob('*')) if path.is_file()
            and not any(part in ('.esphome','__pycache__') for part in path.parts) and path.name not in ('secrets.yaml','.gitignore')}
sources=source_inventory(root / 'firmware')
if source_inventory(dest) != sources:
    raise SystemExit('Build staging contains stale or mismatched source files; clean staging source files before compiling. Preserve .esphome build caches.')
source_hash=hashlib.sha256(json.dumps(sources,sort_keys=True,separators=(',',':')).encode()).hexdigest()
secret_file = dest / 'devices' / 'secrets.yaml'
if args.secrets_dir:
    supplied = args.secrets_dir / (args.device + '.yaml')
    if not supplied.is_file(): raise SystemExit('Missing per-device secrets file')
    shutil.copyfile(supplied, secret_file)
else:
    secret_file.write_text('wifi_ssid: TarON-VALIDATION-ONLY\nwifi_password: validation-only-never-flash\n'
                          'ota_password: validation-only-never-flash\n'
                          'setup_password: validation-only-setup\nweb_password: validation-only-local\n'
                          'mqtt_host: localhost\nmqtt_username: validation\nmqtt_password: validation-only-mqtt\n'
                          'cloud_url: wss://validation.invalid/api/v1/blind-devices/connect\n'
                          'device_token: validation-only-never-flash\n', encoding='utf-8')
log_dir = root / '.build' / 'logs'
log_dir.mkdir(parents=True, exist_ok=True)
log_file = log_dir / (args.device + '-build.log')
env = dict(os.environ, PYTHONIOENCODING='utf-8', PYTHONUTF8='1', ESPHOME_IDF_DEFAULT_TARGETS='esp32c3')
try:
    with log_file.open('w',encoding='utf-8') as log:
        result = subprocess.run([sys.executable,'-m','esphome','compile',str(dest/'devices'/(args.device+'.yaml'))],
                                stdout=log,stderr=subprocess.STDOUT,env=env)
    if result.returncode:
        print('Build failed. Sanitized tail:')
        lines=log_file.read_text(encoding='utf-8',errors='replace').splitlines()
        for line in lines[-45:]:
            if any(key in line.lower() for key in ['password','ssid:','username:','encryption:','device_token','bearer','api_key']): continue
            print(line)
        raise SystemExit(result.returncode)
    if source_inventory(root/'firmware') != sources:
        raise SystemExit('Source files changed during compilation. Rebuild before publishing artifacts.')
    project = dest/'devices'/'.esphome'/'build'/('taron-'+args.device)
    build = project/'build'
    if not build.exists(): build = project/'.pioenvs'/('taron-'+args.device)
    out = root/'.build'/'artifacts'/args.device
    out.mkdir(parents=True,exist_ok=True)
    artifacts={}
    files={'firmware.bin':'firmware.bin','firmware.factory.bin':'firmware.factory.bin',
           'firmware.ota.bin':'firmware.ota.bin','firmware.elf':'firmware.elf','partitions.bin':'partition_table/partition-table.bin'}
    for filename, relative in files.items():
        source=build/relative
        if filename=='firmware.bin' and not source.exists(): source=build/('taron-'+args.device+'.bin')
        if source.exists():
            shutil.copyfile(source,out/filename)
            artifacts[filename]={'bytes':source.stat().st_size,'sha256':hashlib.sha256(source.read_bytes()).hexdigest()}
    if 'firmware.bin' not in artifacts: raise SystemExit('Compile returned no application image')
    manifest={'device':args.device,'built_at':datetime.now(timezone.utc).isoformat(),'firmware_version':'1.1.4','esphome':version('esphome'),
              'esp_idf':'5.5.6','esp_websocket_client':'1.6.1','target':'esp32c3','flash_size_bytes':4194304,
              'factory_address':'0x0','source_sha256':source_hash,'source_files':sources,
              'production_secrets':bool(args.secrets_dir),'artifacts':artifacts}
    (out/'manifest.json').write_text(json.dumps(manifest,indent=2),encoding='utf-8')
    print(json.dumps(manifest))
finally:
    secret_file.unlink(missing_ok=True)
