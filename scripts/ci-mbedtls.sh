#!/bin/sh
# Build a host mbedTLS with the options timps needs (DTLS-SRTP, threading),
# as thingino's package does. Usage: scripts/ci-mbedtls.sh <prefix> [tarball]
# Without a tarball it downloads the release and checks its SHA-256.
set -eu

VER=3.6.7
SHA=a7e8bcbec0e6f761b4af24f25677626b35f762f68eef79c08677a363212d11f6
URL=https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-$VER/mbedtls-$VER.tar.bz2

PREFIX=${1:?usage: $0 <prefix> [tarball]}
TARBALL=${2:-}
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

if [ -z "$TARBALL" ]; then
	TARBALL=$WORK/mbedtls-$VER.tar.bz2
	curl -fsSL -o "$TARBALL" "$URL"
fi
echo "$SHA  $TARBALL" | sha256sum -c -

tar -xjf "$TARBALL" -C "$WORK"
cd "$WORK/mbedtls-$VER"
for opt in MBEDTLS_SSL_DTLS_SRTP MBEDTLS_THREADING_C MBEDTLS_THREADING_PTHREAD; do
	python3 scripts/config.py set "$opt"
done
cmake -S . -B build -DENABLE_TESTING=OFF -DENABLE_PROGRAMS=OFF \
	-DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$PREFIX" \
	-DCMAKE_INSTALL_LIBDIR=lib >/dev/null
cmake --build build -j"$(nproc)" >/dev/null
cmake --install build >/dev/null
echo "mbedTLS $VER installed in $PREFIX"
