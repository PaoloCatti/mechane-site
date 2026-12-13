#!/bin/sh
# OPC UA's C code (slice A5): open62541 and Mbed TLS, from pinned sources.
#   sh scripts/open62541.sh            build the test server into .tools/ (CI does), if missing
#   sh scripts/open62541.sh vendor     regenerate the C sources the app compiles, in Packages/MechaneKit/Vendor
#   sh scripts/open62541.sh check      check that the vendored sources are what the pinned sources give
#   sh scripts/open62541.sh path       print the test server's path
# open62541 is generated as two files (its "amalgamation") with encryption through Mbed TLS. Both libraries ship in
# the Mac app (docs/licences). The test server is ours, in scripts/opcua-test-server, and does not ship.
set -eu
cd "$(dirname "$0")/.."
ROOT="$PWD"
TOOLS="$ROOT/.tools"
SERVER="$TOOLS/opcua/mechane-opcua-test-server"
VENDOR="$ROOT/Packages/MechaneKit/Vendor"
MODE="${1:-server}"
if [ "$MODE" = "path" ]; then echo "$SERVER"; exit 0; fi

OPEN62541_VERSION=1.5.9
OPEN62541_SHA=610aa4db6d4d1a818be128b2889369df3acb9e769aaa18dcc6f4f97e6fbdc9a7  # GitHub's tag archive, 25/10/2026
MBEDTLS_VERSION=3.6.7
MBEDTLS_SHA=a7e8bcbec0e6f761b4af24f25677626b35f762f68eef79c08677a363212d11f6    # Mbed TLS's published SHA-256

sh scripts/test-broker.sh > /dev/null  # for CMake
CMAKE="$TOOLS/build/cmake-4.4.4-macos-universal/CMake.app/Contents/bin/cmake"
JOBS=$(sysctl -n hw.ncpu)
mkdir -p "$TOOLS/downloads" "$TOOLS/build" "$TOOLS/opcua"

fetch() { # $1 file, $2 URL, $3 SHA-256
    file="$TOOLS/downloads/$1"
    [ -f "$file" ] || curl -fsSL -o "$file" "$2"
    echo "$3  $file" | shasum -a 256 -c - > /dev/null || { echo "$1 does not match its pinned SHA-256." >&2; exit 1; }
}
fetch "open62541-$OPEN62541_VERSION.tar.gz" \
    "https://github.com/open62541/open62541/archive/refs/tags/v$OPEN62541_VERSION.tar.gz" "$OPEN62541_SHA"
fetch "mbedtls-$MBEDTLS_VERSION.tar.bz2" \
    "https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-$MBEDTLS_VERSION/mbedtls-$MBEDTLS_VERSION.tar.bz2" "$MBEDTLS_SHA"

O62="$TOOLS/build/open62541-$OPEN62541_VERSION"
MTLS="$TOOLS/build/mbedtls-$MBEDTLS_VERSION"
[ -d "$O62" ] || tar -xzf "$TOOLS/downloads/open62541-$OPEN62541_VERSION.tar.gz" -C "$TOOLS/build"
[ -d "$MTLS" ] || tar -xjf "$TOOLS/downloads/mbedtls-$MBEDTLS_VERSION.tar.bz2" -C "$TOOLS/build"

# Mbed TLS as static libraries, for the test server and for open62541's configuration.
if [ ! -f "$TOOLS/mbedtls/lib/libmbedtls.a" ]; then
    echo "Building Mbed TLS $MBEDTLS_VERSION..."
    "$CMAKE" -S "$MTLS" -B "$TOOLS/build/mbedtls-build" -DCMAKE_BUILD_TYPE=Release -DENABLE_TESTING=OFF \
        -DENABLE_PROGRAMS=OFF -DCMAKE_INSTALL_PREFIX="$TOOLS/mbedtls" > /dev/null
    "$CMAKE" --build "$TOOLS/build/mbedtls-build" -j"$JOBS" > /dev/null
    "$CMAKE" --install "$TOOLS/build/mbedtls-build" > /dev/null
fi

# open62541's two files: a client and server with subscriptions and encryption through Mbed TLS.
AMALGAMATION="$TOOLS/build/open62541-amalgamation"
# The check generates from scratch, so it proves the vendored files come from the pinned source. It does so in the same
# folder, since open62541's generator writes each source's path, cut by the folder name's length, into a comment.
if [ "$MODE" = "check" ]; then rm -rf "$AMALGAMATION"; fi
if [ ! -f "$AMALGAMATION/open62541.c" ]; then
    echo "Generating open62541 $OPEN62541_VERSION..."
    "$CMAKE" -S "$O62" -B "$AMALGAMATION" -DCMAKE_BUILD_TYPE=Release -DOPEN62541_VERSION="v$OPEN62541_VERSION" \
        -DUA_ENABLE_AMALGAMATION=ON -DUA_ENABLE_ENCRYPTION=MBEDTLS -DUA_ENABLE_SUBSCRIPTIONS=ON \
        -DUA_NAMESPACE_ZERO=REDUCED -DUA_BUILD_EXAMPLES=OFF -DCMAKE_PREFIX_PATH="$TOOLS/mbedtls" \
        -DMBEDTLS_FOLDER_INCLUDE="$TOOLS/mbedtls/include" -DMBEDTLS_FOLDER_LIBRARY="$TOOLS/mbedtls/lib" > /dev/null
    "$CMAKE" --build "$AMALGAMATION" --target open62541-amalgamation > /dev/null
fi

# What the app compiles: the two files of open62541, Mbed TLS's library and headers, each with its licence.
vendor() { # $1 folder to write
    rm -rf "$1/COpen62541" "$1/CMbedTLS"
    mkdir -p "$1/COpen62541/include" "$1/CMbedTLS"
    cp "$AMALGAMATION/open62541.c" "$1/COpen62541/open62541.c"
    cp "$AMALGAMATION/open62541.h" "$1/COpen62541/include/open62541.h"
    cp "$O62/LICENSE" "$1/COpen62541/LICENSE"
    cp "$O62/LICENSE-CC0" "$1/COpen62541/LICENSE-CC0"
    cp -R "$MTLS/library" "$1/CMbedTLS/library"
    cp -R "$MTLS/include" "$1/CMbedTLS/include"
    cp -R "$MTLS/3rdparty" "$1/CMbedTLS/3rdparty"
    cp "$MTLS/LICENSE" "$1/CMbedTLS/LICENSE"
    # Only sources and headers: the library's build files are not needed.
    find "$1/CMbedTLS" -type f ! -name '*.c' ! -name '*.h' ! -name 'LICENSE' -delete
    # Mbed TLS is used only from open62541's C, never from Swift: a small module, so the package does not try to
    # build every header on its own (some are meant only to be included by others).
    cat > "$1/CMbedTLS/include/module.modulemap" <<'MODULE'
module CMbedTLS {
    header "mbedtls/version.h"
    export *
}
MODULE
}
case "$MODE" in
vendor)
    vendor "$VENDOR"
    echo "Vendored open62541 $OPEN62541_VERSION and Mbed TLS $MBEDTLS_VERSION into $VENDOR"
    exit 0
    ;;
check)
    fresh=$(mktemp -d)
    vendor "$fresh"
    diff -rq "$fresh/COpen62541" "$VENDOR/COpen62541" && diff -rq "$fresh/CMbedTLS" "$VENDOR/CMbedTLS" \
        && echo "The vendored C sources are what the pinned sources give."
    rm -rf "$fresh"
    exit 0
    ;;
esac

# The test server: ours, compiled against the same two files and Mbed TLS.
if [ ! -x "$SERVER" ] || [ "$ROOT/scripts/opcua-test-server/server.c" -nt "$SERVER" ]; then
    echo "Building the OPC UA test server..."
    clang -O1 -w -D_DARWIN_C_SOURCE=1 -DUA_FLOAT_LITTLE_ENDIAN=1 -I"$AMALGAMATION" -I"$TOOLS/mbedtls/include" \
        "$AMALGAMATION/open62541.c" "$ROOT/scripts/opcua-test-server/server.c" \
        "$TOOLS/mbedtls/lib/libmbedtls.a" "$TOOLS/mbedtls/lib/libmbedx509.a" "$TOOLS/mbedtls/lib/libmbedcrypto.a" \
        -o "$SERVER"
fi
echo "The OPC UA test server is built: $SERVER"
