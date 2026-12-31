from pathlib import Path
import subprocess as sp
src=Path(__file__).resolve().parent
sdk=src.parent.parent/'runs/geode-build'
out=src/'build'
cm=next(x.split('=',1)[1] for x in (sdk/'build/CMakeCache.txt').read_text().splitlines() if x.startswith('CMAKE_COMMAND:INTERNAL='))
if not (out/'CMakeCache.txt').exists():sp.run([cm,'-S',src,'-B',out,'-G','Visual Studio 18 2026','-A','x64'],check=True)
sp.run([cm,'--build',out,'--config','Release','--target','MenuProbe'],check=True)
sp.run([sdk/'cli/geode.exe','package','new',src,'--binary',out/'Release/local.menu-probe.dll','--output',src/'menu-probe.geode'],check=True)
