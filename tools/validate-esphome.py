"""Validate all devices using isolated fake secrets; never touch real credentials."""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[1]
(root / '.build').mkdir(exist_ok=True)
with tempfile.TemporaryDirectory(prefix='config-validation-', dir=root / '.build') as tmp:
    dest = Path(tmp) / 'firmware'
    shutil.copytree(root / 'firmware', dest, ignore=shutil.ignore_patterns('secrets.yaml', '.esphome', '__pycache__'))
    (dest / 'devices' / 'secrets.yaml').write_text(
        'wifi_ssid: TarON-VALIDATION-ONLY\n'
        'wifi_password: validation-only-never-flash\n'
        'ota_password: validation-only-never-flash\n'
        'setup_password: validation-only-setup\nweb_password: validation-only-local\n'
        'mqtt_host: localhost\nmqtt_username: validation\nmqtt_password: validation-only-mqtt\n'
        'cloud_url: wss://validation.invalid/api/v1/blind-devices/connect\ndevice_token: validation-only-never-flash\n', encoding='utf-8')
    for index in range(1, 4):
        config = dest / 'devices' / f'blind-{index:02d}.yaml'
        result = subprocess.run([sys.executable, '-m', 'esphome', 'compile', str(config), '--only-generate'], capture_output=True, text=True)
        if result.returncode:
            # ESPHome output may print credentials even for validation. All of
            # these are isolated fake values, never the user's real secrets.
            print(result.stdout)
            print(result.stderr)
            sys.exit(result.returncode)
        print(f'PASS {config.name}: ESPHome validation and C++ source generation')
