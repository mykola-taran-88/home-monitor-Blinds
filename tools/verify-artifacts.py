"""Inspect built C3 images, exact ELF identity, OTA space and factory layout; no hardware I/O."""
from pathlib import Path
import hashlib
import json
import struct
root=Path(__file__).resolve().parents[1]
reports=[]
for device in ['blind-01','blind-02','blind-03']:
    folder=root/'.build/artifacts'/device
    manifest=json.loads((folder/'manifest.json').read_text(encoding='utf-8'))
    for name,expected in manifest['artifacts'].items():
        data=(folder/name).read_bytes()
        assert len(data)==expected['bytes'] and hashlib.sha256(data).hexdigest()==expected['sha256'],name
    for relative,expected in manifest['source_files'].items():
        assert hashlib.sha256((root/relative).read_bytes()).hexdigest()==expected,relative
    app=(folder/'firmware.ota.bin').read_bytes()
    assert bytes.fromhex(manifest['artifacts']['firmware.elf']['sha256']) in app,'ELF identity not embedded in app'
    table=(folder/'partitions.bin').read_bytes()
    partitions=[]
    for offset in range(0,len(table),32):
        magic,kind,subtype,start,size,label,flags=struct.unpack('<HBBII16sI',table[offset:offset+32])
        if magic!=0x50AA:break
        partitions.append({'name':label.rstrip(b'\x00').decode(),'type':kind,'subtype':subtype,'offset':start,'bytes':size})
    slots=[p for p in partitions if p['type']==0 and p['subtype'] in [0x10,0x11]]
    assert len(slots)==2 and all(len(app)<=p['bytes']*.85 for p in slots),'OTA space below 15%'
    assert all(p['offset']+p['bytes']<=manifest['flash_size_bytes'] for p in partitions),'Partition outside declared flash'
    first=min(slots,key=lambda p:p['offset'])
    factory=(folder/'firmware.factory.bin').read_bytes()
    assert factory[first['offset']:first['offset']+len(app)]==app,'Factory app differs from OTA app'
    assert app[0]==factory[0]==0xe9 and int.from_bytes(app[12:14],'little')==5,'Wrong chip image'
    reports.append({'device':device,'firmware_version':manifest['firmware_version'],'app_bytes':len(app),'factory_sha256':manifest['artifacts']['firmware.factory.bin']['sha256'],
                    'elf_identity_verified':True,'ota_slots':slots,'source_sha256':manifest['source_sha256']})
assert len({r['source_sha256'] for r in reports})==1,'Source trees differ'
report={'scope':'binary inspection only; real board outcomes are recorded separately in HARDWARE_VALIDATION_UA.md','devices':reports}
(root/'docs/ARTIFACT_VERIFICATION.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
print('PASS all three artifact hashes, current source snapshots, C3 headers, ELF identities, two OTA slots, >15% slot reserve and factory/OTA consistency.')
