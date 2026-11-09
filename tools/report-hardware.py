"""Publish a sanitized commissioning report only from completed real acceptance evidence."""
import hashlib,json
from pathlib import Path
from datetime import datetime,timezone
root=Path(__file__).resolve().parents[1];hw=root/'private/hardware/blind-01-7ce8b1d1787c'
def read(path):return json.loads(path.read_text(encoding='utf-8'))
manifests={d:read(root/'.build/artifacts'/d/'manifest.json') for d in ['blind-01','blind-02','blind-03']}
versions={m['firmware_version'] for m in manifests.values()};assert len(versions)==1
version=versions.pop();expected=manifests['blind-01']['artifacts']['firmware.elf']['sha256']
reports={}
for name,prefix in [('password','common-password'),('lan','lan-check'),('cloud','cloud-check'),('ota_recovery','ota-recovery'),('rollback','rollback'),('installer','installer-check'),('schedule_cache','cache-acceptance'),('cache_local_permission','cache-local-permission')]:
 r=read(hw/(prefix+'-v'+version+'.json'));assert r['checks'] and all(v is True for v in r['checks'].values()),name
 identity=r.get('state',{}).get('firmware_elf_sha256',r.get('firmware_elf_sha256'));assert identity==expected,name
 reports[name]=r
required_cache_checks={'real_wss_plan_persisted','plan_survives_reboot','safety_guard_skipped_run_without_motion','attempt_ledger_survives_reboot','no_repeat_after_reboot_and_resync','no_duplicate_cloud_command','user_policy_restored_and_device_confirmed'}
cache=reports['schedule_cache']
assert cache.get('status')=='passed' and cache.get('phase')=='complete' and cache.get('maintenance_session_revoked') is True,'Cache suite did not finish cleanly'
assert required_cache_checks<=cache['checks'].keys(),'Incomplete cache acceptance evidence'
passwords=[];tokens=[];ota=[]
for d in manifests:
 values={k:json.loads(v) for k,v in (s.split(':',1) for s in (root/'private'/(d+'.yaml')).read_text().splitlines() if ':' in s)}
 assert values['web_password'].encode() in (root/'.build/artifacts'/d/'firmware.elf').read_bytes()
 passwords.append(values['web_password']);tokens.append(values['device_token']);ota.append(values['ota_password'])
assert len(set(passwords))==1 and len(set(tokens))==len(set(ota))==3
integration=read(root/'private/integration-release.json');assert all(integration['checks'].values())
assert integration['checks'].get('cache_routes_and_owner_scope') is True,'Integration report predates cache authorization checks'
assert integration['checks'].get('real_blind_matches_release') is True,'Integration report lacks release identity verification'
assert integration['blind']['firmware_elf_sha256']==expected,'Integration report is for a different firmware build'
assert integration['blind']['firmware']==version,'Integration report is for a different firmware version'
soak=read(hw/('soak-v'+version+'-final')/'soak.json')
assert soak['planned_hours']==8,'Final soak must retain its full eight-hour observation target'
assert soak['firmware_version']==version and soak['firmware_elf_sha256']==expected,'Soak observes a different image'
summary={'checked_at':datetime.now(timezone.utc).isoformat(),'firmware_version':version,
 'conditions':'One real ESP32-C3 SuperMini, COM12, USB only; no driver, motor, buttons or external 12 V',
 'same_local_web_password_in_all_three_images':True,'unique_device_and_ota_credentials':True,
 'source_sha256':manifests['blind-01']['source_sha256'],
 'artifacts':{d:{'elf_sha256':m['artifacts']['firmware.elf']['sha256'],'app_bytes':m['artifacts']['firmware.ota.bin']['bytes']} for d,m in manifests.items()},
 'software_tests':{'core_scenarios':720,'protocol':10,'api':59,'bot':27,'dashboard':11,'openapi_operations':38},
 'integration':integration,'soak_at_report_time':soak,
 'physical_pending':['GPIO/reset/STOP oscilloscope timing','driver and motor wiring/directions/buttons','Mini360 measured 3.3 V and 12 V/1 A current capability','NVS controlled power cuts and brownout','calibration and actual position error','20 real cycles per blind','24-hour installed motor system run','physical boards blind-02 and blind-03','forced WAN loss during calibrated cached motor movement'],
 'limits':['LAN read retries in this acceptance: '+str(reports['lan']['read_retries'])+'; historical timeout logs retained and long-term LAN stability remains unresolved',
 'Cloud STOP roundtrip is an application observation, not a physical GPIO latency',
 'ISR counters in each state describe that boot, not all earlier flash/update periods',
 'USB soak status: '+soak['status']+'; only a completed run with sufficient coverage is an eight-hour pass; historical LAN failures remain documented',
 'Google TTS key is not configured; browser speech fallback remains available']}
summary.update(reports)
incident=hw/'wifi-resume-2026-11-09.json'
if incident.exists():summary['network_stability_incident']=read(incident)
for previous in sorted(hw.glob('cache-acceptance-v'+version+'-previous-*.json')):
 old=read(previous)
 if old.get('firmware_elf_sha256')==expected and old.get('checks',{}).get('retained_server_manual_pause_respected') is True:
  summary['manual_pause_component_evidence']={'source':previous.name,'suite_status':old['status'],'check_passed':True,'explanation':'Manual-priority component passed in the earlier suite; that suite later timed out waiting for a second supervised reboot.'}
  break
(root/'docs/hardware-commissioning.json').write_text(json.dumps(summary,indent=2)+'\n',encoding='utf-8')
state=reports['cloud']['state'];roundtrip=reports['cloud']['command']['observed_roundtrip_ms']
lines=[f'# Фактичне приймання USB-контролера · {version}',
 f'\nДата: {datetime.now(timezone.utc).strftime("%Y-%m-%d")}, Europe/Kyiv. Звіт складено зі збережених результатів справжньої blind-01. Драйвер, мотор, кнопки й зовнішні 12 В не підключалися. Для blind-02/03 перевірено образи; самі плати не прошивалися.',
 '\n| Перевірка | Фактичний результат |','| --- | --- |',
 '| USB і резервування | Оригінальна 4 MiB flash та робоча 1.0.15 з Wi-Fi збережені приватно, SHA-256 записані; запис програми перевірено читанням flash |',
 '| Wi-Fi і локальний вхід | TP-Link_BDA8 збережена після оновлень і rollback; новий спільний пароль admin приймається, попередній отримує 401; setup AP без пароля за вказівкою власника |',
 '| Локальні захисти | Digest 401, CSRF 403, метод 405, прийняття 202; /update, /wifisave, stock cover 403; сервіс без кнопок і рух без калібрування відхилені |',
 f'| Cloudflare | Справжній TLS/WSS, STOP completed / motor_disabled; повтор HTTP повертає той самий ID, змінений запит 409; діагностична ручна пауза знята. Спостережений roundtrip {roundtrip} мс |',
 '| OTA | Неправильний пароль не перезапускає плату; пошкоджений образ відхилений; автоматично повертається той самий справний ELF; правильний образ відновлює інший слот |',
 '| Bootloader rollback | Справжній тестовий образ запустився у pending_verify, не підтвердив здоровий запуск і перезапустився; завантажувач повернув робочу прошивку. Потім тестовий слот замінено правильним образом |',
 f'| Захист виходу | IRAM ISR 5 мс, heartbeat 30 мс; у фінальному boot максимум інтервалу {state["output_guard_max_gap_ms"]} мс, роботи {state["output_guard_max_work_us"]} мкс. Це програмні лічильники, не осцилограма STBY |',
 '| Програмні перевірки | 720 C++ сценаріїв; JS protocol 10; API 59; бот 27; дашборд 11; валідні OpenAPI/AsyncAPI, 38 HTTP операцій |',
 '| Автономний кеш | Реальний WSS-план, NVS і локальний дозвіл після reboot; запис спроби перед рухом; одна спроба після повторного reboot/синхронізації, без дубля від Cloudflare; ручний пріоритет |',
 '| Спільний реліз | Нове оформлення, мобільний помічник, добові екстремуми AI, ролети й голосові маршрути об’єднані; опубліковані ресурси звірені з Git HEAD |',
 '\nПоточний локальний прогін зафіксував '+str(reports['lan']['read_retries'])+' повторів читання. Історичні LAN-таймаути збережені у приватних журналах. Ці транспортні спостереження не приховані; тривалий USB-прогін збирає наступні дані. Після зміни пароля відкрита раніше локальна сторінка потребує нового входу.',
 '\nВосьмигодинний USB-прогін запущений окремим локальним процесом. На момент звіту статус: **'+soak['status']+'**; успішних читань: '+str(soak['successful_samples'])+', помилок читання: '+str(soak['read_errors'])+', несподіваних boot: '+str(soak['unexpected_boots'])+'. Періодичні LAN-таймаути залишаються невирішеним питанням стабільності. Успіх не заявляється до фактичного завершення й достатнього покриття спостереженнями. Комп’ютер має залишатися увімкненим у домашній мережі; сон комп’ютера позначається як прогалина.',
 '\n| Образ | ELF SHA-256 |','| --- | --- |']
for d,m in manifests.items():lines.append('| '+d+' | '+m['artifacts']['firmware.elf']['sha256']+' |')
lines+=['\nСпільний пароль локальної сторінки міститься лише у приватних картках доступу й персональних образах. Ключі пристроїв і паролі OTA залишаються різними. Значення паролів у цьому звіті не публікуються.',
 '\nПісля отримання деталей послідовно виконати: Mini360 3.3 В і струми живлення; монтаж одного приводу; GPIO/STOP/reset/watchdog під навантаженням; кнопки й напрямки; повний майстер і похибка; 20 циклів; інші два контролери; групи, захід сонця й ручний пріоритет; 24 години встановленої системи. До цих вимірів фізичне приймання ТЗ не завершене.',
 '\nЛокальна сторінка й HTTP працюють у домашній мережі; Cloudflare — через WSS/TLS. Google TTS потребує окремого ключа; його відсутність не видається за перевірене Google-озвучення. Детальні машинні докази — hardware-commissioning.json; усі 42 умови — SPEC_AUDIT.md.']
(root/'docs/HARDWARE_VALIDATION_UA.md').write_text('\n'.join(lines)+'\n',encoding='utf-8')
print(json.dumps({'firmware_version':version,'evidence_sets':list(reports),'hardware_report_written':True,'usb_soak_status':soak['status'],'physical_acceptance_complete':False}))
