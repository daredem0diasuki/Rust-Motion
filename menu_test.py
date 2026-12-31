"""Test installed baseline and candidate in separate, offline benchmark copies."""
import csv,json,os,sys,hashlib,time,shutil,_winapi
from pathlib import Path
here=Path(__file__).resolve().parent
root=here.parent
sys.path.insert(0,str(root))
sys.path.insert(0,str(root/'rust_motion_virtual'))
from gd_stereo_process import private_worker
from load_log import ClockLog
from engine import Engine
source=root/'runs/geode-build/routes-ui/host'
game=Path('C:/Program Files (x86)/Steam/steamapps/common/Geometry Dash/geode/mods')
setting=Path(os.environ['LOCALAPPDATA'])/'GDRouteUITest/geode/mods/local.rust-motion/settings.json'
old=root/'rust_motion_simple/dist/local.rust-motion.geode'
new=root/'runs/rust-motion-menu-build/local.rust-motion.geode'
def digest(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def test(mode):
    assert mode[0] in 'AB' and mode[1:] in ('','60','C')
    assert digest(old)=='485dfd8fd0b30cb515d08eeef3dcfc6be335e839a2c7440d6c4244c966733094'
    pkg=old if mode[0]=='A' else new
    p=root/'runs/menu-test'/f'{mode}-{time.time_ns()}'
    mods=p/'geode/mods'
    mods.mkdir(parents=True)
    for item in source.iterdir():
        if item.suffix.lower() in ('.dll','.exe') or item.name=='steam_appid.txt':
            shutil.copy2(item,p/item.name)
    _winapi.CreateJunction(str(source/'Resources'),str(p/'Resources'))
    shutil.copytree(source/'geode/resources/geode.loader',p/'geode/resources/geode.loader')
    for mod in [pkg,game/'geode.node-ids.geode',here/'probe/menu-probe.geode']:
        shutil.copy2(mod,mods/mod.name)
    if '60' not in mode:shutil.copy2(root/'runs/rust-motion-tsii-tools/local.motion-fps-test.geode',mods)
    print(p.name,flush=True)
    data=json.dumps(dict(beta='C' not in mode)).encode()
    with setting.open('xb') as f:f.write(data)
    try:
        with ClockLog(p/'hardware.csv') as meter, private_worker(p/'GDRouteUITest.exe',shutdown_ms=150) as child:
            start=time.monotonic()
            counter=Engine(p/'engine.csv',child.pid)
            while child.poll() is None and not (p/'done.txt').exists():
                meter.sample()
                counter.sample()
                meter.start=time.monotonic()+.2
                time.sleep(.21)
                if time.monotonic()-start>85:raise TimeoutError(p)
            counter.close()
    finally:
        if setting.exists() and setting.read_bytes()==data:setting.unlink()
    assert (p/'done.txt').exists(),p
    print((p/'device.txt').read_text(),(p/'done.txt').read_text(),flush=True)
    with (p/'menu.csv').open() as f:rows=list(csv.DictReader(f))
    for i in range(4):
        for a,b in ([(2.15,3.85),(5.7,10.05),(10.3,11.2)] if i<3 else [(.3,1.7)]):
            v=[float(r['seconds']) for r in rows if int(r['phase'])==i and a<=float(r['seconds'])<b]
            print(i,a,round((len(v)-1)/(v[-1]-v[0]),1),flush=True)
if __name__=='__main__':
    for mode in sys.argv[1:]:test(mode)
