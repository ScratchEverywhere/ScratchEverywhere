#!/usr/bin/env python3
"""Explicit emulator-only SDK. Never use its runtime or seed in a hardware kit."""
import argparse,pathlib,subprocess,shutil,os,json,hashlib
p=argparse.ArgumentParser();p.add_argument('--source',required=True);p.add_argument('--mbedtls',required=True);p.add_argument('--sdk',required=True);p.add_argument('--llvm',required=True);p.add_argument('--output',required=True);a=p.parse_args()
src=pathlib.Path(a.source).resolve();sdk=pathlib.Path(a.sdk).resolve();out=pathlib.Path(a.output).resolve();llvm=pathlib.Path(a.llvm).resolve()
assert src!=out and sdk!=out
assert subprocess.check_output(['git','-C',str(src),'rev-parse','HEAD'],text=True).strip()=='2df93fdfee59cebdd8bd8b043d60eb8066aee16b'
assert subprocess.check_output(['git','-C',str(pathlib.Path(a.mbedtls).resolve()),'rev-parse','HEAD'],text=True).strip()=='82e69999f91126589a28b70dd75b69fbcabe2711'
shutil.copytree(sdk,out,dirs_exist_ok=True)
s=(src/'src/network/tls/random.cpp').read_text();start=s.index('    *produced = 0;',s.index('int CollectTimingJitter('));end=s.index('\n}\n',start)
s=s[:start]+'''    // Explicit test-only build: fresh host CSPRNG bytes from a private test disc.
    // The production SDK retains the original timing-jitter source and health check.
    *produced = 0;
    FILE *file = std::fopen("D:\\\\entropy.bin", "rb");
    if (!file) return MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;
    size_t n = length < 64 ? length : 64;
    *produced = std::fread(output, 1, n, file);
    std::fclose(file);
    return *produced == n ? 0 : MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;'''+s[end:]
b=out/'emulator-only';b.mkdir(exist_ok=True);cpp=b/'random.cpp';cpp.write_text(s)
cmd=[str(out/'bin/xodk-c++'),'-I'+str(src/'src'),'-isystem',str(src/'src/runtime/win32/include'),'-isystem',str(pathlib.Path(a.mbedtls).resolve()/'include'),'-I'+str(src/'make/mbedtls'),'-DMBEDTLS_CONFIG_FILE="xodk_mbedtls_config.h"','-c',str(cpp),'-o',str(b/'random.cpp.o')]
subprocess.run(cmd,env=dict(os.environ,XODK_LLVM=str(llvm)),check=True)
ar=str(llvm/'bin/llvm-ar');subprocess.run([ar,'d',str(out/'lib/libxodk.a'),'random.cpp.o'],check=True);subprocess.run([ar,'r',str(out/'lib/libxodk.a'),str(b/'random.cpp.o')],check=True)
meta=json.loads((out/'SE-TIMEOUT-EXTENSION.json').read_text());meta['libxodk_sha256']=hashlib.sha256((out/'lib/libxodk.a').read_bytes()).hexdigest();meta['emulator_only']=True
(out/'SE-TIMEOUT-EXTENSION.json').write_text(json.dumps(meta,indent=2)+'\n');(out/'SE-EMULATOR-ONLY.json').write_text(json.dumps(meta,indent=2)+'\n')
print('EMULATOR-ONLY SDK:',out)
