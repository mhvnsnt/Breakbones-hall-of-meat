# Chapter 1 UI oracle

The oracle runs cooked GFx AVM1 bytecode headlessly on a host with Python 3.9 or later. It takes the owner's extracted `GFxMovieInfo.RawData` files. The release inventory includes HUD, inGameMenu, weaponFound, the Chapter 1 chalkboards, weapons, titlePlayerMenu and their script libraries. The 52-opcode subset includes `End`. The loader checks the bytecode before replay. Sprite timelines, frame labels, imported symbols, key listeners and the original ActionScript tween library drive the callbacks.

## Run a scenario

Use the host extractor described in [UI.md](UI.md) to obtain the original RawData. Copy [vorpal_purchase.json](../tools/ui_oracle/vorpal_purchase.json) outside the checkout and edit its three movie paths to point to those payloads. Movie paths are relative to the scenario file. Keep the movie names used by `imports` and `events`.

```sh
python3 -B tools/ui_oracle/oracle.py replay /path/to/scenario.json > oracle.jsonl
python3 -B tools/ui_oracle/oracle.py audit /path/to/owner-payloads/HUD.gfx /path/to/owner-payloads/weapons.gfx
```

- `movies` maps asset aliases to payload paths. `imports` maps the exact cooked URLs in those payloads to aliases.
- `responses` supplies ExternalInterface results by callback name. An argument-sensitive result uses `{"$cases":[{"args":[0,2],"return":100}],"$default":300}`. Missing results are AVM1 `undefined`. Optional `variables` supplies initial globals, such as localized text. Optional `seed` initializes the xorshift32 generator and defaults to 1.
- `events` uses nondecreasing `tick` values. Give each movie instance its own `movie` ID. Use `open` with the `asset` alias, `invoke` with a root `method` and optional `args`, `key` with `edge` (`down` or `up`) and GFx `code`, `respond` with updated `responses`, or `close`. `end_tick` is inclusive. Route keys to the focused instance in the scenario.
- Each line contains `tick`, `movie`, `channel`, `name` and typed `args`. An FSCommand has one string argument, including an empty string. `undefined`, nonfinite numbers and opaque references have tagged JSON representations. Calls to the UnrealScript fixture, including queries, appear in execution order. Use `--diagnostics` to see unresolved AVM calls on stderr.

## Clock and Chapter 1 findings

A movie runs frame one at local tick zero. Script time is `floor(local_tick * 1000 / 30)` integer milliseconds. Compute it from the tick index so the fractional remainder carries across ticks. Tick 14 exposes 466 ms, tick 15 exposes 500 ms. At each subsequent tick the player processes pending local movie loads, due timers in creation order, timeline advancement and `onEnterFrame`. The scenario then injects events for that tick in file order. Repeating timers fire at most once per tick. The five easing transcendentals use fixed-precision deterministic implementations. Property tables preserve insertion order and enumeration exposes eligible names from the stack in reverse order.

- weaponFound installs its listener at tick 15 when `found` runs at tick zero. Accepted key-up emits `onClose("")` immediately. The slide calls `close(true)` 15 ticks later. The trace preserves the Boolean that the lab writes as `close(1)`.
- VorpalBlade and ClockBombCombat use key-up. Enter (13) advances a multipage board or closes its final page. Escape (27) closes from any page. ShrinkSense and AimingSwitch use key-down in the cooked movies. Their entrance and close gates still use the authored 0.5-second tweens.
- For the Vorpal purchase vector the host returns level **1**, a balance of **120**, and a cost of **100** for `getWeaponUpgradeXp(0, 2)`. The movie emits **`upgradeWeapon(0, 2)`**, then **`setTeethNumber(20)`**. The cost and opening balance are fixture inputs. The native rule uses the game's own cost query and computes the resulting level and remaining balance. After Escape from the selection screen, the movie emits `pauseGame(false)`, `onWeaponTutorialClose("")`, then `finishFirstWeaponUpgrade()`.

## Compare with a native controller

Drive both controllers with the same scenario, including input edges, clock, game-state responses and movie identity. Serialize callbacks from the native controller using the same JSON Lines fields. Keep their order within each tick. The comparator accepts equivalent JSON number spellings and checks Boolean and numeric arguments as separate types.

```sh
python3 -B tools/ui_oracle/oracle.py compare oracle.jsonl native.jsonl
```

Set `AMR_UI_ORACLE_PAYLOADS` to the owner's extracted assets and `AMR_UI_ORACLE_EXCHANGE` to the lab exchange directory at host CMake configure time to enable the retail tests. The TV-0028 runner verifies payload hashes using the lab manifest and uses the lab's Kismet links at the host boundary. Run `ctest --test-dir build/host -R '^ui_(native|oracle)_' --output-on-failure`. Vita CMake configurations omit the tool and both tests.

## Limits

The oracle models the script-visible display list. Graphics, hit testing, audio playback, text layout and arbitrary Flash content are outside its scope. Text metrics use authored bounds, font imports are skipped, and presentation APIs include property-only stubs. The scenario owns the UnrealScript responses, Kismet receiver effects, focus and capture. The trace records emitted callbacks before those effects take place. TV-0028 checks host-side progression with fixtures for those effects. The fixed clock is a replay convention. Retail wall-clock timing, native trace parity, natural-tape parity and device cost require separate measurement.
