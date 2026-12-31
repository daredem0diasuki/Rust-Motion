"""Check module, test data and generated files, then package local deliverables."""
from pathlib import Path
import csv, json, shutil
from zipfile import ZipFile, ZIP_DEFLATED
from measure import read, here, base, sha, save
root=here.parent
out=here/'dist'
out.mkdir(exist_ok=True)
build=root/'runs/rust-motion-menu-build'
mod=build/'local.rust-motion.geode'
old=root/'rust_motion_simple/dist/local.rust-motion.geode'
probe=here/'probe/menu-probe.geode'
with ZipFile(mod) as z:
    assert z.testzip() is None
    manifest=json.loads(z.read('mod.json'))
    assert manifest==json.loads((here/'mod.json').read_text())
    assert list(manifest['settings'])==['beta']
    assert z.read('local.rust-motion.dll')==(build/'Release/local.rust-motion.dll').read_bytes()
assert sha(mod)=='974e9db1c1add57cefd1a926054a0fee8a0f8b212c93641a9dc6cedfab70f953'
assert sha(old)=='485dfd8fd0b30cb515d08eeef3dcfc6be335e839a2c7440d6c4244c966733094'
records=read(here/'raw.csv')
inputs=list(dict.fromkeys(r['run'] for r in records))
assert ''.join(x[0] for x in inputs)=='ABBA'
assert len(records)==40
audit=[]
for run in inputs:
    p=base/run
    binary=p/'geode/mods/local.rust-motion.geode'
    assert sha(binary)==sha(mod if run.startswith('B') else old)
    assert sha(p/'geode/mods/menu-probe.geode')==sha(probe)
    assert 'Beta selected' in next((p/'geode/logs').glob('*.log')).read_text(errors='replace')
    for r in records:
        if r['run']!=run:continue
        if r['state']=='idle':
            assert int(r['gd3d_samples'])>=12
            assert float(r['fps'])<35 if run.startswith('B') else float(r['fps'])>90
        if r['state'] in ('input','level'):assert float(r['fps'])>75
    audit.append(dict(run=run,mod_sha=sha(binary),probe_sha=sha(probe),host_sha=sha(p/'GDRouteUITest.exe')))
assert len(set(r['host_sha'] for r in audit))==1
save('tests.csv',audit)
game=[]
for p in sorted((root/'runs/rust-motion-menu-test').glob('?-*')):
    if sha(p/'geode/mods/local.rust-motion.geode')!=sha(mod):continue
    assert 'complete 100' in (p/'opening-test/trial.txt').read_text()
    with (p/'six.csv').open() as f:
        ss=[r for r in csv.DictReader(f) if 95<=float(r['pct'])<96.6]
    fps=1000*sum(int(r['draws']) for r in ss)/sum(float(r['ms']) for r in ss)
    game.append(dict(run=p.name,mode='Beta' if p.name[0]=='H' else 'Classic',fps=fps,complete=100,mod_sha=sha(mod)))
assert len(game)==2
save('gameplay.csv',game)
shutil.copyfile(mod,out/mod.name)
with ZipFile(out/'RustMotion-Menu-source.zip','w',ZIP_DEFLATED) as z:
    for path in [*here.glob('*'),*here.glob('src/*.rs'),*here.glob('probe/*')]:
        if path.is_file() and path.suffix not in ('.csv','.geode','.zip'):z.write(path,path.relative_to(root))
with ZipFile(out/'RustMotion-Menu-evidence.zip','w',ZIP_DEFLATED) as z:
    for path in [*here.glob('*.md'),*here.glob('*.csv')]:z.write(path,path.name)
    for run in inputs:
        for file in ['hardware.csv','engine.csv','menu.csv','gpu.csv','device.txt','done.txt']:
            z.write(base/run/file,run+'/'+file)
    for r in game:
        p=root/'runs/rust-motion-menu-test'/r['run']
        for file in ['pacing.csv','six.csv','opening-test/trial.txt']:
            z.write(p/file,p.name+'/'+file)
lines=[]
for p in sorted(out.iterdir()):
    if p.suffix in ('.zip','.geode'):
        with ZipFile(p) as z:assert z.testzip() is None
        lines.append(sha(p)+'  '+p.name)
print(*lines,sep='\n')
(out/'SHA256SUMS.txt').write_text('\n'.join(lines)+'\n')
