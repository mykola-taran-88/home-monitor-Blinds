"""Capture a connected TarON board with exact-value credential redaction."""
import argparse,json,re,time
from pathlib import Path
import serial
from esptool.reset import HardReset

p=argparse.ArgumentParser()
p.add_argument('--device',required=True,choices=['blind-01','blind-02','blind-03'])
p.add_argument('--port',required=True)
p.add_argument('--seconds',type=int,default=30)
p.add_argument('--output-dir',required=True,type=Path)
p.add_argument('--reset',action='store_true')
a=p.parse_args()
root=Path(__file__).resolve().parents[1]
secrets=[]
for line in (root/'private'/(a.device+'.yaml')).read_text(encoding='utf-8').splitlines():
    if ':' in line:
        key,value=line.split(':',1)
        if 'password' in key or 'token' in key:secrets.append(json.loads(value))
wifi=a.output_dir/'wifi-target.json'
if wifi.exists():secrets.append(json.loads(wifi.read_text(encoding='utf-8'))['password'])
def redact(line):
    for value in secrets:
        if value:line=line.replace(value,'[REDACTED]')
    line=re.sub(r'\x1b\[[0-9;]*[A-Za-z]','',line)
    return re.sub(r'(?i)(password|psk|authorization|bearer)(\s*[:=]?\s*).*',r'\1\2[REDACTED]',line)
a.output_dir.mkdir(parents=True,exist_ok=True)
lines=[];deadline=time.monotonic()+a.seconds;connection=None;reset_done=False
log=a.output_dir/'serial-sanitized.log'
stream=log.open('w',encoding='utf-8',buffering=1)
try:
    while time.monotonic()<deadline:
        try:
            if connection is None:
                connection=serial.Serial(port=None,baudrate=115200,timeout=.2)
                connection.dtr=False;connection.rts=False;connection.port=a.port;connection.open()
                if a.reset and not reset_done:
                    reset_done=True;HardReset(connection,uses_usb=True).reset()
            data=connection.readline()
            if data:
                line=redact(data.decode('utf-8',errors='replace').rstrip())
                lines.append(line)
                stream.write(line+'\n')
        except (serial.SerialException,OSError):
            if connection:
                try:connection.close()
                except Exception:pass
            connection=None;time.sleep(.3)
finally:
    if connection:connection.close()
    stream.close()
for line in lines[-60:]:print(line)
print(json.dumps({'sanitized_lines':len(lines),'seconds':a.seconds,'log':str(log)}))
