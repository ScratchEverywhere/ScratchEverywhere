#!/usr/bin/env python3
"""Build the approved v0.1.3 TLS timeout extension without changing either SDK input."""
import argparse, pathlib, subprocess, shutil, hashlib, os, json
p=argparse.ArgumentParser();p.add_argument('--mbedtls',required=True);p.add_argument('--source',required=True);p.add_argument('--sdk',required=True);p.add_argument('--llvm',required=True);p.add_argument('--output',required=True);a=p.parse_args()
src=pathlib.Path(a.source).resolve();sdk=pathlib.Path(a.sdk).resolve();out=pathlib.Path(a.output).resolve();llvm=pathlib.Path(a.llvm).resolve()
assert subprocess.check_output(['git','-C',str(src),'rev-parse','HEAD'],text=True).strip()=='2df93fdfee59cebdd8bd8b043d60eb8066aee16b'
assert subprocess.check_output(['git','-C',str(pathlib.Path(a.mbedtls).resolve()),'rev-parse','HEAD'],text=True).strip()=='82e69999f91126589a28b70dd75b69fbcabe2711'
assert hashlib.sha256((sdk/'lib/libxodk.a').read_bytes()).hexdigest()=='bb41edd31ab2c2e144caa86a454687a100f515c211941f72109e26244b3f8fda'
assert sdk!=out and src!=out
shutil.copytree(sdk,out,dirs_exist_ok=True)
header=out/'include/xodk/network/tls.hpp';h=header.read_text();h=h.replace('// Sends all of data;', '// Changes subsequent read/write waits; 0 means the minimum 1 ms poll.\n// One thread uses a connection at a time, including this call.\n[[nodiscard]] Result SetTimeout(Connection &connection, std::chrono::milliseconds timeout);\n\n// Sends all of data;',1);header.write_text(h)
s=(src/'src/network/tls/connection.cpp').read_text();needle='// --- Transfers';assert needle in s
extension='''Result SetTimeout(Connection &connection, std::chrono::milliseconds timeout)
{
    auto *state = ConnectionAccess::StateOf(connection);
    if (!state) return Result::CLOSED;
    auto ms = timeout.count();
    if (ms < 0 || ms > 2147483647) return Result::INVALID_ARGUMENT;
    state->timeoutMilliseconds = ms == 0 ? 1 : static_cast<int>(ms);
    mbedtls_ssl_conf_read_timeout(&state->config, static_cast<uint32_t>(state->timeoutMilliseconds));
    return Result::SUCCESS;
}

'''
s=s.replace(needle,extension+needle,1)
build=out/'timeout-extension';build.mkdir(exist_ok=True);cpp=build/'connection.cpp';cpp.write_text(s)
env=dict(os.environ,XODK_LLVM=str(llvm))
cmd=[str(out/'bin/xodk-c++'),'-I'+str(src/'src'),'-isystem',str(src/'src/runtime/win32/include'),'-isystem',str(pathlib.Path(a.mbedtls).resolve()/'include'),'-I'+str(src/'make/mbedtls'),'-DMBEDTLS_CONFIG_FILE="xodk_mbedtls_config.h"','-c',str(cpp),'-o',str(build/'connection.cpp.o')]
print(' '.join(cmd),flush=True);subprocess.run(cmd,env=env,check=True)
ar=str(llvm/'bin/llvm-ar');subprocess.run([ar,'d',str(out/'lib/libxodk.a'),'connection.cpp.o'],check=True);subprocess.run([ar,'r',str(out/'lib/libxodk.a'),str(build/'connection.cpp.o')],check=True)
meta={'base_commit':'2df93fdfee59cebdd8bd8b043d60eb8066aee16b','patch':'public TLS SetTimeout; no other SDK objects replaced','libxodk_sha256':hashlib.sha256((out/'lib/libxodk.a').read_bytes()).hexdigest()}
(out/'SE-TIMEOUT-EXTENSION.json').write_text(json.dumps(meta,indent=2)+'\n');print(meta)
