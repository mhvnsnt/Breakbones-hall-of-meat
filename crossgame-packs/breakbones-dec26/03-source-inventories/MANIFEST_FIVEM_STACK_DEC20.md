# FiveM open-source systems stack — pull manifest, Dec 20, 2026

Location: `~/workspace/fivem-pull-dec20/stack/` (shallow `--depth 1`
single-branch clones, no submodules, nothing built or run, no third-party
code committed into show repos — manifest + wiring doc only).
Core citizenfx stack already pulled by parallel lane in
`~/workspace/fivem-pull-dec20/tools/` (citizenfx/fivem, txAdmin,
txAdmin-recipes, cfx-server-data; see docs/FIVEM_GTA5_WIRING_DEC20.md
God Molecule PR #88 / so-real PR #12).

Verified Dec 20, 2026 via GitHub API (repo, license SPDX, default branch,
HEAD commit) and LICENSE file text in each clone.

| Local dir | Repo (exact) | Branch | HEAD commit | Size on disk | License (exact) |
| --- | --- | --- | --- | --- | --- |
| ox_lib__overextended-ox | overextended/ox (ox_lib renamed/redirects here) | main | 7c496276d67143b61a575618d5ab52863ee24768 | 7.4MB | LGPL-3.0 |
| oxmysql | overextended/oxmysql | main | 29dd142d817181e759cf66d495d1e7cd8d2f3d9f | 0.5MB | LGPL-3.0 |
| ox_target | overextended/ox_target | main | 986d4d67e35216e633b7f97cd4c6cf65b4968d0b | 0.1MB | MIT, © 2022 Overextended |
| ox_inventory | overextended/ox_inventory | main | 770e5b177a4a44d12cee872c00e79b25e81f3ac1 | 5.8MB | GPL-3.0 |
| qbx_core | Qbox-project/qbx_core | main | 5e43f63e9cf484549074ced8fee470520d4973d7 | 1.4MB | GPL-3.0 |
| qb-core | qbcore-fivem/qb-core (qbcore-framework redirects here) | main | 9b3cddcce93e5e12cbcf6b47b866b687d32ac7bf | 0.8MB | GPL-3.0 |
| esx_core | esx-framework/esx_core (esx-legacy redirects here; ESX Legacy core resources) | main | 03c3fc7cf41c91663d24b55b7989bc12e39ebc98 | 9.4MB | No top-level LICENSE; 18 per-resource LICENSE files under [core]/, GPL-3.0 (© 2022-2026 ESX Framework). GitHub SPDX: NOASSERTION. |
| pma-voice | AvarianKnight/pma-voice | main | 6c9d96ed7a02e30912f1a0ce92629bf9afbbca8c | 1.4MB | MIT, © 2021 Dillon Skaggs |
| txAdmin | citizenfx/txAdmin | master | 139a1649537ef800075e0428e40328e185e82378 | 8.6MB | MIT, © 2019-2025 Take-Two Interactive Software, Inc. (same HEAD as tools/txAdmin) |
| bob74_ipl | Bob74/bob74_ipl | master | 037dd6c71f6894be771e9343008223d7a3305d79 | 10.0MB | MIT, © 2024 Bob74 |
| vMenu | TomGrobbe/vMenu | main | e9e1acbe49a1b6e6b97a82b1c08cd23c244689d1 | 12.9MB | GPL-3.0-or-later (LICENSE.md SPDX-License-Identifier; GitHub SPDX NOASSERTION) |

Total stack on disk: ~58MB of files (70MB with .git). All 11 requested
systems pulled, none failed. Renames noted exactly: ox_lib -> overextended/ox,
qbcore-framework/qb-core -> qbcore-fivem/qb-core,
esx-framework/esx-legacy -> esx-framework/esx_core.

fxmanifest.lua counts in clones: bob74_ipl 1, esx_core 18, ox_inventory 1,
ox_target 1, pma-voice 1, qb-core 1, qbx_core 1, txAdmin 1, vMenu 2;
overextended/ox and oxmysql ship build/release artifacts (no fxmanifest
at repo root in source form — use their release builds when wiring a server).

## Workspace readable-GTA audit, Dec 20, 2026

Scanned 344,305 files under ~/workspace (skipping .hatch-browser, .git,
node_modules, .tools) for *.rpf, *.rpf9, GTA5.exe, GTA5_Enhanced.exe,
PlayGTAV.exe, x64*.rpf.

Result: 1 hit, 0 readable GTA archives.
- Only hit: fivem-pull-dec20/tools/fivem/data/client/citizen/streaming_surrogate.rpf, 0 bytes — empty placeholder in citizenfx/fivem source, not a GTA V/VI archive.
- 0 .rpf9, 0 GTA5.exe, 0 x64*.rpf. No readable own-copy GTA V/VI install held.

Exact unlock: own GTA V PC copy (Steam/Epic/Rockstar) reachable headless
(SteamCMD if owned on Steam), or GTA+ library (paid, owner money word).
Xbox copies are encrypted XVC, not readable; GTA V left Game Pass
Apr 2026; FiveM supplies systems/pipeline, not game files. On unlock:
CodeWalker/rpfd/HikariHopper (already pulled) export local-only,
game-derived exports never committed.
