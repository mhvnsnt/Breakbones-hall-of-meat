# SP00 display and audio hooks

`ME_VITA` builds both adapters and `audio_out.cpp`. They are not enabled by
default. No new shader, asset, scene pass, queue or device service is needed.

## Call sites

Include `vita/me_audio_bridge.h` in `me_main.cpp`, `vita/me_hud_gxm.h` in
`scene_app.cpp` and `render.cpp`, and `<memory>` in `scene_app.cpp`. Guard
the added code in the shared scene/renderer files with `#ifdef ME_VITA`.
These are insertions into existing scopes, not a new frame loop.

In `render_sp00`, declare the bridge **after** the `session` unique_ptr. Put
the two checks inside `if (live)`, around the existing `session->prepare`.
The destructor stops output before the world is destroyed, including on
early returns. The bank must match the language passed to `runtime.boot`.

```cpp
amr::vita::MeAudioBridge audio;
if (!audio.init(std::string(root) + "/audio/FRA")) return false;  // before prepare
if (!audio.bind()) return false;                                  // after prepare, before start
```

In `run_scene_app`, declare the two locals after the scene upload, just before
the first `if (options.me_world)` at camera setup. Put the last three lines
inside that branch. `MeWorld` already installs the runtime config on `world`.

```cpp
MeHudGxm overlay;
std::unique_ptr<MeHud> hud;
hud = std::make_unique<MeHud>(*options.me_world->world.game_config(), MeHudLanguage::FRA);
if (!overlay.init(renderer) || !overlay.update(*hud)) return 1;
renderer.me_hud = &overlay;
```

One line **inside** `Renderer::draw_frame`, immediately after `draw_native_ui()`
and before debug text. There is no open GXM scene after `renderer.draw_frame`
returns to the caller. Never submit from there.

```cpp
if (me_hud) draw_calls_ += me_hud->draw_frame(*this);
```

Before the final `renderer.shutdown()` in `run_scene_app` (and any explicit
renderer shutdown that can run after HUD initialization):

```cpp
overlay.shutdown();
```

## Display ownership

- Advance `MeHud` on the game clock. On a visible change (including cue or
  prompt expiry), call `if (!overlay.update(*hud)) return 1;` **after**
  `renderer.wait_previous_frame()` and before `renderer.draw_frame(...)`.
  Do not rebuild for unchanged text or a timer decrement alone. `MeHud::draw`
  creates temporary UTF-32 strings on text changes; `draw_frame` and the raw
  span conversion allocate nothing. The adapter never decodes glyphs itself.
- One mapped, uncached user-memory stream is safe because the renderer retires
  its previous submission even with deferred timing. Updates reject an in-flight
  stream rather than waiting. Shutdown may finish pending GPU reads; the
  renderer and its GXM context must outlive the adapter.
- The bound is 22,686 quads (2,179,072 mapped bytes after page rounding),
  22,686 reserved CPU spans and 60 batch descriptors. No new CDRAM. Only
  consecutive matching colors coalesce; batches rebase onto the renderer's
  512-quad index table. Overflow rejects the list instead of drawing a prefix.
- The native 960x544 display scene uses `tex_v` / `tex_f`, the white texture,
  straight RGBA tint, negative alpha cutoff and the existing source-alpha
  blend program. The debug font and native UI keep their own vertex streams.

## Audio ownership

- The game thread owns one bridge. `init` opens 48 kHz stereo and sets the
  bank directory containing `audio-manifest.txt` and `files/`. `prepare`
  registers audio. `bind` verifies the bank and worker once and installs the
  per-runtime sink before playback. A failed bind is a startup error, not a
  request to decode inline. Use `/audio/INT` and `MeHudLanguage::INT` for INT.
- **One tick per frame**: live `MeWorld::tick_pad` already calls `audio_tick`.
  If a menu skips the world tick, call `audio.set_paused(true)` and
  `audio.pump(dt)` instead. Gameplay voices freeze, UI audio keeps advancing.
  Clear pause on resume. `set_master_volume` accepts linear gain in [0, 1].
- The mixer worker pushes to the existing 16,384-frame SPSC ring. Only its
  consumer waits on SceAudio. `stats()` never flushes. It reports delivered
  sample count before ring drops, `output.underruns` (shortage plus re-prime),
  and a live voice estimate from starts minus finishes and stops. Canceling a
  delayed voice before it starts can undercount that estimate. The core's
  64-command-frame queue still applies backpressure if the mixer stalls.
- `shutdown()` joins the producer, detaches the sink, closes the drain thread
  and port, and restores prior options. It is safe to call twice. Take live
  voice counts before shutdown; final output counters remain available.

## Host and cross checks

With `D` set to the external data root and the isolated builds configured:

```sh
cmake --build "$D/wt-glue-host" --target amr_unit_tests
(cd "$D/wt-glue-host" && TMPDIR="$PWD" ME_DATA_ROOT="$D" ME_AUDIO_DATA_ROOT="$D" \
  ME_AUDIO_BANKS="$D/wt-audio-out" ./amr_unit_tests)
VITASDK="$D/vitasdk" cmake --build "$D/wt-glue-vita" --target me_vita
```

The host substitutes only the port, using a real `AudioRing` and mixer thread.
`amr_unit_tests me_vita_glue` selects the adapter tests. Without the two audio
environment variables the localized playback case returns early. Until the
call sites are connected, `--gc-sections` may discard unused methods; for a
link audit, root the two objects' defined `T` symbols with `-Wl,-u,<symbol>`
in the isolated build and verify the resulting ELF with `arm-vita-eabi-nm -C`.
