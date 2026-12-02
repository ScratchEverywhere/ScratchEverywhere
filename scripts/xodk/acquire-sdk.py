#!/usr/bin/env python3
"""Acquire official pinned XODK/LLVM and build only the production timeout extension."""
import argparse,pathlib,subprocess,urllib.request,hashlib,zipfile,tarfile,os
p=argparse.ArgumentParser();p.add_argument('--output',required=True);a=p.parse_args()
out=pathlib.Path(a.output).resolve();out.mkdir(parents=True,exist_ok=True)
def download(name,url,sha):
 f=out/name
 if not f.exists():
  with urllib.request.urlopen(url,timeout=120) as src, f.open('wb') as dst:
   import shutil;shutil.copyfileobj(src,dst)
 if hashlib.sha256(f.read_bytes()).hexdigest()!=sha:raise RuntimeError('Invalid checksum: '+str(f))
 return f
sdkzip=download('xodk.zip','https://github.com/kooscode/xodk/releases/download/v0.1.3/xodk_v0.1.3_linux_x86_64.zip','83595f0e0199fa6b42e41b764486c247b932122cbba8d2d1a22e1e796fce49f1')
if not (out/'official').exists():
 with zipfile.ZipFile(sdkzip) as z:
  z.extractall(out/'official')
  for info in z.infolist():
   path=out/'official'/info.filename
   if path.is_file() and info.external_attr>>16:os.chmod(path,info.external_attr>>16)
llvm=download('llvm.tar.xz','https://github.com/llvm/llvm-project/releases/download/llvmorg-21.1.8/LLVM-21.1.8-Linux-X64.tar.xz','b3b7f2801d15d50736acea3c73982994d025b01c2f035b91ae3b49d1b575732b')
if not (out/'llvm').exists():
 (out/'llvm').mkdir()
 with tarfile.open(llvm) as t:
  # The official archive has one leading directory.
  for member in t.getmembers():
   parts=pathlib.PurePosixPath(member.name).parts
   if len(parts)>1:
    member.name=str(pathlib.PurePosixPath(*parts[1:]));t.extract(member,out/'llvm',filter='data')
for name,repo,commit in [('source','kooscode/xodk','2df93fdfee59cebdd8bd8b043d60eb8066aee16b'),('mbedtls','Mbed-TLS/mbedtls','82e69999f91126589a28b70dd75b69fbcabe2711')]:
 dest=out/name
 if not dest.exists():
  subprocess.run(['git','init','-q',str(dest)],check=True);subprocess.run(['git','-C',str(dest),'fetch','--depth=1','https://github.com/'+repo+'.git',commit],check=True);subprocess.run(['git','-C',str(dest),'checkout','-q','--detach','FETCH_HEAD'],check=True)
 if subprocess.check_output(['git','-C',str(dest),'rev-parse','HEAD'],text=True).strip()!=commit:raise RuntimeError('Wrong pinned source: '+name)
official=list((out/'official').glob('**/xodk.mk'))
if len(official)!=1:raise RuntimeError('Unexpected SDK layout')
subprocess.run(['python3',str(pathlib.Path(__file__).with_name('build-sdk-timeout.py')),'--source',str(out/'source'),'--mbedtls',str(out/'mbedtls'),'--sdk',str(official[0].parent),'--llvm',str(out/'llvm'),'--output',str(out/'production')],check=True)
