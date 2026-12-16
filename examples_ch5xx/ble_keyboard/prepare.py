"""Pin P-256, preserve upstream notices, adapt only the build directory."""
from hashlib import sha256
from pathlib import Path
import subprocess

root=Path(__file__).resolve().parent/"runs"
tree=root/"crypto-src"
dest=root/"p256"
dest.mkdir(parents=True,exist_ok=True)
if not tree.exists():
    subprocess.run(["git","-c","core.autocrlf=false","clone","--depth=1","--branch","tf-psa-crypto-1.0.0",
                    "https://github.com/Mbed-TLS/TF-PSA-Crypto.git",tree],check=True)
for suffix,digest in (("c","f546b6e993e268dd2fa464c68b740f708498d480c1f74aa1bbda518d1f7bb770"),
                      ("h","ae61836d9e8083177e25168df7e35f77a65c5e3443ca0980053863ca07e334d0")):
    name="p256-m."+suffix
    data=(tree/"drivers/p256-m/p256-m"/name).read_bytes()
    if sha256(data).hexdigest()!=digest:
        raise ValueError(f"{name} hash mismatch")
    if suffix=="c":
        data=data.replace(b'#include "mbedtls/platform_util.h"\n#include "psa/crypto.h"',b'''
/* Local adaptation for the keyboard. Yield to radio while computing the shared secret. */
#define MBEDTLS_PSA_P256M_DRIVER_ENABLED
extern void service_radio(void);
extern int psa_generate_random(unsigned char *, size_t);
static void mbedtls_platform_zeroize(void *p,size_t n) {
    volatile unsigned char *b=p;
    while (n--) *b++=0;
}''')
        multiply=b'    uint32_t m_prime = mod->ni;'
        if data.count(multiply)!=1:
            raise ValueError("unexpected P256-M source")
        data=data.replace(multiply,b'    service_radio();\n'+multiply)
    (dest/name).write_bytes(data)
