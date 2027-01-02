# Build — Android APK

Target: `build/apk/flatout2.apk` for arm64 phones (Vulkan, Android 8+).

Complete [prerequisites-arch.md](prerequisites-arch.md) (including Android SDK/NDK) and run **regen** once as in [build-linux.md](build-linux.md) (`tools/regen.sh` + `tools/regen_extra.sh`). The same generated C is linked into `libmain.so`.

## 1. Android native dependencies

The Makefile links against prebuilt libraries:

```text
~/flatout2-re-data/android-deps/arm64-v8a/
  include/
  lib/libSDL2.so
  lib/libdxvk_d3d9.so
```

Optional Adreno Turnip stack:

```text
~/flatout2-re-data/android-turnip/
  include/
  lib/libadrenotools.a
  lib/libvulkan_freedreno.so
  ...
```

### Where the build scripts live

Upstream documents:

```text
android/build-deps.sh    # SDL2, DXVK (Android), etc.
android/build-turnip.sh  # Turnip + adrenotools
```

Those scripts are **not shipped in this repository** (they live on the author’s machine / in sibling ports such as [proto-re](https://github.com/VinTeRuS/proto-re) / [spore-re](https://github.com/VinTeRuS/spore-re)). Options:

1. Copy `android/build-deps.sh` (and patches) from a VinTeRuS port that still has them and adapt paths; or  
2. Obtain a ready `android-deps/arm64-v8a` tree from the author / Telegram; or  
3. Cross-build SDL2 + DXVK Native for `aarch64-linux-android26` yourself with the NDK and install into the layout above.

`android/build-apk.sh` also needs **SDL2 Java sources** (default):

```text
~/proto-re-data/android-deps-src/SDL2/android-project/app/src/main/java/org/libsdl/app/
```

Clone SDL2 2.x and point `SDL_SRC` at it if needed:

```bash
export SDL_SRC=/path/to/SDL2
```

## 2. Build `libmain.so`

```bash
export ANDROID_HOME=${ANDROID_HOME:-$HOME/Android/Sdk}
export NDK=${NDK:-$ANDROID_HOME/ndk/28.2.13676358}

make -C src/native -j"$(nproc)" \
  PLATFORM=android \
  ABI=arm64-v8a \
  NDK="$NDK" \
  DEPS="$HOME/flatout2-re-data/android-deps/arm64-v8a"

# → build/android/arm64-v8a/libmain.so
# → build/android/arm64-v8a/libturnipprobe.so   (if Turnip deps present)
```

### Older phones (ARMv8.0)

```bash
make -C src/native -j"$(nproc)" \
  PLATFORM=android ABI=arm64-v8a \
  ARM_ARCH=armv8-a \
  OUT=../../build/android/arm64-v8a-v80 \
  NDK="$NDK" \
  DEPS="$HOME/flatout2-re-data/android-deps/arm64-v8a"
```

`build-apk.sh` packages this as `libmain_v80.so` next to the v8.2 build when present.

### Other knobs

| Variable | Default | Meaning |
|----------|---------|---------|
| `ABI` | `arm64-v8a` | Also `x86_64` for emulators |
| `TSO` | `1` | x86-like memory ordering on arm64 |
| `TURNIP` | `~/flatout2-re-data/android-turnip` | Enables adrenotools link if libs exist |
| `PGO` | empty | `gen` / `use` for profile-guided builds |

## 3. Package the APK

```bash
export ANDROID_HOME=$HOME/Android/Sdk
export SDL_SRC=${SDL_SRC:-$HOME/proto-re-data/android-deps-src/SDL2}
export DEPS_ROOT=${DEPS_ROOT:-$HOME/flatout2-re-data/android-deps}

# Needs: javac (JDK 17), d8/aapt2/zipalign/apksigner from build-tools 36.0.0
android/build-apk.sh arm64-v8a
# → build/apk/flatout2.apk
```

Install:

```bash
adb install -r build/apk/flatout2.apk
```

## 4. On-device game data

Same as the README install section:

1. Copy the full FlatOut 2 folder to the phone as `FlatOut 2/` (or under `Android/data/com.flatout2re.game/files/game/`).
2. Create `extra/d3dx9_30.dll` inside that folder.
3. Open the app → **Check again**.

## 5. End-to-end checklist (CachyOS)

```bash
# one-time
# ... pacman packages + SDK/NDK + DXVK desktop (for sanity) + android-deps + SDL2 sources ...

cd /path/to/flatout2-re
export FO2RE_EXE="/path/to/FlatOut2.exe"
tools/regen.sh && tools/regen_extra.sh

make -C src/native -j"$(nproc)" PLATFORM=android ABI=arm64-v8a
android/build-apk.sh arm64-v8a
adb install -r build/apk/flatout2.apk
```

## Troubleshooting

| Symptom | Things to check |
|---------|-----------------|
| `clang++: command not found` | `NDK` path; host tag `linux-x86_64` under the NDK |
| undefined reference to SDL/DXVK | `DEPS` / `android-deps/arm64-v8a/lib` contents |
| `build-apk.sh` missing Java SDL classes | `SDL_SRC` points at an SDL2 tree with `android-project/.../org/libsdl/app` |
| `aapt2` / `d8` not found | `build-tools;36.0.0` and `platforms;android-35` installed |
| APK installs but setup fails | Game folder + `extra/d3dx9_30.dll`; storage permission |
| LAN broken, Online OK | Expected until own-IP fix is in your build; no room connected for real Wi‑Fi LAN |

## Note on Mac hosts

This guide is for **Linux**. The Makefile hardcodes `linux-x86_64` NDK tools. On macOS you would need `darwin-arm64` / `darwin-x86_64` path fixes in `src/native/Makefile` and `android/build-apk.sh`; prefer building the APK on CachyOS/Arch or a Linux VM.
