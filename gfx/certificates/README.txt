Xbox 360 TLS trust store

mozilla_ca_bundle.pem is shipped unchanged from the official XODK v0.1.3
Linux release, whose ZIP SHA-256 is:
83595f0e0199fa6b42e41b764486c247b932122cbba8d2d1a22e1e796fce49f1
https://github.com/kooscode/xodk/releases/tag/v0.1.3

Mozilla certificate data extracted by curl as of 2026-11-05. Source and
extraction details are in the PEM header. License: MPL-2.0.txt beside it.
Updates: https://curl.se/docs/caextract.html

Deploy this directory under game:/romfs/certificates/. The Xbox 360 TLS
backend rejects missing/invalid trust stores and checks certificate chains,
hostnames and validity dates. Set the console clock correctly. No insecure
fallback is enabled. HTTP remains plaintext; use HTTPS when available.
