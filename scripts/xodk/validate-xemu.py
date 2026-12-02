#!/usr/bin/env python3
"""Capture an isolated 64 MiB composite guest; screenshots require manual review."""
import argparse,pathlib,subprocess,json,socket,time,os,shutil,re
from PIL import Image
p=argparse.ArgumentParser();p.add_argument('--iso',required=True);p.add_argument('--output',required=True);p.add_argument('--bios',default=os.environ.get('XEMU_BIOS'));p.add_argument('--gdb-port',type=int);p.add_argument('--seconds',type=int,default=25);p.add_argument('--bootrom',default=os.environ.get('XEMU_BOOTROM'));p.add_argument('--hdd',default=os.environ.get('XEMU_HDD'));p.add_argument('--eeprom',default=os.environ.get('XEMU_EEPROM'));a=p.parse_args()
for field in ['bios','bootrom','hdd','eeprom']:
 if not getattr(a,field):p.error('--'+field+' or XEMU_'+field.upper()+' is required')
out=pathlib.Path(a.output).resolve();out.mkdir(parents=True,exist_ok=True)
if not(out/'eeprom.bin').exists():shutil.copy2(a.eeprom,out/'eeprom.bin')
files={'bootrom_path':str(pathlib.Path(a.bootrom).resolve()),'flashrom_path':str(pathlib.Path(a.bios).resolve()),'hdd_path':str(pathlib.Path(a.hdd).resolve()),'eeprom_path':str(out/'eeprom.bin'),'dvd_path':str(pathlib.Path(a.iso).resolve())}
config='[general]\nshow_welcome = false\n[sys]\nmem_limit = "64"\navpack = "composite"\n[sys.files]\n'+''.join(k+' = '+json.dumps(v)+'\n' for k,v in files.items())+'\n[net]\nenable = true\nbackend = "nat"\n'
(out/'xemu.toml').write_text(config)
qmp=out/'qmp.sock'
if qmp.exists():raise RuntimeError('Refusing to reuse an existing QMP socket')
cmd=['xemu','-config_path',str(out/'xemu.toml'),'-snapshot','-qmp',f'unix:{qmp},server=on,wait=off','-serial','file:'+str(out/'serial.log')]
if a.gdb_port:cmd += ['-S','-gdb',f'tcp:127.0.0.1:{a.gdb_port}']
with (out/'xemu.log').open('w') as log:
 proc=subprocess.Popen(cmd,env=dict(os.environ,SDL_VIDEODRIVER='offscreen'),stdout=log,stderr=subprocess.STDOUT)
 try:
  time.sleep(a.seconds)
  s=socket.socket(socket.AF_UNIX);s.settimeout(5);s.connect(str(qmp));f=s.makefile('rwb',buffering=0);f.readline()
  def command(c):
   f.write((json.dumps(c)+'\n').encode())
   while True:
    r=json.loads(f.readline())
    if 'event' not in r:return r
  command({'execute':'qmp_capabilities'})
  def monitor(text):return command({'execute':'human-monitor-command','arguments':{'command-line':text}})
  r=monitor('xp /1wx 0xfd600800');address=re.search(r': (0x[0-9a-f]+)',r['return']).group(1)
  dump=monitor(f'pmemsave {address} 0x12c000 "{out}/framebuffer.bin"')
  (out/'capture.json').write_text(json.dumps({'command':cmd,'address':address,'dump':dump,'registers':monitor('info registers')},indent=2)+'\n')
  Image.frombytes('RGBA',(640,480),(out/'framebuffer.bin').read_bytes(),'raw','BGRA').convert('RGB').save(out/'framebuffer.png')
  command({'execute':'quit'})
 finally:
  if proc.poll() is None:proc.terminate()
  proc.wait(timeout=10)
print(out/'framebuffer.png')
