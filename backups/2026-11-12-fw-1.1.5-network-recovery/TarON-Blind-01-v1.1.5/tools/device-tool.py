"""Verify a private TarON package, flash a USB-only C3, or update its own LAN device.

No hardware is touched by verify/list. Flash and OTA require explicit flags.
"""
import argparse
import hashlib
import ipaddress
import json
from pathlib import Path
import re
import socket
import subprocess
import struct
import sys
import tempfile
import time
import urllib.request

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('action', choices=['verify', 'list', 'verify-usb', 'flash', 'ota'])
parser.add_argument('--bundle', type=Path, default=Path(__file__).resolve().parents[1])
parser.add_argument('--device', choices=['blind-01', 'blind-02', 'blind-03'])
parser.add_argument('--port')
parser.add_argument('--host')
parser.add_argument('--external-power-disconnected', action='store_true')
parser.add_argument('--confirm-factory-reset', action='store_true')
parser.add_argument('--confirm-supervised', action='store_true')
args = parser.parse_args()

if args.action == 'list':
    from serial.tools.list_ports import comports
    for item in comports():
        print(item.device, item.description)
    sys.exit(0)
if not args.device:
    parser.error('--device is required')
device_dir = args.bundle.resolve() / 'devices' / args.device
manifest = json.loads((device_dir / 'manifest.json').read_text(encoding='utf-8'))
if manifest['device'] != args.device or manifest['target'] != 'esp32c3' or not manifest['production_secrets']:
    raise SystemExit('Refusing a mismatched or validation-only manifest')
for name, expected in manifest['artifacts'].items():
    path = device_dir / name
    if path.parent != device_dir or not path.is_file():
        raise SystemExit('Artifact missing or invalid path: ' + name)
    data = path.read_bytes()
    if len(data) != expected['bytes'] or hashlib.sha256(data).hexdigest() != expected['sha256']:
        raise SystemExit('Artifact checksum mismatch: ' + name)
for name in ['firmware.factory.bin', 'firmware.ota.bin']:
    data = (device_dir / name).read_bytes()
    if len(data) < 24 or data[0] != 0xE9 or int.from_bytes(data[12:14], 'little') != 5:
        raise SystemExit('Image is not an ESP32-C3 image: ' + name)
print(args.device + ': all artifact SHA-256 checks and C3 image headers passed.')
if args.action == 'verify':
    sys.exit(0)

if args.action in ['flash','verify-usb']:
    if not args.external_power_disconnected or not args.port or (args.action=='flash' and not args.confirm_factory_reset):
        parser.error('USB requires --port and --external-power-disconnected; flash also requires --confirm-factory-reset')
    base = [sys.executable, '-m', 'esptool', '--chip', 'esp32c3', '--port', args.port, '--baud', '460800']
    probe = subprocess.run(base + ['flash-id'], capture_output=True, text=True)
    print(probe.stdout)
    if probe.returncode:
        raise SystemExit('C3 probe failed; nothing flashed')
    detected = re.search(r'Detected flash size:\s*(\d+)\s*([KMG])B', probe.stdout, re.I)
    if not detected or int(detected[1]) * {'K': 1024, 'M': 1048576, 'G': 1073741824}[detected[2].upper()] < manifest['flash_size_bytes']:
        raise SystemExit('A verified flash capacity of at least 4 MiB is required; nothing flashed')
    image = str(device_dir / 'firmware.factory.bin')
    partitions=[]
    table=(device_dir/'partitions.bin').read_bytes()
    for offset in range(0,len(table),32):
        magic,kind,subtype,start,size,label,flags=struct.unpack('<HBBII16sI',table[offset:offset+32])
        if magic!=0x50aa:break
        partitions.append((kind,subtype,start,size))
    if args.action=='flash':
        for kind,subtype,start,size in partitions:
            if kind==1 and subtype==2:
                if start%4096 or size%4096 or start+size>manifest['flash_size_bytes']:
                    raise SystemExit('Invalid NVS partition; nothing erased')
                subprocess.run(base + ['--after','no-reset','erase-region',hex(start),hex(size)],check=True)
        subprocess.run(base + ['write-flash', '--flash-size', 'keep', '0x0', image], check=True)
    app_offset=min(p[2] for p in partitions if p[0]==0 and p[1] in [0x10,0x11])
    mutable_start=min(p[2] for p in partitions if p[0]==1)
    if not 0x8000 < mutable_start <= app_offset:
        raise SystemExit('Unexpected factory layout; USB verification aborted')
    # Booting writes NVS/OTA metadata. Verify the bootloader + partition table
    # and exact application separately, without comparing mutable data to FF.
    with tempfile.NamedTemporaryFile(prefix='.taron-usb-',suffix='.bin',dir=device_dir,delete=False) as bootstrap:
        bootstrap.write(Path(image).read_bytes()[:mutable_start])
        bootstrap_path=Path(bootstrap.name)
    try:
        subprocess.run(base + ['verify-flash','0x0',str(bootstrap_path),hex(app_offset),str(device_dir/'firmware.ota.bin')],check=True)
    finally:
        bootstrap_path.unlink(missing_ok=True)
    print('USB bootloader, partition table and application verified. Disconnect USB before connecting 12 V; complete setup and calibration.')
    sys.exit(0)

if not args.host or not args.confirm_supervised:
    parser.error('ota requires --host and --confirm-supervised; use only on the trusted LAN')
if re.search(r'[/\\:@?#\s]', args.host):
    parser.error('host must be a LAN IP or hostname without a URL or port')
addresses = {item[4][0] for item in socket.getaddrinfo(args.host, 3232, type=socket.SOCK_STREAM)}
if not addresses or any(not (ipaddress.ip_address(addr).is_private or ipaddress.ip_address(addr).is_link_local) or ipaddress.ip_address(addr).is_loopback for addr in addresses):
    raise SystemExit('OTA is restricted to a LAN address')
values = {}
for line in (device_dir / 'secrets.yaml').read_text(encoding='utf-8').splitlines():
    if ':' in line and not line.lstrip().startswith('#'):
        key, value = line.split(':', 1)
        values[key] = json.loads(value.strip())
passwords = urllib.request.HTTPPasswordMgrWithDefaultRealm()
url = 'http://' + args.host + '/taron/state'
passwords.add_password(None, url, 'admin', values['web_password'])
digest = urllib.request.HTTPDigestAuthHandler(passwords)
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}),digest)
def read_state():
    for attempt in range(3):
        try:
            digest.reset_retry_count()
            with opener.open(url, timeout=3) as response:
                return json.load(response)
        except urllib.error.HTTPError:
            raise
        except (TimeoutError,urllib.error.URLError):
            if attempt==2:raise
            time.sleep(.25)
state = read_state()
if not state.get('boot_healthy') or not state.get('storage_verified'):
    raise SystemExit('Wait for the verified 60-second healthy boot before starting OTA')
if state.get('device_id') != args.device or state.get('moving') or state.get('state') == 'updating' or state.get('calibration_stage') not in ['none', 'saved', 'aborted']:
    raise SystemExit('Wrong device or active motor/service: OTA not started')
old_boot = state.get('boot_id')
from esphome.espota2 import run_ota
# This profile uses password challenge authentication on the trusted LAN.
# Cloud actuation always remains WSS/TLS with certificate validation.
status, _ = run_ota(args.host, 3232, values['ota_password'], device_dir / 'firmware.ota.bin', allow_plaintext_upload=True)
if status:
    raise SystemExit('OTA failed; inspect the device before another attempt')
deadline = time.monotonic()+180
while time.monotonic()<deadline:
    time.sleep(1)
    try:
        current = read_state()
    except Exception:
        continue
    if current.get('device_id') == args.device and current.get('boot_id') and current['boot_id'] != old_boot and not current.get('moving') and current.get('boot_healthy') and current.get('storage_verified') and current.get('firmware_elf_sha256') == manifest['artifacts']['firmware.elf']['sha256']:
        print('OTA image identity, new idle boot, verified storage and 60-second guard health gate confirmed. Restore the physical reference before normal movement.')
        sys.exit(0)
raise SystemExit('Image transferred, but the new boot was not confirmed. Check locally; do not assume the update succeeded.')
