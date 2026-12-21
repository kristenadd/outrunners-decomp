#!/bin/bash
# Name:        build.sh
# Description: builds the game for Android (ports/android) as an APK for 32-bit ARM (armeabi-v7a), with the assets
#              taken out of the player's ROM set inside it (and the U.S.A. and Japan programs' data, when the set has
#              their chips), with the Android SDK's command-line tools (no Gradle)
#
# license:BSD-3-Clause
#
# Usage: ports/android/build.sh [ROM]
#   ROM: the ROM set (MAME's orunners: a .zip or a folder); rom/ by default, as the desktop build
# Needs: the Android SDK (ANDROID_HOME, or ~/Library/Android/sdk) with an NDK, build-tools and a platform, a JDK 17,
# CMake, Ninja and Python 3.10+ (PYTHON). Writes build/android/OutRunners.apk, signed with a key of its own
# (ports/android/debug.keystore, made the first time). The APK holds the game's data from the player's ROM set:
# it is the player's own, not one to hand out.
set -euo pipefail

root=$(cd "$(dirname "$0")/../.." && pwd)
port=$root/ports/android
rom=${1:-$root/rom}
sdk=${ANDROID_HOME:-$HOME/Library/Android/sdk}
ndk=${ANDROID_NDK:-$(ls -d "$sdk"/ndk/* | sort -V | tail -1)}
build_tools=$(ls -d "$sdk"/build-tools/* | sort -V | tail -1)
platform=$(ls -d "$sdk"/platforms/android-* | sort -V | tail -1)/android.jar
java_home=${JAVA_HOME_17:-$(/usr/libexec/java_home -v 17 2>/dev/null || echo "${JAVA_HOME:-}")}
python=${PYTHON:-$(command -v python3.14 || command -v python3.13 || command -v python3.12 || command -v python3.11 \
	|| command -v python3.10 || command -v python3)}
out=$root/build/android
apk_assets=$out/apk_assets
mkdir -p "$out"

# 1. The assets, out of the ROM set (what is missing or out of date)
"$python" "$root/extract_assets.py" --into "$out/assets" "$rom"
# (and the program data of the other regions whose code chips the set has: orunnersu, orunnersj; tools/regions)
PYTHON="$python" "$python" "$root/tools/regions/assets.py" --into "$out/assets" "$rom"
rm -rf "$apk_assets"
mkdir -p "$apk_assets/orunners"
(cd "$out/assets" && find . -type f ! -name '.*' | sed 's|^\./||' | LC_ALL=C sort) > "$out/files.txt"
(cd "$out/assets" && tar cf - -T "$out/files.txt") | (cd "$apk_assets/orunners" && tar xf -)
cp "$out/files.txt" "$apk_assets/orunners/files.txt"
# (the stamp: when it changes, the game copies the assets again when it starts)
(cd "$apk_assets/orunners" && xargs shasum < files.txt | shasum | cut -d' ' -f1) > "$apk_assets/orunners/stamp.txt"

# 2. The game's library, for the cabinet's Cortex-A53 (32-bit: its kernel and userland are)
cmake -S "$root" -B "$out/cmake" -G Ninja \
	-DCMAKE_TOOLCHAIN_FILE="$ndk/build/cmake/android.toolchain.cmake" \
	-DANDROID_ABI=armeabi-v7a -DANDROID_PLATFORM=android-21 -DANDROID_ARM_MODE=${ANDROID_ARM_MODE:-thumb} \
	-DCMAKE_BUILD_TYPE=Release -DCMAKE_C_FLAGS_RELEASE="-O3 -DNDEBUG" -DCMAKE_C_FLAGS="-mcpu=cortex-a53 ${EXTRA_CFLAGS:-}" \
	-DORUNNERS_ROM=/nonexistent -DORUNNERS_REFERENCE_TOOLS=OFF -DORUNNERS_BIN_DIR="$out/bin" >/dev/null
cmake --build "$out/cmake" --target orunners_android orunners_game_headless
mkdir -p "$out/lib/armeabi-v7a"
"$ndk"/toolchains/llvm/prebuilt/*/bin/llvm-strip -o "$out/lib/armeabi-v7a/liborunners.so" "$out/cmake/liborunners.so"

# 3. The activity's Java
rm -rf "$out/classes" "$out/dex"
mkdir -p "$out/classes" "$out/dex"
"$java_home/bin/javac" --release 8 -nowarn -classpath "$platform" -d "$out/classes" \
	$(find "$port/src" -name '*.java') 2>&1 | grep -v 'warning: \[options\]' || true
"$build_tools/d8" --release --min-api 21 --lib "$platform" --output "$out/dex" $(find "$out/classes" -name '*.class')

# 4. The APK: the manifest and the assets, the library and the code, aligned and signed
"$build_tools/aapt2" link -o "$out/base.apk" -I "$platform" --manifest "$port/AndroidManifest.xml" -A "$apk_assets"
cp "$out/base.apk" "$out/unsigned.apk"
(cd "$out/dex" && zip -q -j "$out/unsigned.apk" classes.dex)
(cd "$out" && zip -q -0 "$out/unsigned.apk" lib/armeabi-v7a/liborunners.so)    # (stored: Android maps it as it is)
"$build_tools/zipalign" -f -p 4 "$out/unsigned.apk" "$out/aligned.apk"
keystore=$port/debug.keystore
if [ ! -f "$keystore" ]; then
	"$java_home/bin/keytool" -genkeypair -keystore "$keystore" -storepass android -keypass android \
		-alias outrunners -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=OutRunners" >/dev/null
fi
"$build_tools/apksigner" sign --ks "$keystore" --ks-pass pass:android --key-pass pass:android \
	--out "$out/OutRunners.apk" "$out/aligned.apk"
"$build_tools/apksigner" verify "$out/OutRunners.apk"
echo "Built $out/OutRunners.apk"
