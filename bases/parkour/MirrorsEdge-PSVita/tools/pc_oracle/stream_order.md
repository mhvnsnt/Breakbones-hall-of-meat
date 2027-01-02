# Flight streaming recorder

Use the [guarded launcher](README.md) with the normal x86 build and a
dedicated data directory. No change to the launcher, guard or injected
process setup is needed. The recorder is opt-in. In PowerShell, for example,
set the two paths to an existing private PC oracle data directory and its
output directory. Then run from this directory.

```powershell
$env:ORACLE_STREAM_ORDER = '1'
python -X utf8 launch.py --data $data --tape "$out\early.tape" --out "$out\early.csv" --map 'Escape_p?LoadCheckpoint=After_Office?Game=TdGame.TdSPStoryGame?AllowCPSaving=FALSE' --hz 30 --timeout 100
python -X utf8 stream_report.py "$out\early.log"
Remove-Item Env:ORACLE_STREAM_ORDER
```

The example tape uses two triggers, with a ten-second interval between
placements. For the late crossing, change 300 to 390. Double tick counts
when switching to 60 Hz. Each run starts from the indicated checkpoint.

```
ticks settle 30
put chase 979 1534 12754 0
ticks chase 300
put soft 10560 28288 3264 0
ticks soft 650
```

The ordinary press and release operations now accept `use`, mapped to
the PC game's XboxTypeS_A. Entering a volume and pressing a button use the
same recorder paths as the movement tapes. No streaming action is invoked
directly. Keep all tapes, saves, captures and traces outside source control.

## Interpreting results

* Read records from the log adjacent to the movement CSV. `n` is the observed
  event order. `engine` counts engine ticks. `world` starts with the first
  observed WorldInfo.TimeSeconds and advances when that clock changes.
  `t` is that clock in seconds. Neither ordinal is a frame count since map creation.
* The GOG build and the three action entries are checked before observation.
  Input and output impulses use reflected offsets and bit masks. The second
  input's bit is read by Activated at array base + 0x2c. Since the first
  impulse is at +0x0c, input links are 0x20 apart. The post-activation
  unload flag provides an independent check. The report maps the persistent
  package's numbered instance names to one-based export IDs.
* Each Update record samples the shared countdown before and after the
  original call and includes the actual result. Finished is the impulse
  on the first output after Deactivated. An incomplete action is pending.
* Pre and post records are the first observed PreBeginPlay and PostBeginPlay
  script dispatches per package from a sample of eight actor classes.
  Level-loaded records observe SeqEvent_LevelLoaded activation. An absent
  record is not proof that no actor or sequence started.
* LoadedLevel and bIsVisible are sampled at engine tick boundaries and at
  the instrumented callbacks. Each change is the first observation of a
  new value. The renderer is disabled. A visibility flag cannot establish
  when a pixel was shown.
* See the [Flight comparison](../../docs/ME_FLIGHT_PC_ORDER.md) for the
  capture matrix, exclusions and evidence limits.
