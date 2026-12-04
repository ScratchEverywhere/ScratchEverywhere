#!/usr/bin/env python3
"""Acquire locked console build inputs, without shared or developer caches."""
import argparse, pathlib, subprocess, json
p=argparse.ArgumentParser();p.add_argument('--output',required=True);a=p.parse_args()
out=pathlib.Path(a.output).resolve();out.mkdir(parents=True,exist_ok=True)
pins={
 'catalog':('catalog-cmake/catalog','536191f33084fb8d00c637185c430f73d8b81e90'),
 'recipes':('catalog-cmake/repo','8f06cb499863cae277c4651915d7e4c2fbc90c74'),
 'stb':('nothings/stb','6b5799bae8a1fe3792691ef4b72ae26434c3e799'),
 'dr_libs':('mackron/dr_libs','dfbebc36e7a17a0f9511798c1bd77d96f0e74413'),
 'tsf':('schellingb/TinySoundFont','a3621a19c6504885cd9583e6e26c35bc954fc8ec'),
 'dtc':('dectalk/dectalkmini','2e301336bef2c9e5febd1d28dff95077e33d36be'),
 'sol2':('ThePhD/sol2','c1f95a773c6f8f4fde8ca3efe872e7286afe4444'),
}
for name,(repo,commit) in pins.items():
 dest=out/name
 if not dest.exists():
  subprocess.run(['git','init','-q',str(dest)],check=True)
  subprocess.run(['git','-C',str(dest),'fetch','--depth=1','https://github.com/'+repo+'.git',commit],check=True)
  subprocess.run(['git','-C',str(dest),'checkout','-q','--detach','FETCH_HEAD'],check=True)
 actual=subprocess.check_output(['git','-C',str(dest),'rev-parse','HEAD'],text=True).strip()
 if actual!=commit:raise RuntimeError('Wrong cached input: '+name)
# Apply the checked-in font allocation protocol to the pinned stb checkout.
patch=pathlib.Path(__file__).resolve().parents[2]/'cmake/patches/stb-truetype-allocation.patch'
if patch.exists():
 check=subprocess.run(['git','-C',str(out/'stb'),'apply','--check',str(patch)],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
 if check.returncode==0:subprocess.run(['git','-C',str(out/'stb'),'apply',str(patch)],check=True)
 else:subprocess.run(['git','-C',str(out/'stb'),'apply','--reverse','--check',str(patch)],check=True)
subprocess.run(['bash',str(out/'catalog/bundle.sh'),str(out/'catalog.cmake')],check=True)
settings={'CATALOG_BOOTSTRAP_URL':(out/'catalog.cmake').as_uri(),'CATALOG_BOOTSTRAP_UPDATE':'NEVER','CATALOG_DEFAULT_REPO':str(out/'recipes'),'CATALOG_CACHE_DIR':str(out/'cache'),'CATALOG_NON_INTERACTIVE':'ON'}
for name in ['stb_image','stb_vorbis','stb_truetype','dr_libs','tsf','dtc','sol2']:
 settings['CATALOG_SOURCE_DIR_'+name]=str(out/('stb' if name.startswith('stb_') else name))
(out/'settings.cmake').write_text(''.join('set('+k+' "'+v+'" CACHE STRING "Locked console input" FORCE)\n' for k,v in settings.items()))
(out/'INPUTS.json').write_text(json.dumps(pins,indent=2)+'\n')
