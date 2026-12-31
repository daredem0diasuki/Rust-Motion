"""Summarize the menu tests. No game or profile access required."""
from pathlib import Path
import csv,hashlib,statistics,sys
from statistics import mean,median
here=Path(__file__).resolve().parent
base=here.parent/'runs/menu-test'
def read(p):
    with p.open(newline='') as f:return list(csv.DictReader(f))
def sha(p):
    return hashlib.sha256(p.read_bytes()).hexdigest()
def rows(p):
    frames=read(p/'menu.csv')
    hw=read(p/'hardware.csv')
    engine=read(p/'engine.csv') if (p/'engine.csv').is_file() else []
    with (p/'gpu.csv').open() as f: gpu={int(r[0]):float(r[1]) for r in csv.reader(f)}
    assert (p/'done.txt').read_text()=='10'
    mode=p.name.split('-')[0]
    info=(p/'device.txt').read_text().splitlines()
    assert info[1]==('v0.14.1-beta' if mode.startswith('A') else 'v0.14.4-beta')
    assert info[2]=='2880x1800'
    for j,name in enumerate(['main','search','saved','play']):
        for start,end,action in ([(2.15,3.85,'early'),(5.7,10.05,'idle'),(10.3,11.2,'input')] if j<3 else [(.3,1.7,'level')]):
            sub=[r for r in frames if int(r['phase'])==j and start<=float(r['seconds'])<end]
            t=[float(r['seconds']) for r in sub]
            dt=[b-a for a,b in zip(t,t[1:])]
            fps=1/mean(dt)
            subset=[r for r in hw if int(sub[0]['epoch'])<=int(r['epoch_ms'])<=int(sub[-1]['epoch'])]
            counters=[r for r in engine if int(sub[0]['epoch'])+1000*float(r['elapsed_s'])<=int(r['epoch_ms'])<=int(sub[-1]['epoch'])]
            if action=='idle' and engine:assert len(counters)>=12
            elapsed=[gpu[int(r['id'])] for r in sub if int(r['id']) in gpu]
            if action=='idle':assert len(elapsed)>=.94*len(sub) and len(subset)>=14
            out=dict(run=p.name,mode=mode,scene=name,state=action,frames=len(t),fps=fps,
                     p95_ms=1000*sorted(dt)[int(.95*len(dt))],samples=len(subset),timestamps=len(elapsed),
                     gpu_ms_frame=mean(elapsed),gpu_ms_second=mean(elapsed)*fps)
            for k in ['gpu_pct','clock_mhz','power_w','compute_processes']:
                out[k]=mean(float(r[k]) for r in subset)
            out['gd3d_pct']=mean(float(r['gd3d_pct']) for r in counters) if counters else -1
            out['gd3d_samples']=len(counters)
            yield out
def save(name,data):
    with (here/name).open('w',newline='') as f:
        w=csv.DictWriter(f,fieldnames=data[0])
        w.writeheader();w.writerows(data)
def summary(paths):
    records=[]
    for p in paths:
        for r in rows(p):
            records.append(r)
            if r['state']=='idle':
                print(p.name,r['scene'],*(round(r[k],2) for k in 'fps gpu_pct power_w clock_mhz gpu_ms_second gd3d_pct'.split()))
    return records
if __name__=='__main__':
    inputs=[base/i for i in sys.argv[1:]] or sorted((x.parent for x in base.glob('*/done.txt') if sha(x.parent/'geode/mods/menu-probe.geode')==sha(here/'probe/menu-probe.geode')),key=lambda x:x.stat().st_mtime)
    data=summary(inputs)
    save('raw.csv',data)
    med=[]
    for key in dict.fromkeys((r['mode'],r['scene'],r['state']) for r in data):
        group=[r for r in data if (r['mode'],r['scene'],r['state'])==key]
        row=dict(mode=key[0],scene=key[1],state=key[2],n=len(group))
        for k in list(group[0])[4:]:row[k]=median(r[k] for r in group)
        med.append(row)
    save('summary.csv',med)
