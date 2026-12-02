#!/usr/bin/env python3
"""Drive ordinary SB3 load/reload/menu transitions with a debugger, not binary patches.

This verifies the loader/lifecycle, not controller button input. Only short
12-byte libc++ strings with validated empty/SSO layout are written.
"""
import pathlib,subprocess,time,json,socket,re,os
from PIL import Image
import argparse
p=argparse.ArgumentParser();p.add_argument('--output',default='build/xemu-app-lifecycle-04');p.add_argument('--build',default='build/xodk-app');p.add_argument('--sdk',default='build/xodk-sdk');a=p.parse_args()
root=pathlib.Path(__file__).resolve().parents[2];out=(root/a.output).resolve();out.mkdir(parents=True,exist_ok=True)
app=(root/a.build).resolve();sdk=(root/a.sdk).resolve()
import shutil
project=pathlib.Path('/home/mikedev/ScratchEverywhere/build/xbox360-release-validation-kit/projects/Look Effects Test.sb3')
staging=out/'title';shutil.copytree(app/'xbox',staging)
for name in ['p.sb3','q.sb3']:shutil.copy2(project,staging/name)
subprocess.run([str(sdk/'bin/extract-xiso'),'-c',str(staging),str(out/'lifecycle.iso')],check=True)
log=(out/'launcher.log').open('w');proc=subprocess.Popen(['python3',str(root/'scripts/xodk/validate-xemu.py'),'--iso',str(out/'lifecycle.iso'),'--output',str(out/'guest'),'--seconds','58','--gdb-port','12432'],stdout=log,stderr=subprocess.STDOUT)
time.sleep(2)
def gdb(name,path,mode="startup"):
 code='''set pagination off
set confirm off
set architecture i386
file %s
target remote 127.0.0.1:12432
break %s
continue
python
s=gdb.parse_and_eval("Unzip::filePath")
a=int(s.address)
assert int(s.type.sizeof)==12
old=bytes(gdb.selected_inferior().read_memory(a,12))
assert not(old[0]&1), "Refusing to overwrite a heap string"
v=%r
assert len(v)<=10
gdb.selected_inferior().write_memory(a,bytes([len(v)*2])+v+bytes(11-len(v)))
end
%s
delete breakpoints
detach
quit
'''%(app/'scratch-xbox-symbols.elf',{'startup':'Unzip::load','stop':'Renderer_Xbox::endFrame','load':'MenuManager::render'}[mode],path.encode(), 'set variable Scratch::shouldStop = true' if mode=='stop' else ('call MenuManager::loadProject()' if mode=='load' else ''))
 p=out/(name+'.gdb');p.write_text(code)
 with (out/(name+'.log')).open('w') as f:subprocess.run(['gdb','-q','-batch','-x',str(p)],stdout=f,stderr=subprocess.STDOUT,timeout=30,check=True)
def capture(name):
 s=socket.socket(socket.AF_UNIX);s.settimeout(5);s.connect(str(out/'guest/qmp.sock'));f=s.makefile('rwb',buffering=0);f.readline()
 def c(x):
  f.write((json.dumps(x)+'\n').encode())
  while True:
   r=json.loads(f.readline())
   if 'event'not in r:return r
 c({'execute':'qmp_capabilities'})
 def monitor(text):return c({'execute':'human-monitor-command','arguments':{'command-line':text}})
 result=monitor('xp /1wx 0xfd600800');a=re.search(r': (0x[0-9a-f]+)',result['return']).group(1)
 monitor(f'pmemsave {a} 0x12c000 "{out}/{name}.bin"')
 Image.frombytes('RGBA',(640,480),(out/(name+'.bin')).read_bytes(),'raw','BGRA').convert('RGB').save(out/(name+'.png'));s.close()
gdb('first-load','D:\\p.sb3');time.sleep(10);capture('first-load')
gdb('first-return','', 'stop');time.sleep(5);capture('first-return')
gdb('reload','D:\\q.sb3','load');time.sleep(10);capture('reload')
gdb('return-menu','', 'stop');time.sleep(5);capture('return-menu')
proc.wait(timeout=30);log.close();print(out)
