#!/usr/bin/env python3
"""Stage console distributions separately from hardware acceptance kits."""
import argparse,pathlib,shutil,hashlib,json,re,subprocess
p=argparse.ArgumentParser();p.add_argument('--platform',choices=['xbox','xbox360'],required=True);p.add_argument('--build',required=True);p.add_argument('--output',required=True);a=p.parse_args()
root=pathlib.Path(__file__).resolve().parents[2];build=pathlib.Path(a.build).resolve();out=pathlib.Path(a.output).resolve()
if out.exists():raise RuntimeError('Use a new output directory')
cache={}
for line in (build/'CMakeCache.txt').read_text().splitlines():
 if '=' in line and not line.startswith(('#','//')):
  k,v=line.split('=',1);cache[k.split(':')[0]]=v
for k in ['SE_AUDIO','SE_JIT','SE_DOWNLOAD','SE_CLOUDVARS','SE_DECTALK','SE_SVG','SE_BITMAP','SE_MENU']:
 if cache.get(k)!='ON':raise RuntimeError('Production feature missing: '+k)
backend='xbox' if a.platform=='xbox' else 'xbox360'
for k,v in {'SE_RENDERER':backend,'SE_WINDOWING':backend,'SE_AUDIO_ENGINE':backend,'SE_TLS_BACKEND':'xodk' if a.platform=='xbox' else 'mbedtls','SE_JIT_BACKEND':'sljit','SE_ZIP_BACKEND':'miniz'}.items():
 if cache.get(k)!=v:raise RuntimeError('Unexpected production backend: '+k)
if cache.get('SE_BUNDLE','OFF')!=('ON' if a.platform=='xbox' else 'OFF'):raise RuntimeError('Production asset bundle policy mismatch')
if not re.fullmatch('[0-9a-f]{40}',cache.get('SE_BUILD_COMMIT','')):raise RuntimeError('Exact source commit is required')
out.mkdir(parents=True);(out/'symbols').mkdir();shutil.copy2(root/'LICENSE',out/'ScratchEverywhere-LICENSE.txt')
if a.platform=='xbox':
 if cache.get('SE_CUSTOM_EXTENSIONS')!='ON':raise RuntimeError('XODK custom extensions must remain enabled')
 sdk=pathlib.Path(cache['XODK_ROOT'])
 if (sdk/'SE-EMULATOR-ONLY.json').exists() or cache.get('SE_XODK_ALLOW_TEST_ENTROPY','OFF')!='OFF':raise RuntimeError('Emulator test SDK forbidden')
 meta=json.loads((sdk/'SE-TIMEOUT-EXTENSION.json').read_text())
 if meta.get('emulator_only'):raise RuntimeError('Emulator entropy provenance forbidden')
 rng=subprocess.check_output([str(pathlib.Path(cache['XODK_LLVM'])/'bin/llvm-ar'),'p',str(sdk/'lib/libxodk.a'),'random.cpp.o'])
 if hashlib.sha256(rng).hexdigest()!='90e3b354582c2fa20259f6e69e25204326920662934d8c4443f842c315b0aba8':raise RuntimeError('Non-production RNG object')
 if hashlib.sha256((sdk/'lib/libxodk.a').read_bytes()).hexdigest()!=meta['libxodk_sha256']:raise RuntimeError('SDK provenance mismatch')
 if set(p.name for p in (build/'xbox').iterdir())!={'default.xbe','ca_bundle.pem'}:raise RuntimeError('Unexpected title assets')
 shutil.copytree(build/'xbox',out/'title');shutil.copy2(build/'scratch-xbox.iso',out/'scratch-xbox.iso');shutil.copy2(build/'scratch-xbox-symbols.elf',out/'symbols/scratch-xbox-symbols.elf');shutil.copy2(build/'scratch-xbox.exe',out/'symbols/scratch-xbox.exe')
 shutil.copy2(sdk/'THIRD_PARTY.md',out/'XODK-THIRD-PARTY.md');shutil.copytree(sdk/'LICENSES',out/'licenses/XODK');shutil.copy2(sdk/'SE-TIMEOUT-EXTENSION.json',out/'SDK-TIMEOUT-EXTENSION.json')
else:
 if cache.get('SE_CUSTOM_EXTENSIONS','OFF')!='OFF':raise RuntimeError('Xbox 360 custom extensions differ from frozen platform policy')
 if cache.get('SE_SMART_TEXTURES')!='OFF' or cache.get('SE_SOUND_CACHE_MB')!='48' or cache.get('SE_SOUND_CACHE')!='ON':raise RuntimeError('Frozen production policy mismatch')
 if {p.name for p in (build/'romfs').iterdir()}!={'gfx','certificates'}:raise RuntimeError('Unexpected production ROMFS inputs; build from a clean console Docker context')
 shutil.copy2(build/'scratch-xbox360.xex',out/'scratch-xbox360.xex');shutil.copy2(build/'scratch-xbox360',out/'symbols/scratch-xbox360.elf');shutil.copytree(build/'romfs',out/'romfs')
 for name in ['xsdk-LICENSE.txt','xsdk-THIRD_PARTY_NOTICES.md']:shutil.copy2(build/name,out/name)
 for name in ['mozilla_ca_bundle.pem','MPL-2.0.txt','README.txt']:
  f=out/'romfs/certificates'/name
  if not f.is_file():raise RuntimeError('Missing TLS trust data/notice: '+name)
# Preserve dependency license texts from both downloaded archives and pinned checkouts.
for base in [build/'inputs',build/'inputs/cache',build/'.cache/catalog']:
 if not base.exists():continue
 for directory in base.iterdir():
  if not directory.is_dir() or directory.name in ['cache','catalog','recipes']:continue
  for pattern in ['LICENSE*','COPYING*','COPYRIGHT*','UNLICENSE*','src/LICENSE*','src/COPYING*','src/COPYRIGHT*']:
   for f in directory.glob(pattern):
    if f.is_file():
     dest=out/'licenses/dependencies'/directory.name/f.relative_to(directory);dest.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(f,dest)
font_notice=root/'gfx/ingame/fonts/ScratchSavers-OFL.txt'
(out/'licenses/assets').mkdir(parents=True,exist_ok=True)
shutil.copy2(font_notice,out/'licenses/assets/ScratchSavers-OFL.txt')
if a.platform=='xbox':
 lua_notice=build/'_deps_cache/lua-5.1.5/lua-5.1.5/COPYRIGHT'
 if not lua_notice.is_file():raise RuntimeError('Lua 5.1.5 copyright notice missing')
 (out/'licenses/dependencies/lua51').mkdir(parents=True,exist_ok=True)
 shutil.copy2(lua_notice,out/'licenses/dependencies/lua51/COPYRIGHT')
shutil.copy2(build/'version_config.h',out/'symbols/version_config.h')
sdk_provenance={}
if a.platform=='xbox':sdk_provenance=meta
else:
 sdk_root=pathlib.Path(cache['XSDK_ROOT'])
 sdk_provenance={'commit':subprocess.check_output(['git','-C',str(sdk_root),'rev-parse','HEAD'],text=True).strip(),'libxsdk_sha256':hashlib.sha256((sdk_root/'build/libxsdk.a').read_bytes()).hexdigest(),'compiler':subprocess.check_output([cache.get('CMAKE_CXX_COMPILER',str(pathlib.Path(cache['XSDK_TOOLCHAIN'])/'bin/powerpc-xsdk-elf-g++')),'--version'],text=True).splitlines()[0]}
manifest={'sdk':sdk_provenance,'source_commit':cache.get('SE_BUILD_COMMIT',''),'platform':a.platform,'hardware_validation':'pending','configuration':{k:v for k,v in cache.items() if k.startswith('SE_')},'artifacts':{}}
if (build/'inputs/INPUTS.json').exists():manifest['dependency_inputs']=json.loads((build/'inputs/INPUTS.json').read_text())
for f in sorted(out.rglob('*')):
 if f.is_file():manifest['artifacts'][str(f.relative_to(out))]={'bytes':f.stat().st_size,'sha256':hashlib.sha256(f.read_bytes()).hexdigest()}
(out/'BUILD-MANIFEST.json').write_text(json.dumps(manifest,indent=2)+'\n')
(out/'SHA256SUMS.txt').write_text(''.join(hashlib.sha256(f.read_bytes()).hexdigest()+'  '+str(f.relative_to(out))+'\n' for f in sorted(out.rglob('*')) if f.is_file() and f.name!='SHA256SUMS.txt'))
print('Packaged',out)
