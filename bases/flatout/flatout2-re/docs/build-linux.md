# Build — Linux desktop (`fo2-native`)

Target: native x86-64 Linux binary that runs FlatOut 2 without Wine, using SDL2 + DXVK Native.

Complete [prerequisites-arch.md](prerequisites-arch.md) first (toolchain, game exe, `d3dx9_30.dll`, DXVK native, recompkit).

## 1. Recompile the game to C

From the repository root:

```bash
cd /path/to/flatout2-re

# Point at your exe if it is not under the default Wine GOG path
export FO2RE_EXE="${FO2RE_EXE:-$HOME/.wine/drive_c/GOG Games/FlatOut 2/FlatOut2.exe}"

tools/regen.sh          # FlatOut2.exe → build/recomp/all/
tools/regen_extra.sh    # d3dx9_30.dll @ 0x10000000 → build/recomp/d3dx9_30/
```

Check logs:

```bash
tail -20 build/recomp_all.log
grep -i failed build/recomp_*.log || true
ls build/recomp/all/*.c | wc -l
ls build/recomp/d3dx9_30/*.c | wc -l
```

`regen.sh` must not print `FAILED`. Regeneration needs `re/functions.csv` (already in the repo) and a working `third_party/recompkit`.

Ghidra re-exports (optional, advanced): see `tools/ghidra/` and `tools/entries.sh`.

## 2. Build the host

```bash
make -C src/native -j"$(nproc)"
# → build/native/fo2-native
```

Useful overrides:

| Variable | Default | Meaning |
|----------|---------|---------|
| `DXVK` | `~/flatout2-re-data/deps/dxvk` | DXVK native tree |
| `DXVK_LIB` | `$DXVK/build-native/src/d3d9` | Directory with `libdxvk_d3d9.so` |
| `RECOMP_DIR` | `../../build/recomp/all` | Generated C for the main image |

Clean:

```bash
make -C src/native clean
```

## 3. Run

```bash
export DXVK_WSI_DRIVER=SDL2   # if the window fails to create

./build/native/fo2-native "/path/to/FlatOut 2"
# folder must contain FlatOut2.exe and the .bfs / filesystem data
```

Settings: `fo2re.ini` in the working directory, or environment variables `FO2RE_<KEY>`.

Useful debug env vars:

| Variable | Effect |
|----------|--------|
| `FO2RE_TRACE_NET=1` | Log Winsock / LAN traffic |
| `FO2RE_LAN_IP=a.b.c.d` | Force advertised LAN IPv4 (home Wi‑Fi) |
| `FO2RE_MAC=aa:bb:cc:dd:ee:ff` | Override machine id MAC |
| `FO2RE_WINDOWED=1` | Windowed (also used by headless scripts) |

Headless smoke (Xvfb):

```bash
sudo pacman -S --needed xorg-server-xvfb
tools/run-headless.sh
```

## 4. LAN vs Online (quick reminder)

- **Multiplayer → LAN**: real UDP on your network; no vlan tunnel.
- **Multiplayer → ONLINE**: create/join a room code first; traffic goes through the encrypted virtual LAN (`10.77.x.y`).

See `re/network.md` and `src/native/vlan/SECURITY.md`.

## Troubleshooting

| Symptom | Things to check |
|---------|-----------------|
| `regen.sh` → `FAILED` | `FO2RE_EXE` hash, `capstone`/`pefile`, `third_party/recompkit` present |
| Link error `-ldxvk_d3d9` | DXVK native built; `DXVK_LIB` points at `build-native/src/d3d9` |
| Missing `d3dx9_30` | File in `~/flatout2-re-data/extra/` |
| Black window / no Vulkan | GPU ICD installed; `vulkaninfo` works; `DXVK_WSI_DRIVER=SDL2` |
| LAN peers invisible | No ONLINE room connected; try `FO2RE_TRACE_NET=1` / `FO2RE_LAN_IP` |
