"""Package a scoped, verified network maintenance update; full acceptance gates remain unchanged."""
from pathlib import Path
from datetime import datetime,timezone
import hashlib,json,shutil,subprocess,sys,zipfile
root=Path(__file__).resolve().parents[1]
devices=['blind-01','blind-02','blind-03']
manifests={d:json.loads((root/'.build/artifacts'/d/'manifest.json').read_text()) for d in devices}
versions={m['firmware_version']for m in manifests.values()}
assert len(versions)==1
version=versions.pop();v=version.replace('.','_')
evidence=json.loads((root/'docs'/('MAINTENANCE_'+v+'_VERIFICATION.json')).read_text())
assert evidence['scope']=='network_socket_maintenance' and evidence['firmware_version']==version
required={'protocol_tests','core_scenarios','all_three_images','artifact_hashes','iram_output_guard','real_lan_guards','real_cloud_stop_ack','socket_capacity','ota_new_healthy_boot'}
assert required<=evidence['checks'].keys() and all(evidence['checks'][k] is True for k in required)
assert evidence['physical_motor_acceptance_complete'] is False
assert evidence['board']['firmware_elf_sha256']==manifests['blind-01']['artifacts']['firmware.elf']['sha256']
subprocess.run([sys.executable,str(root/'tools/verify-artifacts.py')],check=True)
name='TarON-Blinds-'+datetime.now(timezone.utc).strftime('%Y-%m-%d')+'-v'+version+'-maintenance'
folder=root/'release/private'/name
if folder.exists():raise SystemExit('Refusing to merge an existing package; choose a clean output directory')
folder.mkdir(parents=True)
for device,m in manifests.items():
 assert m['production_secrets'] and m['device']==device and m['target']=='esp32c3'
 target=folder/'devices'/device;target.mkdir(parents=True)
 for f in [*m['artifacts'],'manifest.json']:shutil.copyfile(root/'.build/artifacts'/device/f,target/f)
 shutil.copyfile(root/'private'/(device+'.yaml'),target/'secrets.yaml')
for name in ['LICENSE.md','requirements-install.txt']:shutil.copyfile(root/name,folder/name)
shutil.copyfile(root/'private/install-cards.txt',folder/'install-cards.txt')
shutil.copytree(root/'docs',folder/'docs')
(folder/'tools').mkdir();shutil.copyfile(root/'tools/device-tool.py',folder/'tools/device-tool.py')
source=folder/'source/home-monitor-blinds'
for part in ['firmware','src','test','tools','docs']:
 shutil.copytree(root/part,source/part,ignore=shutil.ignore_patterns('secrets.yaml','.esphome','__pycache__'))
for f in ['README.md','LICENSE.md','package.json','package-lock.json','requirements-install.txt','.gitignore']:
 shutil.copyfile(root/f,source/f)
(folder/'README.md').write_text("""# TarON Blinds — мережеве оновлення

Пакет приватний: персональні образи та картки містять ключі. Версія та фактичні перевірки — docs/MAINTENANCE_1_1_3_UA.md і відповідний VERIFICATION.json.

Підключена blind-01 вже оновлена до 1.1.3 через OTA. Для неї повторне factory-прошивання не потрібне. Образи blind-02/03 підготовлені, їхні фізичні плати цим випуском не прошивалися.

Для перевірки розпакованого пакета: `python tools/device-tool.py verify --device blind-01`. Усі три пристрої мають окремі каталоги й ключі. Для оновлення налаштованої плати: `python tools/device-tool.py ota --device blind-01 --host 192.168.0.99 --confirm-supervised`; перед цим встановити requirements-install.txt. Для першого USB-встановлення дотримуватися docs/INSTALLATION_UA.md; factory скидає NVS.

Перед монтажем від'єднати USB. Окремо виставити Mini360 на 3.3 В мультиметром. USB і зовнішні 12 В одночасно не підключати в авторській схемі. Монтаж без живлення. Після ввімкнення потрібна фізична опорна точка або повне калібрування. Деталі — docs/INSTALLATION_UA.md та авторська схема docs/reference/assembly-guide-original.pdf.

Випуск перевіряє мережевий резерв і працездатність USB-плати, а не завершене приймання моторного стенду. Історичні звіти 1.1.2 не є повторними тестами 1.1.3. Окремі попередні WSS-тайм-аути не оголошені остаточно усуненими.
""",encoding='utf-8')
files={p.relative_to(folder).as_posix():{'bytes':p.stat().st_size,'sha256':hashlib.sha256(p.read_bytes()).hexdigest()}for p in sorted(folder.rglob('*'))if p.is_file()}
server_secret=json.loads((root/'private/bot-secret.json').read_text())['BLINDS_API_TOKEN'].encode()
assert not any(server_secret in (folder/f).read_bytes()for f in files),'Server credential in package'
(folder/'package-manifest.json').write_text(json.dumps({'version':version,'scope':'network_socket_maintenance','physical_motor_acceptance_complete':False,'private_credentials_included':True,'files':files},indent=2))
archive=folder.parent/(folder.name+'.zip')
with zipfile.ZipFile(archive,'w',zipfile.ZIP_DEFLATED,compresslevel=6)as z:
 for f in sorted(folder.rglob('*')):
  if f.is_file():z.write(f,Path(folder.name)/f.relative_to(folder))
with zipfile.ZipFile(archive)as z:assert z.testzip()is None
sha=hashlib.sha256(archive.read_bytes()).hexdigest();Path(str(archive)+'.sha256').write_text(sha+'  '+archive.name+'\n')
print(json.dumps({'directory':str(folder),'archive':str(archive),'sha256':sha,'files':len(files)+1,'bytes':archive.stat().st_size}))
