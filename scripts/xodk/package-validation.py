#!/usr/bin/env python3
"""Package a production XODK hardware candidate; reject emulator-only entropy."""
import argparse,pathlib,subprocess,hashlib,json,shutil,re
p=argparse.ArgumentParser();p.add_argument('--build',required=True);p.add_argument('--output',required=True);a=p.parse_args()
root=pathlib.Path(__file__).resolve().parents[2];build=pathlib.Path(a.build).resolve();out=pathlib.Path(a.output).resolve()
if out.exists():raise RuntimeError('Use a new output directory; existing validation kits are preserved')
cache={}
for line in (build/'CMakeCache.txt').read_text().splitlines():
 if '=' in line and not line.startswith(('#','//')):
  k,v=line.split('=',1);cache[k.split(':')[0]]=v
sdk=pathlib.Path(cache['XODK_ROOT']);assert not(sdk/'SE-EMULATOR-ONLY.json').exists()
assert not cache.get('SE_XODK_ALLOW_TEST_ENTROPY','').upper() in ('ON','TRUE','1')
for name in ['SE_JIT','SE_AUDIO','SE_DOWNLOAD','SE_CLOUDVARS','SE_CUSTOM_EXTENSIONS','SE_DECTALK','SE_BUNDLE','SE_MENU','SE_SVG','SE_BITMAP']:assert cache[name]=='ON',(name,cache.get(name))
version=(build/'version_config.h').read_text();assert '#define SE_GIT_DIRTY 0' in version
short=re.search(r'#define SE_GIT_COMMIT_HASH "([0-9a-f]+)"',version).group(1)
commit=subprocess.check_output(['git','rev-parse',short],cwd=root,text=True).strip()
assert {p.name for p in (build/'xbox').iterdir()}=={'default.xbe','ca_bundle.pem'}
link=(build/'CMakeFiles/scratch-everywhere.dir/link.txt').read_text();assert not any(x in link for x in ['libnxdk','libpbkit','libxboxrt'])
out.mkdir(parents=True);shutil.copytree(build/'xbox',out/'title');(out/'symbols').mkdir();shutil.copy2(build/'scratch-xbox-symbols.elf',out/'symbols/scratch-xbox-symbols.elf')
shutil.copy2(root/'LICENSE',out/'ScratchEverywhere-LICENSE.txt');shutil.copy2(sdk/'THIRD_PARTY.md',out/'XODK-THIRD-PARTY.md');shutil.copytree(sdk/'LICENSES',out/'licenses/XODK');shutil.copy2(sdk/'SE-TIMEOUT-EXTENSION.json',out/'SDK-TIMEOUT-EXTENSION.json')
shutil.copy2(root/'docs/xodk-implementation-report.md',out/'IMPLEMENTATION-REPORT.md')
shutil.copy2(root/'docs/xodk-hardware-validation.md',out/'README.md')
shutil.copy2(build/'scratch-xbox.iso',out/'scratch-xbox.iso')
(out/'HARDWARE-RESULTS.md').write_text('# Original Xbox hardware results — PENDING\n\nConsole revision/RAM:\nBIOS/dashboard/video cable:\nBuild source and XBE SHA-256 (from BUILD-MANIFEST.json):\nDate and tester:\n\nFor each README checklist item record PASS/FAIL/NOT TESTED, settings, project hash,\nobserved behavior and evidence. Record memory before/after reload cycles where available.\n\nNo physical result has yet been supplied.\n')
projects=pathlib.Path('/home/mikedev/ScratchEverywhere/build/xbox360-release-validation-kit/projects');(out/'projects').mkdir()
for name in ['Look Effects Test.sb3','Performance Tester 2.0.sb3','network test.sb3','Cloud Multiplayer Party.sb3']:shutil.copy2(projects/name,out/'projects'/name)
(out/'reference-only').mkdir();shutil.copy2(projects/'ScratchEverywhereCompatSuite.sb3',out/'reference-only/ScratchEverywhereCompatSuite.sb3')
# Preserve dependency input identities and redistributable license texts.
deps=[]
for src in sorted((build/'.cache/catalog').glob('src_*')):
 entry={'cache':src.name}
 if (src/'.git').exists():
  entry['commit']=subprocess.check_output(['git','rev-parse','HEAD'],cwd=src,text=True).strip()
 for pattern in ['LICENSE*','COPYING*','src/LICENSE*','src/COPYING*']:
  for f in src.glob(pattern):
   if f.is_file():
    dest=out/'licenses/dependencies'/src.name/f.relative_to(src);dest.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(f,dest)
 archive=build/'.cache/catalog'/src.name.replace('src_','archive_')
 if archive.is_file():entry['archive_sha256']=hashlib.sha256(archive.read_bytes()).hexdigest()
 deps.append(entry)
(out/'DEPENDENCIES.json').write_text(json.dumps(deps,indent=2)+'\n')
manifest={'source_commit':commit,'source_dirty':False,'build_type':cache['CMAKE_BUILD_TYPE'],'sdk':json.loads((sdk/'SE-TIMEOUT-EXTENSION.json').read_text()),'emulator_entropy':False,'physical_validation':'pending','configuration':{k:v for k,v in cache.items() if k.startswith('SE_') or k in ('XODK_ROOT','XODK_LLVM')},'artifacts':{}}
for name in ['title/default.xbe','title/ca_bundle.pem','symbols/scratch-xbox-symbols.elf','scratch-xbox.iso']:
 f=out/name;manifest['artifacts'][name]={'bytes':f.stat().st_size,'sha256':hashlib.sha256(f.read_bytes()).hexdigest()}
(out/'BUILD-MANIFEST.json').write_text(json.dumps(manifest,indent=2)+'\n')
checks=[]
for f in sorted(out.rglob('*')):
 if f.is_file():checks.append(hashlib.sha256(f.read_bytes()).hexdigest()+'  '+str(f.relative_to(out)))
(out/'SHA256SUMS.txt').write_text('\n'.join(checks)+'\n')
print(json.dumps(manifest['artifacts'],indent=2));print('Candidate:',out)
