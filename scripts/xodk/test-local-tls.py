#!/usr/bin/env python3
import os,argparse
import pathlib,datetime,ssl,socket,threading,subprocess,time
from cryptography import x509
from cryptography.x509.oid import NameOID
from cryptography.hazmat.primitives import hashes,serialization
from cryptography.hazmat.primitives.asymmetric import ec
p=argparse.ArgumentParser();p.add_argument('--sdk',default=os.environ.get('XODK_TEST_ROOT'));p.add_argument('--llvm',default=os.environ.get('XODK_LLVM'));a=p.parse_args()
if not a.sdk or not a.llvm:p.error('--sdk and --llvm are required (or XODK_TEST_ROOT/XODK_LLVM)')
root=pathlib.Path(__file__).resolve().parents[2];out=root/'build/tls-local';out.mkdir(exist_ok=True)
key=ec.generate_private_key(ec.SECP256R1());name=x509.Name([x509.NameAttribute(NameOID.COMMON_NAME,'localhost')])
cert=(x509.CertificateBuilder().subject_name(name).issuer_name(name).public_key(key.public_key()).serial_number(1).not_valid_before(datetime.datetime(2020,1,1)).not_valid_after(datetime.datetime(2040,1,1)).add_extension(x509.SubjectAlternativeName([x509.DNSName('localhost')]),False).add_extension(x509.BasicConstraints(ca=True,path_length=None),True).sign(key,hashes.SHA256()))
(out/'ca.pem').write_bytes(cert.public_bytes(serialization.Encoding.PEM));(out/'key.pem').write_bytes(key.private_bytes(serialization.Encoding.PEM,serialization.PrivateFormat.PKCS8,serialization.NoEncryption()))
(out/'entropy.bin').write_bytes(os.urandom(64));(out/'entropy.bin').chmod(0o600)
subprocess.run(['cmake','-S',str(root/'tests/xodk-tls'),'-B',str(root/'build/tls-probe'),'-DCMAKE_TOOLCHAIN_FILE='+str(root/'cmake/xodk-toolchain.cmake'),'-DXODK_ROOT='+str(pathlib.Path(a.sdk).resolve()),'-DSE_XODK_ALLOW_TEST_ENTROPY=ON','-DXODK_LLVM='+str(pathlib.Path(a.llvm).resolve())],check=True)
subprocess.run(['cmake','--build',str(root/'build/tls-probe'),'-j2'],check=True)
ctx=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER);ctx.load_cert_chain(out/'ca.pem',out/'key.pem')
listener=socket.socket();listener.setsockopt(socket.SOL_SOCKET,socket.SO_REUSEADDR,1);listener.bind(('0.0.0.0',18743));listener.listen();listener.settimeout(40)
def serve():
 try:
  for i in range(2):
   conn,_=listener.accept();conn.settimeout(8)
   try:
    with ctx.wrap_socket(conn,server_side=True) as tls:
     if i==0:
      assert tls.recv(4)==b'ping';tls.sendall(b'ready');time.sleep(.5);tls.sendall(b'later');tls.recv(1)
   except (OSError,ssl.SSLError):pass
 finally:listener.close()
t=threading.Thread(target=serve,daemon=True);t.start()
subprocess.run(['python3',str(root/'scripts/xodk/validate-xemu.py'),'--iso',str(root/'build/tls-probe/probe.iso'),'--output',str(root/'build/xemu-tls-emulator-entropy'),'--seconds','30'],check=True)
t.join(2)
