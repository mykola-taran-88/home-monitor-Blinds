"""Read-only USB-powered controller soak; incomplete coverage never counts as a pass."""
import argparse,ipaddress,json,os,time,urllib.request
from datetime import datetime,timezone
from pathlib import Path
p=argparse.ArgumentParser(description=__doc__)
p.add_argument('--device',required=True,choices=['blind-01','blind-02','blind-03']);p.add_argument('--host',required=True)
p.add_argument('--hours',type=float,default=8);p.add_argument('--interval',type=int,default=30);p.add_argument('--output-dir',required=True,type=Path)
a=p.parse_args();assert 0<a.hours<=24 and 10<=a.interval<=300 and ipaddress.ip_address(a.host).is_private
root=Path(__file__).resolve().parents[1];out=a.output_dir.resolve();assert out.is_relative_to((root/'private').resolve())
out.mkdir(parents=True,exist_ok=True);assert not (out/'soak.json').exists(),'Preserve the existing run'
values={k:json.loads(v) for k,v in (s.split(':',1) for s in (root/'private'/(a.device+'.yaml')).read_text().splitlines() if ':' in s)}
manifest=json.loads((root/'.build/artifacts'/a.device/'manifest.json').read_text());expected=manifest['artifacts']['firmware.elf']['sha256']
url='http://'+a.host+'/taron/state';started=time.time();duration=a.hours*3600;first=None;previous=None;last_cycle=None
report={'status':'running','pid':os.getpid(),'device':a.device,'firmware_version':manifest['firmware_version'],'firmware_elf_sha256':expected,
 'started_at':datetime.now(timezone.utc).isoformat(),'planned_hours':a.hours,'sample_interval_s':a.interval,
 'successful_samples':0,'read_errors':0,'host_observation_gaps':0,'unexpected_boots':0,'stale_snapshots':0,'elapsed_s':0,
 'conditions':'USB only; no motor or physical output timing measurement'}
def save():
 report['updated_at']=datetime.now(timezone.utc).isoformat();report['elapsed_s']=round(time.time()-started,1)
 tmp=out/'soak.tmp';tmp.write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8');tmp.replace(out/'soak.json')
save()
with (out/'samples.jsonl').open('w',encoding='utf-8',buffering=1) as log:
 while time.time()-started<duration:
  cycle=time.time();sample={'at':datetime.now(timezone.utc).isoformat()}
  if last_cycle is not None and cycle-last_cycle>a.interval*2:report['host_observation_gaps']+=1
  last_cycle=cycle
  try:
   m=urllib.request.HTTPPasswordMgrWithDefaultRealm();m.add_password(None,url,'admin',values['web_password'])
   opener=urllib.request.build_opener(urllib.request.ProxyHandler({}),urllib.request.HTTPDigestAuthHandler(m))
   with opener.open(url,timeout=5) as r:state=json.load(r)
   assert state['device_id']==a.device and state['firmware_elf_sha256']==expected
   assert state['boot_healthy'] and state['storage_verified'] and state['clock_valid'] and not state['moving']
   if first is None:first=state['boot_id'];report['initial_boot_id']=first
   if previous and state['boot_id']!=previous['boot_id']:report['unexpected_boots']+=1
   if previous:
    if state['boot_id']==previous['boot_id'] and state['uptime_ms']<=previous['uptime_ms']:report['stale_snapshots']+=1
   previous={'at':cycle,'boot_id':state['boot_id'],'uptime_ms':state['uptime_ms']}
   report['successful_samples']+=1
   sample.update({k:state.get(k) for k in ['boot_id','uptime_ms','state','output_guard_samples','output_guard_max_gap_ms','output_guard_max_work_us','guard_loop_max_gap_ms','network']})
  except Exception as error:report['read_errors']+=1;sample['error']=type(error).__name__
  sample['read_duration_ms']=round((time.time()-cycle)*1000)
  log.write(json.dumps(sample)+'\n');save();time.sleep(max(0,a.interval-(time.time()-cycle)))
report['coverage']=min(1,report['successful_samples']*a.interval/duration)
report['status']='passed' if report['coverage']>=.95 and not any(report[k] for k in ['unexpected_boots','stale_snapshots','host_observation_gaps']) else 'incomplete_or_failed'
save()
