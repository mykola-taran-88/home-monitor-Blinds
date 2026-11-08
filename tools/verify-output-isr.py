"""Check that the C3 output ISR and its direct calls live in IRAM/ROM."""
import argparse,hashlib,json,re,subprocess
from datetime import datetime,timezone
from pathlib import Path
p=argparse.ArgumentParser(description=__doc__)
p.add_argument('--objdump',required=True,type=Path)
p.add_argument('--device',choices=['blind-01','blind-02','blind-03'])
a=p.parse_args();root=Path(__file__).resolve().parents[1];reports=[]
for device in ([a.device] if a.device else ['blind-01','blind-02','blind-03']):
    elf=root/'.build/artifacts'/device/'firmware.elf'
    symbols=subprocess.run([str(a.objdump),'-t',str(elf)],capture_output=True,text=True,check=True).stdout
    matches=[line.split() for line in symbols.splitlines() if 'output_guard_isr_' in line]
    assert len(matches)==1,'Output ISR symbol missing or ambiguous'
    row=matches[0];address=int(row[0],16);size=int(row[-2],16);section=row[-3]
    assert '.iram' in section and 0x40380000<=address<0x403e0000,'ISR is outside C3 IRAM'
    dump=subprocess.run([str(a.objdump),'-d','--start-address='+hex(address),'--stop-address='+hex(address+size),str(elf)],capture_output=True,text=True,check=True).stdout
    calls=[]
    for line in dump.splitlines():
        if not re.search(r'\b(?:jal|jalr|call)\b',line):continue
        target=re.search(r'\b([0-9a-f]{8})\s+<([^>]+)>',line)
        assert target is not None,'Unresolved indirect ISR call; inspect disassembly'
        value=int(target[1],16)
        assert 0x40000000<=value<0x40080000 or 0x40380000<=value<0x403e0000,'ISR calls flash code: '+target[2]
        calls.append({'address':hex(value),'symbol':target[2]})
    assert calls,'No timer/critical-section calls found in ISR'
    assert not any(token in dump for token in ['__udivdi3','__atomic_fetch','__atomic_store','__atomic_load']),'Non-inline helper in output ISR'
    reports.append({'device':device,'elf_sha256':hashlib.sha256(elf.read_bytes()).hexdigest(),'section':section,'address':hex(address),'bytes':size,'direct_calls':calls,'iram_rom_calls_only':True})
report={'checked_at':datetime.now(timezone.utc).isoformat(),'scope':'ELF/disassembly inspection; GPIO timing is a separate physical test','devices':reports}
target=root/'docs/OUTPUT_ISR_VERIFICATION.json'
if not a.device:target.write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
print(json.dumps(report))
