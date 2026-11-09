"""Assemble the private, verified three-device installation package."""
from pathlib import Path
import getpass
import hashlib
import json
import os
import shutil
import subprocess
import zipfile
from datetime import datetime,timezone

root = Path(__file__).resolve().parents[1]
workspace = root.parent
private = root / 'release' / 'private'
private.mkdir(parents=True, exist_ok=True)
if os.name == 'nt':
    account = os.environ.get('USERDOMAIN', '') + '\\' + getpass.getuser()
    subprocess.run(['icacls', str(private), '/inheritance:r', '/grant:r', account+':(OI)(CI)F',
                    '*S-1-5-18:(OI)(CI)F', '*S-1-5-32-544:(OI)(CI)F'],
                   check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
devices=['blind-01','blind-02','blind-03']
versions={json.loads((root/'.build/artifacts'/device/'manifest.json').read_text(encoding='utf-8'))['firmware_version'] for device in devices}
if len(versions)!=1:raise SystemExit('Devices have different firmware versions; rebuild all three first')
release_version=versions.pop();release_date=datetime.now(timezone.utc).strftime('%Y-%m-%d')
for required in ['HARDWARE_VALIDATION_UA.md','hardware-commissioning.json','OUTPUT_ISR_VERIFICATION.json','ARTIFACT_VERIFICATION.json']:
    if not (root/'docs'/required).is_file():raise SystemExit('Missing current validation document: '+required)
hardware_report=json.loads((root/'docs/hardware-commissioning.json').read_text(encoding='utf-8'))
if hardware_report.get('firmware_version')!=release_version:raise SystemExit('Hardware report is for a different firmware version')
integration=hardware_report.get('integration',{})
if integration.get('checks',{}).get('cache_routes_and_owner_scope') is not True or integration.get('checks',{}).get('real_blind_matches_release') is not True:
    raise SystemExit('Current integration and cache authorization checks are required')
if integration.get('blind',{}).get('firmware_elf_sha256')!=json.loads((root/'.build/artifacts/blind-01/manifest.json').read_text(encoding='utf-8'))['artifacts']['firmware.elf']['sha256']:
    raise SystemExit('Integration evidence does not match the current board image')
for acceptance in ['schedule_cache','cache_local_permission']:
    evidence=hardware_report.get(acceptance,{})
    if not evidence.get('checks') or not all(value is True for value in evidence['checks'].values()):
        raise SystemExit('Missing real cache acceptance: '+acceptance)
    if evidence.get('firmware_elf_sha256')!=hardware_report.get('cloud',{}).get('state',{}).get('firmware_elf_sha256'):
        raise SystemExit('Cache acceptance does not match current board image: '+acceptance)
cache=hardware_report['schedule_cache']
required_cache={'real_wss_plan_persisted','plan_survives_reboot','safety_guard_skipped_run_without_motion','attempt_ledger_survives_reboot','no_repeat_after_reboot_and_resync','no_duplicate_cloud_command','user_policy_restored_and_device_confirmed'}
if cache.get('status')!='passed' or cache.get('phase')!='complete' or cache.get('maintenance_session_revoked') is not True or not required_cache<=cache['checks'].keys():
    raise SystemExit('Refusing an interrupted or incomplete cache test suite')
if not hardware_report.get('cloud',{}).get('checks',{}).get('real_wss_stop_ack'):raise SystemExit('Real board WSS STOP acceptance is required')
if hardware_report.get('cloud',{}).get('state',{}).get('output_guard_dispatch')!='iram_isr':raise SystemExit('IRAM output guard has not been confirmed on the real board')
ota_report=hardware_report.get('ota_recovery',{})
rollback_report=hardware_report.get('rollback',{})
if not rollback_report.get('checks') or not all(value is True for value in rollback_report['checks'].values()):
    raise SystemExit('Real controlled bad-boot rollback acceptance is required')
if rollback_report.get('state',{}).get('firmware_elf_sha256')!=hardware_report.get('cloud',{}).get('state',{}).get('firmware_elf_sha256'):
    raise SystemExit('Rollback evidence does not match the final board image')
for check in ['invalid_auth_rejected_without_reboot_or_motor_change','corrupt_image_rejected_by_device',
              'automatic_reboot_same_good_image','network_and_storage_recovered',
              'valid_image_restored_to_inactive_slot','restored_ota_new_healthy_boot']:
    if ota_report.get('checks',{}).get(check) is not True:
        raise SystemExit('Real board OTA recovery acceptance is missing: '+check)
if ota_report.get('state',{}).get('firmware_elf_sha256')!=json.loads((root/'.build/artifacts/blind-01/manifest.json').read_text(encoding='utf-8'))['artifacts']['firmware.elf']['sha256']:
    raise SystemExit('OTA recovery report does not match the current blind-01 image')
isr_report=json.loads((root/'docs/OUTPUT_ISR_VERIFICATION.json').read_text(encoding='utf-8'))
for device in devices:
    manifest=json.loads((root/'.build/artifacts'/device/'manifest.json').read_text(encoding='utf-8'))
    if hardware_report.get('artifacts',{}).get(device,{}).get('elf_sha256')!=manifest['artifacts']['firmware.elf']['sha256']:
        raise SystemExit('Hardware report artifact identity is stale for '+device)
    checked=next((item for item in isr_report.get('devices',[]) if item['device']==device),{})
    if checked.get('elf_sha256')!=manifest['artifacts']['firmware.elf']['sha256'] or not checked.get('iram_rom_calls_only'):
        raise SystemExit('Current ISR ELF validation is missing for '+device)
out = private / ('TarON-Blinds-'+release_date+'-v'+release_version)
out.mkdir(exist_ok=True)
source_hashes = set()
for device in devices:
    artifacts = root / '.build' / 'artifacts' / device
    manifest = json.loads((artifacts/'manifest.json').read_text(encoding='utf-8'))
    if manifest['device'] != device or manifest['target'] != 'esp32c3' or not manifest['production_secrets']:
        raise SystemExit('Refusing mismatched or validation images')
    source_hashes.add(manifest['source_sha256'])
    for relative, expected in manifest['source_files'].items():
        data = (root / relative).read_bytes()
        if hashlib.sha256(data).hexdigest() != expected:
            raise SystemExit('Firmware sources changed after compile: ' + relative)
    target = out / 'devices' / device
    target.mkdir(parents=True, exist_ok=True)
    for name, expected in manifest['artifacts'].items():
        data = (artifacts/name).read_bytes()
        if len(data) != expected['bytes'] or hashlib.sha256(data).hexdigest() != expected['sha256']:
            raise SystemExit('Artifact integrity failed: ' + device + '/' + name)
        shutil.copyfile(artifacts/name, target/name)
    shutil.copyfile(artifacts/'manifest.json', target/'manifest.json')
    shutil.copyfile(root/'private'/(device+'.yaml'), target/'secrets.yaml')
if len(source_hashes) != 1:
    raise SystemExit('Devices were built from different source trees')
for name in ['LICENSE.md', 'requirements-install.txt']:
    shutil.copyfile(root/name, out/name)
(out/'README.md').write_text('''# TarON · установлення трьох ролет

Відкрийте **docs/INSTALLATION_UA.md** — схема, USB, Wi-Fi, калібрування, Telegram, розклади, OTA та recovery.

Пакет приватний: install-cards.txt і devices/<id>/secrets.yaml містять ключі; образи теж персональні.

1. Від'єднати зовнішні 12 В перед USB. Позначити плату як blind-01/02/03.
2. Установити Python dependencies: `python -m pip install -r requirements-install.txt`.
3. Перевірити образ: `python tools/device-tool.py verify --device blind-01`.
4. Знайти порт: `python tools/device-tool.py list`.
5. Прошивання описане в інструкції; явні прапорці USB-only та factory reset обов'язкові.
6. Від'єднати USB перед поверненням 12 В, перевірити Mini360 3.3 В, налаштувати Wi-Fi і фізично відкалібрувати.

Дашборд: https://home-monitor-dashboard.mykola-taran-88.workers.dev — вкладка «Ролети», вхід власника. У наявному Telegram-боті — /blinds.

Для кожної ролети: firmware.factory.bin (USB, 0x0), firmware.ota.bin (оновлення), firmware.elf, partitions.bin, manifest/SHA-256 і персональні secrets.yaml. Підміняти файли між пристроями не слід.

Оригінальне Word-ТЗ, погоджена зміна WSS, повні API-контракти, програмні докази й усі 42 пункти приймання — у docs/. Джерела прошивки, тести й інструменти — у source/home-monitor-blinds/. Хмарні модулі знаходяться в окремих робочих репозиторіях home-monitor-api, home-monitor-bot і home-monitor-dashboard. Після розпакування перевіряються також SHA-256 інвентарю package-manifest.json.

Фактичне приймання першої USB-плати, мережі, Cloudflare та OTA описане в docs/HARDWARE_VALIDATION_UA.md. Вимірювання GPIO/STOP, монтаж, калібрування, точність, 20 циклів, 24 години та блок 12 В / 1 А потребують стенду. Не підключати одночасно USB й зовнішнє живлення в авторській схемі.
''', encoding='utf-8')
shutil.copyfile(root/'private/install-cards.txt', out/'install-cards.txt')
shutil.copytree(root/'docs', out/'docs', dirs_exist_ok=True)
(out/'tools').mkdir(exist_ok=True)
shutil.copyfile(root/'tools/device-tool.py', out/'tools/device-tool.py')
for part in ['firmware','src','test','tools','docs']:
    shutil.copytree(root/part, out/'source/home-monitor-blinds'/part, dirs_exist_ok=True,
                   ignore=shutil.ignore_patterns('secrets.yaml','.esphome','__pycache__'))
for name in ['README.md','LICENSE.md','package.json','package-lock.json','requirements-install.txt','.gitignore']:
    shutil.copyfile(root/name,out/'source/home-monitor-blinds'/name)
spec = workspace/'output/documents/TarON_Roller_Blinds_Firmware_Technical_Spec_UA.docx'
if spec.is_file():
    if hashlib.sha256(spec.read_bytes()).hexdigest() != '28443505a861847a98b43f591170c9c2a6d177583f32d42cb1918844f03fd8d5':
        raise SystemExit('Original specification changed; review before packaging')
    shutil.copyfile(spec,out/'docs'/spec.name)
report = root/'private/deployment-smoke.json'
if not report.is_file():
    raise SystemExit('Production smoke report is required')
shutil.copyfile(report, out/'docs/production-smoke.json')
shutil.copyfile(root/'private/deployment-report.json',out/'docs/deployment-report.json')
inventory = {p.relative_to(out).as_posix(): {'bytes':p.stat().st_size,'sha256':hashlib.sha256(p.read_bytes()).hexdigest()}
             for p in sorted(out.rglob('*')) if p.is_file() and p.name != 'package-manifest.json'}
prohibited = ['bot-secret.json','source.multipart','settings.json','DB-before-blinds','cloudflare-before-blinds']
if any(any(value in name for value in prohibited) for name in inventory):
    raise SystemExit('Server-only material was found in release inventory')
server_secret=json.loads((root/'private/bot-secret.json').read_text(encoding='utf-8'))['BLINDS_API_TOKEN'].encode()
if any(server_secret in (out/name).read_bytes() for name in inventory):
    raise SystemExit('Server-only bot credential found in release files')
(out/'package-manifest.json').write_text(json.dumps({'version':release_version,'release_date':release_date,
    'firmware_source_sha256':source_hashes.pop(),'private_credentials_included':True,'files':inventory},indent=2),encoding='utf-8')
zip_path = private / (out.name + '.zip')
with zipfile.ZipFile(zip_path, 'w', compression=zipfile.ZIP_DEFLATED, compresslevel=6) as archive:
    for path in sorted(out.rglob('*')):
        if path.is_file(): archive.write(path,Path(out.name)/path.relative_to(out))
with zipfile.ZipFile(zip_path) as archive:
    if archive.testzip() is not None: raise SystemExit('ZIP verification failed')
digest = hashlib.sha256(zip_path.read_bytes()).hexdigest()
(private/(zip_path.name+'.sha256')).write_text(digest+'  '+zip_path.name+'\n',encoding='utf-8')
print(json.dumps({'directory':str(out),'zip':str(zip_path),'bytes':zip_path.stat().st_size,'sha256':digest,'files':len(inventory)+1}))
