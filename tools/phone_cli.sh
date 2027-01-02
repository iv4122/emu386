#!/bin/bash
# Runs the command-line program on the connected phone, for speed and boot checks without the app. For Git Bash on Windows.
#   tools/phone_cli.sh build                  builds it and copies it and the firmware to the phone
#   tools/phone_cli.sh test [PROGRAMS]        builds test_jit too and runs it there, on four cores: compiler against interpreter
#   tools/phone_cli.sh sound FOLDER [SECONDS] starts the image in FOLDER (on the phone, next to the program) in real time and counts gaps
#                                             in the sound. Windows plays its start sound while it still loads the desktop
#   tools/phone_cli.sh speed CORE.ISO [MIN]   starts Tiny Core Linux, which then works for some minutes without a pause: gzip, sort, md5sum,
#                                             find, awk, and many small programs. Shows the speed and the temperature of the battery every 20 s
#   tools/phone_cli.sh push FILE...           copies files next to it
#   tools/phone_cli.sh run ARGUMENTS...       runs it there. The commands come from the standard input
#   tools/phone_cli.sh clean                  removes everything from the phone
set -e
export MSYS_NO_PATHCONV=1
sdk=$(cygpath -m "${ANDROID_HOME:-$LOCALAPPDATA/Android/Sdk}")
adb=$sdk/platform-tools/adb.exe
src=$(dirname "$(dirname "$(cygpath -m "$(realpath "$0")")")")
dir=/data/local/tmp/emu386
verb=$1
shift || true
build() {
    tools=$(ls -d "$sdk"/cmake/* | tail -1)/bin
    ndk=$(ls -d "$sdk"/ndk/* | tail -1)
    out=$src/build/phone-cli
    "$tools/cmake.exe" -S "$src" -B "$out" -G Ninja -DCMAKE_MAKE_PROGRAM="$tools/ninja.exe" -DCMAKE_TOOLCHAIN_FILE="$ndk/build/cmake/android.toolchain.cmake" \
        -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 -DANDROID_STL=c++_static -DCMAKE_BUILD_TYPE=Release > /dev/null
    "$tools/cmake.exe" --build "$out" --target emu386-cli test_jit live_sound
    "$adb" shell mkdir -p $dir/firmware $dir/tmp
    "$adb" push "$out/emu386-cli" "$out/test_jit" "$out/live_sound" $dir/ > /dev/null
    "$adb" push "$src"/firmware/*.bin $dir/firmware/ > /dev/null
    "$adb" shell chmod 755 $dir/emu386-cli $dir/test_jit $dir/live_sound
}
case $verb in
build) build ;;
test)
    build
    n=$((${1:-20000} / 4)) first=$((1 + RANDOM * 100000))
    "$adb" shell "cd $dir/tmp; for k in 0 1 2 3; do (../test_jit $n \$(($first + k * $n)) > test\$k 2>&1; echo \"exit \$?\" >> test\$k) & done; wait; cat test?; ! cat test? | grep -qvE 'all equal|exit 0'" ;;
sound)
    "$adb" shell "cd $dir && TMPDIR=$dir/tmp taskset c0 ./live_sound $1 firmware ${2:-14}" ;;
speed)
    "$adb" push --sync "$(cygpath -m "$1")" $dir/speed.iso > /dev/null
    "$adb" push "$src/tests/linux/speed.sh" $dir/ > /dev/null
    "$adb" shell "cd $dir && TMPDIR=$dir/tmp sh speed.sh $((${2:-10} * 60))" ;;
push)
    for f in "$@"; do "$adb" push "$(cygpath -m "$f")" $dir/ | tail -1; done ;;
run)
    "$adb" shell -T "cd $dir && TMPDIR=$dir/tmp taskset c0 ./emu386-cli $*" ;;   # c0 = the two fast cores
clean)
    "$adb" shell rm -rf $dir ;;
*)
    sed -n 2,12p "$0"; exit 1 ;;
esac
