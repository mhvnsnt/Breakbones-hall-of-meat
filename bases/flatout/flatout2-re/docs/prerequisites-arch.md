# Prerequisites on Arch Linux / CachyOS

These steps assume a fresh CachyOS or Arch system. Package names are the same on both (`pacman`).

## 1. Base toolchain

```bash
sudo pacman -S --needed \
  base-devel git gcc make cmake meson ninja \
  python python-pip python-capstone \
  sdl2 zlib \
  vulkan-headers vulkan-icd-loader glslang \
  jdk17-openjdk unzip zip wget curl
```

Optional but useful:

```bash
sudo pacman -S --needed wine wine-mono   # convenient path for FlatOut2.exe under ~/.wine
# GPU ICD (pick yours):
sudo pacman -S --needed vulkan-radeon      # AMD
# sudo pacman -S --needed nvidia-utils     # NVIDIA
# sudo pacman -S --needed vulkan-intel     # Intel
```

Python PE helper (not always packaged):

```bash
pip install --user pefile
# or:  pacman -S python-pefile   # if available in your repos / AUR
```

Verify:

```bash
python3 -c "import capstone, pefile; print('ok')"
gcc --version
pkg-config --modversion sdl2
```

## 2. Game files (GOG 2.1.0.9)

1. Install FlatOut 2 from GOG (Wine or a Windows box).
2. Confirm the exe hash:

```bash
sha256sum "/path/to/FlatOut 2/FlatOut2.exe"
# expected: 612c6c45d6e675b11751fedb3a11d7674fa381cda1921ec852073464c3d5ba20
```

3. Default path expected by the recompiler config:

```text
~/.wine/drive_c/GOG Games/FlatOut 2/FlatOut2.exe
```

Override anytime:

```bash
export FO2RE_EXE="/absolute/path/to/FlatOut2.exe"
```

4. Copy Microsoft’s `d3dx9_30.dll` (DirectX 9.0c / SysWOW64) for the extra image and for runtime:

```bash
mkdir -p ~/flatout2-re-data/extra
cp /path/to/d3dx9_30.dll ~/flatout2-re-data/extra/
```

(`FO2RE_EXTRA_DIR` can point elsewhere.)

## 3. Recompiler (`third_party/recompkit`)

This fork vendors VinTeRuS’s **x86recomp** as `third_party/recompkit` (`recomp/recomp.py` + `runtime/`).

You should already have:

```bash
test -f third_party/recompkit/recomp/recomp.py && echo ok
test -f third_party/recompkit/runtime/runtime.h && echo ok
```

If the tree still has a broken symlink to `/home/vinterus/recompkit`, replace it with the copy from [VinTeRuS/spore-re](https://github.com/VinTeRuS/spore-re) `third_party/x86recomp/` (map `tools/` → `recomp/`).

## 4. DXVK Native (desktop Linux)

The host links **DXVK Native** (D3D9 → Vulkan as `libdxvk_d3d9.so`), not the Wine DLL pack.

Default path in the Makefile:

```text
~/flatout2-re-data/deps/dxvk
  include/native/...
  build-native/src/d3d9/libdxvk_d3d9.so
```

Build:

```bash
mkdir -p ~/flatout2-re-data/deps
cd ~/flatout2-re-data/deps
git clone https://github.com/doitsujin/dxvk.git
cd dxvk

meson setup build-native \
  --buildtype release \
  -Denable_d3d9=true \
  -Denable_d3d11=false \
  -Denable_d3d10=false \
  -Denable_dxgi=false \
  -Denable_d3d8=false \
  -Dnative_sdl2=enabled

ninja -C build-native

ls build-native/src/d3d9/libdxvk_d3d9.so
ls include/native/directx
```

Override at build time: `make -C src/native DXVK=$HOME/flatout2-re-data/deps/dxvk`.

When running the game you may need:

```bash
export DXVK_WSI_DRIVER=SDL2
```

## 5. Recommended data layout

```text
~/flatout2-re-data/
  extra/d3dx9_30.dll          # required
  deps/dxvk/                  # DXVK native (desktop)
  android-deps/arm64-v8a/     # SDL2 + DXVK for Android (see build-android.md)
  android-turnip/             # optional Adreno Turnip bits
~/proto-re-data/android-deps-src/SDL2/   # SDL2 sources for Java packaging (build-apk.sh)
```

## 6. Android SDK / NDK (only for APK builds)

Install command-line tools, then:

```bash
mkdir -p ~/Android/Sdk
# Install Android commandlinetools into ~/Android/Sdk/cmdline-tools/latest
export ANDROID_HOME=$HOME/Android/Sdk
export PATH="$ANDROID_HOME/cmdline-tools/latest/bin:$PATH"

sdkmanager --sdk_root="$ANDROID_HOME" \
  "platform-tools" \
  "platforms;android-35" \
  "build-tools;36.0.0" \
  "ndk;28.2.13676358"
```

The Makefile defaults to:

```text
NDK = ~/Android/Sdk/ndk/28.2.13676358
host tag = linux-x86_64
```

Also generate a debug keystore if you do not have one:

```bash
keytool -genkeypair -v -keystore ~/.android/debug.keystore -storepass android \
  -alias androiddebugkey -keypass android -keyalg RSA -keysize 2048 -validity 10000 \
  -dname "CN=Android Debug,O=Android,C=US"
```

Continue with [build-linux.md](build-linux.md) and/or [build-android.md](build-android.md).
