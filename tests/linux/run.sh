#!/bin/bash
# Never reuse a Kbuild directory across versions of Haya. Kbuild tracks
# the path to the driver, which can stay the same as the compiler changes.
set -euo pipefail

if [[ $# != 1 || ! -x $1/scripts/config ]]; then
    echo "Usage: make linux-smoke LINUX_SRC=/path/to/linux-6.12 [JOBS=4] [LINUX_CONFIG=defconfig]" >&2
    exit 2
fi
root=$(cd -- "$(dirname -- "$0")/../.." && pwd)
src=$(realpath "$1")
jobs=${JOBS:-4}
export LINUX_CONFIG=${LINUX_CONFIG:-tiny}
targets=(bzImage)
images=(arch/x86/boot/bzImage)
compat=()
verify=(--bzimage)
archive=()
boot=(--self)
host=()
case $LINUX_CONFIG in
    tiny) images+=(vmlinux) ;;
    defconfig)
        : "${IA32:=1}"
        targets+=(modules)
        verify+=(--modules)
        boot+=(--kaslr --smp 2 --module) ;;
    *) echo "Expected LINUX_CONFIG=tiny or defconfig" >&2; exit 2 ;;
esac
if [[ -n ${SQLITE_DIR:-} ]]; then
    sqlite=$(realpath "$SQLITE_DIR")
    [[ -f $sqlite/sqlite3.c && -f $sqlite/sqlite3.h ]] || {
        echo "Expected sqlite3.c and sqlite3.h under SQLITE_DIR" >&2
        exit 2
    }
    boot+=(--sqlite --memory 1024 --timeout 600)
else
    if [[ $LINUX_CONFIG == defconfig ]]; then boot+=(--memory 512); fi
    boot+=(--timeout 300)
fi
case ${IA32:-0} in
    1) compat+=(--ia32) ;;
    0) ;;
    *) echo "Expected IA32=0 or IA32=1" >&2; exit 2 ;;
esac
case ${HAYA_HOST:-1} in
    1) export HOSTCC="$root/tools/haya-host"
       verify+=(--host-driver "$HOSTCC") ;;
    0) ;;
    *) echo "Expected HAYA_HOST=0 or HAYA_HOST=1" >&2; exit 2 ;;
esac
if [[ -n ${HOSTCC:-} ]]; then host+=(HOSTCC="$HOSTCC"); fi
[[ $jobs =~ ^[1-9][0-9]*$ ]] || { echo "Expected a positive JOBS count" >&2; exit 2; }
compiler=$(command -v "${HAYA:-$root/haya}") || { echo "Build Haya first" >&2; exit 2; }
for tool in "${QEMU:-qemu-system-x86_64}" "${HAYA_AS:-as}" \
            ld nm readelf make python3 flex bison bc perl; do
    command -v "$tool" >/dev/null || { echo "Missing command: $tool" >&2; exit 2; }
done
mkdir -p "$root/build"
out=$(mktemp -d "$root/build/linux-test.XXXXXXXX")
echo "Linux test directory: $out"
cp -- "$compiler" "$out/haya"
export HAYA="$out/haya" HAYA_HOME= CC="$root/tools/haya-kbuild" LC_ALL=C
export KBUILD_BUILD_TIMESTAMP='2024-11-18 00:00:00 UTC'
export KBUILD_BUILD_USER=haya KBUILD_BUILD_HOST=linux KBUILD_BUILD_VERSION=1
cd "$root"

log() {
    local file=$1
    shift
    local TIMEFORMAT="${file%.log} real=%3R user=%3U sys=%3S"
    { time "$@" >"$out/$file" 2>&1; } 2>>"$out/timing.log" || {
        tail -n 35 "$out/$file" >&2
        echo "See $out/$file" >&2
        return 1
    }
    tail -n 1 "$out/timing.log"
}

# A module can only enter the archive after linking. Snapshot the paired
# guest sources now so a concurrent editor cannot change the guest build.
mkdir -p "$out/guest/tests"
cp -R src rt libm include tools examples "$out/guest/"
cp -R tests/linux "$out/guest/tests/"
if [[ -n ${SQLITE_DIR:-} ]]; then
    mkdir "$out/guest/sqlite"
    cp "$sqlite/sqlite3.c" "$sqlite/sqlite3.h" "$out/guest/sqlite/"
    archive+=(--sqlite-dir "$out/guest/sqlite")
fi
tests/linux/check-adapter
export HAYA_KBUILD_LOG="$out/commands.log"
if [[ ${HAYA_HOST:-1} == 1 ]]; then
    export HAYA_HOST_LOG="$out/host-commands.log"
fi
echo "Configuring x86-64 Linux ($LINUX_CONFIG)"
log configure.log tests/linux/configure "${compat[@]}" "$src" "$out"
echo "Building ${targets[*]} with $jobs jobs"
log build.log make -C "$src" O="$out" ARCH=x86_64 CC="$CC" "${host[@]}" \
    -j"$jobs" --output-sync=target "${targets[@]}"
awk -F'[= ]' '{ total += $3 } END { printf "Clean build (configure + build) real=%.3f\n", total }' \
    "$out/timing.log"
echo "Build warnings: $(grep -ci 'warning:' "$out/build.log" || true) (see $out/build.log)"
python3 tests/linux/verify-build.py "$out" --driver "$CC" "${verify[@]}" | tee "$out/verify.log"
if [[ $LINUX_CONFIG == defconfig ]]; then
    archive+=(--efivarfs "$out/fs/efivarfs/efivarfs.ko")
fi
python3 "$out/guest/tests/linux/initramfs.py" --self "${compat[@]}" "${archive[@]}" "$out/root.cpio"
cp "$out/guest/tests/linux/boot.py" "$out/boot.py"
printf '%s\n' "${boot[@]}" "${compat[@]}" >"$out/boot.args"
for image in "${images[@]}"; do
    echo "Booting $image and rebuilding Haya in QEMU"
    file="boot-${image##*/}.log"
    log "$file" python3 "$out/boot.py" "${boot[@]}" "${compat[@]}" "$out/$image" "$out/root.cpio"
    grep -E 'Linux version |HAYA-|pi\(100000\)|smp: Brought up|Virtual KASLR using' "$out/$file"
done
(cd "$out" && sha256sum haya .config vmlinux arch/x86/boot/bzImage root.cpio boot.py boot.args >SHA256SUMS)
echo "Verified Linux build and guest bootstrap in $out"
