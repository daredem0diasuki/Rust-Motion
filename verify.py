"""Replay the private Thinking Space II fixture on a separate desktop. No Steam installation writes."""
from pathlib import Path
import csv, hashlib, os, shutil, sys, time
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from gd_stereo_process import private_worker
sys.path.insert(0,str(ROOT/"rust_motion_virtual"))
from load_log import ClockLog

source = ROOT / "runs/geode-build/routes-ui/host"
fixture = ROOT / "runs/offline-routes/in-game/95592-103401343-119544028-shared"
package = ROOT / "runs/rust-motion-menu-build/local.rust-motion.geode"

def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

def launch(mode,fixture,base,package):
    host = base / f"{mode}-{time.time_ns()}"
    job = host / "opening-test"
    mods = host / "geode/mods"
    mods.mkdir(parents=True)
    job.mkdir()
    for path in source.iterdir():
        if path.suffix.lower() in (".dll", ".exe") or path.name == "steam_appid.txt":
            shutil.copy2(path, host / path.name)
    # Reuse the existing test-only asset tree. No Steam asset writes.
    import _winapi
    try:_winapi.CreateJunction(str(source/"Resources"),str(host/"Resources"))
    except OSError:shutil.copytree(source/"Resources",host/"Resources",copy_function=os.link)
    shutil.copytree(source / "geode/resources/geode.loader", host / "geode/resources/geode.loader")
    bridge=ROOT/"runs/rust-motion-tsii-clock/local.gd-training-bridge.geode"
    shutil.copy2(bridge, mods)
    shutil.copy2(ROOT/'runs/rust-motion-tsii-tools/local.motion-fps-test.geode',mods)
    probe=ROOT/'rust_motion_matrix'/('audit.geode' if mode.endswith('v') else 'timing.geode')
    shutil.copy2(probe,mods/'local.six-probe.geode')
    shutil.copy2(installed.parent/'geode.node-ids.geode',mods)
    if package: shutil.copy2(package,mods)
    if mode.endswith("v"): (host/'audit.txt').touch()
    (host/'motion-mode.txt').write_text('old' if mode[0] in 'BOC' else 'cpu')
    for name in ["level.txt", "replay.bin"]:
        shutil.copy2(fixture / name, job)
    print(host, flush=True)
    with private_worker(host / "GDRouteUITest.exe", shutdown_ms=100) as child:
        until = time.monotonic() + 550
        while child.poll() is None:
            if (job / "trial.txt").is_file():
                time.sleep(0.8)
                break
            if time.monotonic() > until:
                raise TimeoutError(host)
            if time.monotonic()>until-440 and not (host/'six.csv').exists(): raise RuntimeError("probe missing")
            if (host/'mods.txt').is_file() and (host/'mods.txt').stat().st_size>0:
                assert ('local.rust-motion v0.14.0' if mode=='Ov' else 'local.rust-motion v0.14.4-beta') in (host/'mods.txt').read_text(), 'Loader did not load the combined build'
            if (host/'renderer.csv').exists() and mode=='Bv':raise RuntimeError('Beta started in classic mode')
            time.sleep(0.2)
    outcome = (job / "trial.txt").read_text().strip()
    print(outcome, flush=True)
    if "complete 100" not in outcome:
        raise RuntimeError("Replay diverged")
    return host

installed=Path('C:/Program Files (x86)/Steam/steamapps/common/Geometry Dash/geode/mods/local.rust-motion.geode')

here=Path(__file__).resolve().parent
import json
testdir=Path(os.environ['LOCALAPPDATA'])/'GDRouteUITest/geode/mods/local.rust-motion'
assert testdir.exists()
setting=testdir/'settings.json'
assert not setting.exists(), 'This verification requires an unused test profile'
assert digest(fixture/'level.txt')=='182da5d49dc200e273a6cac86a11aa0b404b5e7209780082b32385bb8f6fb6b7'
assert digest(fixture/'replay.bin')=='553b0d0ed6754b8813bb589a4f50d5e1e43f132f4965425369f028dc1a88059a'
for mode in ('H','B'):
    beta=mode=='H'
    settings=dict(beta=True, mapped=True, rust=False, prefetch=False, cut=False, boost=False, report=False, ending=False, schedule=False) if beta else dict(beta=False)
    data=json.dumps(settings).encode()
    with setting.open('xb') as f:f.write(data)
    try:
        p=launch(mode,fixture,ROOT/'runs/rust-motion-menu-test',package)
    finally:
        if setting.exists() and setting.read_bytes()==data:setting.unlink()
    logs=next((p/'geode/logs').glob('*.log')).read_text(errors='replace')
    assert ('Beta selected' if beta else 'Classic selected') in logs
    assert (p/'renderer.csv').exists()==beta
    print('PASS','Beta' if beta else 'Classic',flush=True)
