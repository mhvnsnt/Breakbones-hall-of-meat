# Config and localization (coalesced ini data)

UE3 keeps `config` and `localized` class default object properties in ini files.
On the Xbox 360 the cooked game packs them into one `Coalesced_<LANG>.bin` per
language. `src/core/config.cpp` reads that container and applies the values to
the CDOs between the defaults and the level objects (`instantiate_all`'s
`after_defaults` callback); `src/host/amr_config.cpp` is the report tool.

## Container format, as found in the game's files

Inspection was read-only on the user's own disc data:
`AliceGame/CookedXenon/Coalesced_INT.bin` (607,042 bytes), plus the DEU/ESN/FRA/
ITA/JPN variants. Evidence:

* bytes 0..3 are `00 00 00 6e` = 110, the file count, as a **big-endian int32**
  (little-endian would read 0x6e000000);
* bytes 4..7 are `ff ff ff d2` = -46, an FString length; -46 means 45 UTF-16 code
  units plus the terminator, which is exactly
  `..\..\AliceGame\Config\AliceControlLayout.ini` (45 characters);
* the code units that follow are `2e 00 2e 00 5c 00 ...`, i.e. **UTF-16 little
  endian**. This mixed order is the Xenon archive quirk: the length/loop int32s
  are byte-swapped, the `TCHAR` payload is not;
* parsing the whole file with the layout below consumes exactly 607,042 bytes in
  all six language files (no padding, no trailer);
* every string in the INT file is UTF-16 (9,099 negative lengths, 12 empty
  strings, 0 ANSI); the reader also accepts positive lengths as ANSI;
* repeated keys really occur (`[Engine.PlayerInput] Bindings` appears 114 times),
  so the container is an ordered list, not a map.

Layout (all int32 big-endian, all strings FString with a big-endian int32 length;
negative length = UTF-16LE code units, positive = ANSI bytes):

```
int32 file_count
file_count x {
    FString path
    int32   section_count
    section_count x {
        FString name
        int32   key_count
        key_count x { FString key, FString value }
    }
}
```

Measured contents:

| container | files | sections | keys | `;` comment keys | localization files |
| --- | --- | --- | --- | --- | --- |
| Coalesced_INT.bin | 110 | 217 | 4,360 | 32 | 104 (`*.int`) |
| Coalesced_DEU.bin | 112 | 221 | 4,344 | 32 | 106 (`*.deu`) |
| Coalesced_JPN.bin | 114 | 224 | 4,345 | 32 | 108 (`*.jpn`) |

The other languages pack their localization entries as `<Package>.<lang>`
(`Engine.deu`, `Engine.jpn`, ...) instead of `Engine.int`; the lookup only uses
the stem, so the same code reads any language container.

### Files and sections

Each of the six config files is an ordinary UE3 ini:

| file | sections | keys |
| --- | --- | --- |
| `..\..\AliceGame\Config\AliceControlLayout.ini` | 2 | 58 |
| `..\..\AliceGame\Config\AlicePickup.ini` | 6 | 17 |
| `..\..\AliceGame\Config\AliceWeapon.ini` | 33 | 404 |
| `..\..\AliceGame\Config\Xe-AliceEngine.ini` | 70 | 853 |
| `..\..\AliceGame\Config\Xe-AliceGame.ini` | 21 | 306 |
| `..\..\AliceGame\Config\Xe-AliceInput.ini` | 12 | 408 |

Each file also ends with an `[IniVersion]` section (cook metadata, ignored).
Config sections are named `[Package.ClassName]` (`[Engine.GameInfo]`,
`[AliceGame.AlicePlayerController]`, `[AliceGame.AliceWeapon]`), exactly the
class path. Localization sections are named `[ClassName]` only (`[GameInfo]`,
`[FailedConnect]`, `[HUD]`) inside the package's own `.int` file.

### Key syntax found

The cooked values are already merged, so most keys are plain `Key = value`:

* `Key = 16`, `Key = 32000` — ints, decimal, optional sign;
* `Key = +1.0`, `Key = -750.0`, `Key = 0.250000` — floats, frequently with a
  leading `+`;
* `Key = TRUE`, `Key = false`, `Key = 1` — bools, any case;
* `Key = "hello, world (x)"` — quoted strings (quotes only when needed);
* `Key = (Amount=7,Label="x")` — structs, recursively parenthesised; nested
  arrays use `((A=1),(A=2))`;
* `Key = AliceGame.AliceGameInfo` — a class path held as text
  (`GameInfo.DefaultGameType` is a `StrProperty` in this build); object-typed
  values would use the same `Path`/`Class'Path'` text;
* `Key = ArcheType_AliceLondon` — names, enum values (for `ByteProperty`);
* `Key[n] = ...` — one element of a static array (`DamageMultiplierArray[3]`) or
  of a dynamic array (`ArcheTypeNames[17]`, 333 such keys);
* the same key repeated — a dynamic array's elements in order (`Bindings`,
  `KeyBindArray1`);
* `;Key = value` — a source comment that the cooker kept as data (32 in INT);
  dropped at load and counted;
* `+Key = value` — one surviving append operator (`[Engine.OnlineSubsystem]
  +NamedInterfaceDefs`); treated as an append. `-` lines are ignored, `.` is
  append, `!` clears.

## Mapping rules

**config_name -> file.** `Class::config_name` holds the ini name (`Game`,
`Engine`, `Input`, `Weapon`, `Pickup`, `ControlLayout`, ...). The file is found by
stem: an exact match first, then the shortest stem that ends with the name, over
`*.ini` files only. So `Game` -> `Xe-AliceGame.ini`, `Engine` ->
`Xe-AliceEngine.ini`, `Weapon` -> `AliceWeapon.ini`. The `Xe-`/`Alice` prefixes
come from the console cook; no `Game.ini`/`Engine.ini` exists in the container.
126 of the 352 config classes name a file that is not cooked at all (`Editor` 67
classes, `UI` 51, `Web` 3, `Playlist` 3, `Camera` 2); they are counted as
"without a file" and skipped.

**Class -> section.** `[<owning package>.<class name>]` in that file, matched
case-insensitively. A class reads the file of its *own* `config_name` even for
properties declared in a superclass, which is what UE3's `LoadConfig` does.

**Property -> key.** The property name is the key. A `CPF_Localized` property is
skipped by the config pass and takes its value from the localization pass, which
looks up `[<class name>]` in `<owning package>.<language>`; static-array and
dynamic-array localized properties use the same `Key`/`Key[n]`/repeated-key rules
(`[FailedConnect] FailMessage[0..3]` in `Engine.int`).

**Value -> property.** Text import implemented in `config.cpp`:

| kind | accepted text |
| --- | --- |
| Int | decimal, optional sign, also `0x` hex |
| Float | `strtod`, so `+2.5`, `-750.0`, `1e3` |
| Bool | `true/false`, `1/0`, `yes/no`, `on/off`, any case |
| Byte | a value name of the property's Enum, else a number 0..255 |
| Name | quoted or bare identifier; empty = `None` |
| Str | quoted (with `\"`, `\\`, `\n`, `\t`, `\r`) or bare; surrounding blanks trimmed |
| Object/Class/Component/Interface | `Path`, `"Path"`, `Class'Path'`; `None` or empty = null; a path the linker cannot resolve becomes `None` and is counted |
| Struct | `(Member=Value,...)`, recursive; members the text omits keep their cooked defaults; a struct element of an array starts from its `ScriptStruct` defaults |
| Array | repeated keys keep order and are appended after clearing the array once; `Key[n]` writes element *n* of a dynamic array (other elements keep the CDO value); for a static array `Key[n]` picks the element, unnamed elements keep their value; `(a,b,c)` is accepted as a whole list, `((A=1),(A=2))` as a list of structs |

`None` for an object path and a leading `+` on a float are both seen in the
data. Values that cannot be parsed are counted and reported grouped by reason
with one example (`amr_config`); the CDO keeps its previous value.

## Inheritance rule

UE3 constructs a class default object from its superclass's CDO — which by then
has already been through `LoadConfig` — then applies the class's own tagged
properties, then the class's own config section. This runtime instantiates every
CDO first and applies config afterwards, so the order is rebuilt with snapshots:

1. classes are visited super-first (by superclass depth);
2. for every property a superclass applied from its section, a record
   `(from = superclass pre-config value, to = superclass post-config value)` is
   carried down the chain;
3. a class whose own section did not set the property takes `to` **if its own
   value still equals `from`** — i.e. if the class did not change the default in
   its package. A subclass that did change it keeps its own value, which is what
   UE3 produces (its tagged default is applied after the superclass copy). A key
   whose text failed to import counts as "not set", so the class keeps/ inherits
   the previous value;
4. a class's own section always wins, and its value becomes the record for its
   own subclasses.

So a class reads its own section and, for every key it does not set, inherits the
value its superclass's config produced — not the superclass's raw package value.
On the game data this copies 735 config values down and 113 localized ones.

## Measured result on Coalesced_INT.bin

With `Core Engine GameFramework IpDrv GFxUI Kynapse AliceGame Chapter1_L1_P
Chapter1_L1_Doctor_Ins` (9 packages, 86,984 objects, 2,429 class default objects):

```
config pass: 2429 classes, 352 with config properties, 66 with a section, 126 without a file
  properties applied 540, inherited from a superclass 735, no value 963
localized pass: 220 classes, applied 75, inherited 113, no value 174
  import failures 0, object paths not found 0, unknown keys 94
  ini sections: 71 name a loaded class, 67 do not
properties whose value the config pass changed: 113 of 2600 checked
```

* 0 import failures: every key that names a property imports. By value kind:
  `ArrayProperty` 402, `StrProperty` 286, `FloatProperty` 278, `IntProperty` 121,
  `BoolProperty` 38, `ByteProperty` 16, `StructProperty` 12, `NameProperty` 5
  (the 402 array values are mostly the 114 input bindings and other per-element
  keys). No `ObjectProperty`/`ClassProperty` key exists in this container, so the
  object-path importer is only covered by the unit test.
* The cooked CDOs already carry most config values (the cooker merged them), so
  only 113 of 2,600 config/localized properties change. Examples:
  `Engine.OnlineSubsystem.NamedInterfaceDefs` empty -> one
  `RecentPlayersList` entry (the `+` key), `Engine.PhysicsLOD...` values from 0,
  and the localized strings: the packages in `amr-data/packages` are Italian
  cooked, so `Engine.GameInfo.DefaultPlayerName` goes `Giocatore` -> `Player`
  and `Engine.AccessControl.*` switch to English. That also proves the
  localization path: before the pass, no config-applied English text exists.
* The 94 unknown keys are stale ini entries: `[Engine.GameInfo] DefaultGame`,
  `DefaultServerGame` and `PlayerControllerClassName` have no property in this
  engine build (the class has `DefaultGameType`, a `StrProperty`), and sections
  such as `[AliceGame.AlicePawn]` or `[AliceGame.DollGirlProjectile]` name
  classes whose current properties are not `config`.
* The 67 unmatched ini sections are engine-only pseudo sections (`[URL]`,
  `[TextureStreaming]`, `[SystemSettings]`, `[IniVersion]` excluded), native-only
  classes that packages never export (`Core.System`, `Engine.StreamingMovies`,
  `IpDrv.TcpNetDriver`), editor classes (`[UnrealEd.*]`) and old class names
  (`[AliceGame.AliceWeapon]`; the class is `AliceGame.AliceGameWeapon`).

Spot checks (value after the pass / ini text): `Engine.GameInfo.MaxPlayers` 16
(`16`), `GameDifficulty` 1 (`+1.0`), `DefaultGameType`
`AliceGame.AliceGameInfo`; `AliceGame.AliceGameInfo.MaxMemoriesNum` 100,
`ChapterSnoutNum[0]` 14, `DamageMultiplierArray[3]` 3 (`3.0`),
`DLCContent[0]` `(DLCName="Alice 1",PS3UnlockFile="ALICE1_UNLOCK.EDAT")`;
`Engine.WorldInfo.DefaultGravityZ` -750 (`-750.0`), `MaxPhysicsSubsteps` 10,
`DefaultAmbientZoneSettings.bIsWorldInfo` true (struct member import) — the
"world default game type" is not a `WorldInfo` property in this build:
`WorldInfo.Game` is the runtime instance (null here) and
`GameTypesSupportedOnThisMap` is empty, while the class path lives in
`GameInfo.DefaultGameType`;
`Engine.PlayerInput.Bindings` 114 entries, first `Fire = "Button bFire |
StartFire | OnRelease StopFire"`.

## Tests and commands

`apply_config(Linker&, const ConfigDb& game_ini, const ConfigDb& loc)` takes two
databases because a caller may keep them apart; one coalesced container holds
both the `.ini` and the language files, so `amr_config` passes the same db twice.

`tests/unit/test_config.cpp` builds synthetic coalesced blobs in the byte order
found here (big-endian ints, UTF-16LE strings, plus one ANSI string) and
synthetic v690 packages with `pkg_builder.h`; it covers parsing (including
truncated/trailing/malformed containers), `config_name` -> file mapping, every
property kind's import, repeated-key arrays, `Key[n]` on a static and on a
dynamic array (gaps keep the CDO value), a whole `(a,b,c)` list, a list of struct
literals, structs, comments and operators, localized loading from the package's
language file, and the super-first inheritance rule (including a subclass with
its own package default).

```
cmake -S . -B build/cfg -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build/cfg
./build/cfg/amr_unit_tests
./build/cfg/amr_config <packages dir> <Coalesced_INT.bin> [--dump Section]
```

## Known gaps

* Config is applied in the instantiation's defaults-only window: the CDOs and
  ScriptStruct defaults exist, then `apply_config` runs, then archetypes and
  level objects are built (`instantiate_all`'s `after_defaults` callback).
  This is the engine's construct-then-LoadConfig order. Measured on the first
  level (`amr_config`): 90 level actors, 18,812 property values checked, 0
  changed - the cooked level saves the values that the ini would change, or
  their pre-config value already equals the ini value. The order itself is
  covered by `config_applies_before_level_objects` (synthetic package).
* Strings are narrowed to 8-bit (see `docs/KNOWN_DIVERGENCES.md`), so non-Latin
  localization text (JPN) becomes `?`; Latin-1 accents survive as raw bytes.
* Only `Int/Float/Bool/Byte/Name/Str/Object/Class/Struct/Array` have text
  importers. `Map` and `Delegate` values have no cooked instances; delegates are
  parsed but untested against real data.
* `DefaultGame`, `DefaultServerGame` and `PlayerControllerClassName` from the
  ini have no matching properties in this engine build; the game instead reads
  `DefaultGameType`. The tool reports them rather than guessing.
