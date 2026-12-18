#!/bin/bash
# tools/package.sh <out dir> [<openxr_loader.dll>]: the release zips - Windows x64, Linux x64, Linux arm64 - and their
# sha256 list. Builds with zig (ZIG=<path>, default zig): Linux against glibc 2.34 (runs on any newer distro, and inside
# the games' own bundled libraries), Windows against UCRT (as the games' Windows build). The Windows zip carries Khronos'
# official OpenXR loader (openxr_loader_windows-<ver>.zip from github.com/KhronosGroup/OpenXR-SDK-Source releases, x64/bin).
set -euo pipefail
OUT=$(realpath -m "$1"); DLL=${2:-}
cd "$(dirname "$0")/.."
ZIG=${ZIG:-zig}
V=$(sed -n 's/^#define LEGENDSVR_VERSION "\(.*\)".*/\1/p' src/vrmod.h)
SRCS=$(sed -n 's/^build\/libvrmod.so: //p' Makefile | tr ' ' '\n' | grep '\.c$' | tr '\n' ' ')
CF="-O2 -g0 -std=gnu11 -fPIC -Iinclude ${WININC:--idirafter /usr/include} -DXR_USE_GRAPHICS_API_VULKAN -DXR_NO_PROTOTYPES"
mkdir -p "$OUT" build/pkg
make -s windows arm64 ZIG="$ZIG" ${WININC:+WININC="$WININC"}
make -s build-arm64/stub/libvulkan.so ZIG="$ZIG" ${WININC:+WININC="$WININC"}
# Linux x64 against glibc 2.34 (a stub libvulkan as for arm64: the machine's own is used)
mkdir -p build/pkg/x64stub
tail -n +3 tools/vulkan-1.def | sed 's/.*/void &(void) {}/' > build/pkg/x64stub/vk.c
"$ZIG" cc -target x86_64-linux-gnu.2.34 -shared -o build/pkg/x64stub/libvulkan.so build/pkg/x64stub/vk.c -Wl,-soname,libvulkan.so.1
"$ZIG" cc -target x86_64-linux-gnu.2.34 -march=x86_64 $CF -shared -o build/pkg/liblegendsvr-x64.so $SRCS -Lbuild/pkg/x64stub -lvulkan -lpthread -lm -ldl
docs() {  # <dir>: the docs beside the plugin, in plugins/legendsvr/
    mkdir -p "$1"
    cp README.md CHANGELOG.md LICENSE docs/INSTALL.md docs/THIRD-PARTY.md "$1/"
    sed -n '/^static const char k_template\[\] =/,/;$/p' src/config.c | sed '1d' | sed -e 's/^ *"//' -e 's/\\n"[;]*$//' \
        -e "s/\" LEGENDSVR_VERSION \"/$V/" -e 's/\\"/"/g' > "$1/legendsvr.ini.example"
}
pack() {  # <name> <files staged in build/pkg/<name>>
    (cd "build/pkg/$1" && rm -f "$OUT/$1.zip" && zip -qr -X "$OUT/$1.zip" .)
    echo "$OUT/$1.zip"
}
W=LegendsVR-v$V-windows-x64; rm -rf build/pkg/$W; mkdir -p build/pkg/$W/plugins
cp build/win/legendsvr.dll build/pkg/$W/plugins/
docs build/pkg/$W/plugins/legendsvr
if [ -n "$DLL" ]; then
    cp "$DLL" build/pkg/$W/plugins/legendsvr/openxr_loader.dll
    cat > build/pkg/$W/plugins/legendsvr/openxr_loader-NOTICE.txt <<'EOF'
openxr_loader.dll: the Khronos OpenXR loader, unmodified, from the official release openxr_loader_windows (KhronosGroup/
OpenXR-SDK-Source on GitHub). Copyright The Khronos Group Inc. and contributors; Apache License 2.0
(https://www.apache.org/licenses/LICENSE-2.0). LegendsVR opens it at run time to reach your OpenXR runtime.
EOF
fi
pack $W
L=LegendsVR-v$V-linux-x86_64; rm -rf build/pkg/$L; mkdir -p build/pkg/$L/plugins
cp build/pkg/liblegendsvr-x64.so build/pkg/$L/plugins/liblegendsvr.so
docs build/pkg/$L/plugins/legendsvr
pack $L
A=LegendsVR-v$V-linux-arm64; rm -rf build/pkg/$A; mkdir -p build/pkg/$A/plugins
cp build-arm64/libvrmod.so build/pkg/$A/plugins/liblegendsvr.so
docs build/pkg/$A/plugins/legendsvr
pack $A
(cd "$OUT" && sha256sum LegendsVR-v$V-*.zip > LegendsVR-v$V-sha256.txt && cat LegendsVR-v$V-sha256.txt)
