# LiveView — development log & verified history

*Maintainer-facing record of what was found, fixed and verified while building LiveView. The user-facing overview, install, commands and limits are in [`../README.md`](../README.md). The standalone tutorial is in [`live_panel_guide/README.md`](live_panel_guide/README.md); the API proposal is in [`API_DESIGN.md`](API_DESIGN.md).*

## Status history

Verified 2026-12-25 (exploration): recorder/renderer separation (`SpawnScreen`), one recorder → multiple renderers, moving recorder ↔ static screen (`Follow` + `SpawnScreen`), screen attached to the player (`FollowScreen`), and invisible recorder (`Display(0,0)` hides the panel completely while the screen keeps the live feed; `Display(0,1)` restores it).
Verified 2026-12-26: multi-slot panels (two different live views at once), `Respawn` aspect presets (panel resizes; **Respawn tearing fixed** — no ghost mesh / z-fighting). Pending retest: per-slot `SpawnScreenFor` screens (filename fix), save-reload crash fix. **Oblique-angle stretch: deferred to a later stage (2026-12-26).** Open: runtime pairs, external video, live streams, `Diag1()` / `Diag2()`.

---

## How the working rig is built (engine contract)

A working panel is **one entity** carrying the complete matched set (this is the same structure as the game's shipped cut-portal template `base\gameplay\devices\portals\appearences\portal_4x8m.ent`):

| Component | Key fields |
|---|---|
| `entVirtualCameraComponent` | `virtualCameraName` X, resolution, FOV, near/far, `isEnabled=1` |
| `entRenderToTextureCameraComponent` | **same** `virtualCameraName` X, same resolution/FOV, `dynamicTextureRes` = a dedicated `.dtex`, `Shaded`, `isEnabled=0` until activated |
| `entMeshComponent` `stream_video_screen` | mesh `common_holograms_a.mesh`, appearance `screen_ui`, `visualScale` = panel size, `AlwaysVisible` LOD |
| `WorldWidgetComponent` `stream_view_ui` | `widgetResource` -> `.inkwidget` -> `.inkatlas` (part `stream`, single dynamic texture) -> **same dedicated `.dtex`**; `meshTargetBinding.bindName = stream_video_screen` |

Activation: the virtual camera is already enabled in the template. For the RTT, `LiveViewCore` sets `isEnabled (+0x8B) = 1` and calls its vtable slot 60 (`0x179C6A0`). From then the engine ticks it (`0x179C490`), submits it (`0x179E140`) and renders the virtual-camera view into the DynamicTexture; the Ink widget samples that texture and the WorldWidget displays it on the mesh.

Hard-won rules (do **not** repeat the failed routes):
- Target a **dedicated** DynamicTexture per panel. Do not point the RTT at the shared global TV texture `studio_dynamic_texture.dtex` (black/stale/location-dependent results).
- Keep the **camera + RTT pair on the same entity** with matching `virtualCameraName` / resolution / FOV / transform. Separate-entity or post-Assemble injected rigs were unreliable.
- Display through the shipped **Ink dynamic atlas -> image -> WorldWidgetComponent -> mesh** chain, not via material-parameter hacks (`UIRenderTexture` on `screen_advert.mi`, decals, etc.).
- The shipped portal camera name `virtual_camera_portal` and texture `portal_stream_texture_1x2.dtex` are single-instance: two `SpawnShippedProbe()` panels blank each other (observed in-game). For multiple panels use the LiveView slots (`a`..`d`), which have unique names, textures and widgets.

### Critical asset pitfall found 2026-12-25 (why early clones were blank)

The first JSON templates (`assets\templates\*` exported 2026-12-22 with **WolvenKit 9.1.1**) had **every `Color` field zeroed** on export. After deserializing, a panel entity looked perfectly healthy (components assembled, RTT ticked/submitted, DynamicTexture loaded, widget + binding present, mesh visible) but the screen was blank, because:
- `WorldWidgetComponent.tintColor` had changed from `(255,255,255,255)` to `(0,0,0,0)` — the widget render on the panel was fully transparent.

Fix (2026-12-25): re-exported the four shipped binaries (`portal_4x8m.ent`, `portal_1x2_ui.inkwidget`, `portal_textures_1x2.inkatlas`, `portal_stream_texture_1x2.dtex`) with current WolvenKit (`10.0.0-nightly.2026-12-21`) into `assets\templates\`, regenerated the archive with `build_assets.py`, and verified by re-exporting generated assets:
- `lv_d_diag0.ent` now matches the original on all 82 color fields, `tintColor = (255,255,255,255)`, `chunkMask` / mesh scale / camera names intact;
- `lv_a_169.ent` keeps `tintColor = (255,255,255,255)` while carrying the intended edits (camera `liveview_cam_a_169`, own dtex/atlas/widget paths, `visualScale` 3.2/1/1.8, canvas 3840x2160).

If you regenerate assets: after `python .\mods\LiveView\tools\build_assets.py`, spot-check the output by running `WolvenKit.CLI.exe convert serialize` on `lv_d_diag0.ent` (and a normal rig) and confirm `tintColor` is 255,255,255,255. Do not reuse the 2026-12-22 JSON exports.

---

## Aspect / size / projection and the oblique-stretch item

LiveView's generated assets are aspect-matched: **texture resolution == Ink root canvas aspect == physical mesh aspect**:

| Preset | Texture | Ink canvas | Default physical panel |
|---|---|---|---|
| `16:9` | 1920x1080 | 3840x2160 | 3.2 x 1.8 m |
| `2:1` | 2048x1024 | 3840x1920 | 3.2 x 1.6 m |
| `1:1` | 1024x1024 | 2160x2160 | 3.2 x 3.2 m |
| `4:3` | 1440x1080 | 2880x2160 | 3.2 x 2.4 m |

Runtime defaults: `projectionPlaneSize` = `(1, height / width)` (aspect-locked, updated by `SetSize`), FOV 90 (configurable 20-140), `isAlwaysVisible`, `autoHideDistance 250`, `AlwaysVisible` LOD.

The oblique stretching reported on 2026-12-22 was seen on the **shipped** 8x4 m probe (`SpawnShippedProbe`), whose template has `projectionPlaneSize = (1, 1)` on a 2:1 mesh, a 2048x1024 texture and FOV 100.

**Status: DEFERRED to a later stage (2026-12-26, user).** The aspect-matched LiveView panels (multi-slot test) resize and show distinct live views; whether they still stretch at steep oblique angles was parked before retesting. `ProjectionPreset` / `SetProjection` remain available when this is picked up again.

A/B commands for that check:
```lua
GetMod("LiveViewDev").ProjectionPreset(0, "aspect")  -- default: (1, height/width)
GetMod("LiveViewDev").ProjectionPreset(0, "square")  -- (1, 1), the old portal template value
GetMod("LiveViewDev").ProjectionPreset(0, "tv")      -- (1, 0.45), shipped TV WorldWidget value
GetMod("LiveViewDev").SetFov(0, 80)
```

---

## Verification state

Confirmed in-game (2026-12-25):
1. `GetMod("LiveViewDev").Diag0()` renders the live view (in-archive exact clone; fixed templates).
2. `GetMod("LiveViewDev").Spawn()` renders the live view on the smaller 3.2 x 1.8 m 16:9 panel.

Confirmed earlier (2026-12-22):
3. `GetMod("LiveViewDev").SpawnShippedProbe()` renders live traffic on the 8x4 m panel (shipped asset, no Portal script).

Verified 2026-12-26:
4. Multiple simultaneous panels: slot a 16:9 + slot b 2:1 show two different live scenes at once.
5. Aspect presets via `Respawn(0, "2:1")` / `"1:1"` / `"4:3"` resize the panel; Respawn tearing fixed (old mesh now moved out of the world).

Deferred to a later stage: oblique-angle stretch / `ProjectionPreset` A/B.

Pending retest (v0.2.5 fixes):
6. Per-slot screens `SpawnScreenFor("a"/"b", ...)` after the filename fix (two independent pairs).
7. Save reload with spawned panels should not crash (raw entity pointers instead of ref-counted handles).
8. `Status()` -> `hook=1`, LiveViewCore v0.2.5; `PanelInfo(0)` shows per-slot counters (`tickOurs/submitOurs/camOurs` climbing on active slots); `StopAll()` -> `valid=0`.

---

## Exploration backlog (2026-12-25)

Next topics agreed with the user. Status is noted per item; the notes say what the working pipeline implies and what remains to test.

1. **Separate the live recorder and renderer into different locations** (e.g. security camera / drone feed) — **VERIFIED in-game 2026-12-25 (user)**.
   - The display chain (`entMeshComponent` + `WorldWidgetComponent` + `.inkwidget` + `.inkatlas`) contains **no reference to the camera or the RTT** — the only shared object is the `.dtex` resource path. So a screen entity anywhere that points its atlas at the same `.dtex` displays the recorder's output (proven with `SpawnScreen`).
   - Open question: the RTT looks its camera up by `virtualCameraName`; whether that name lookup works across entities or effectively requires the 1.6 m sibling camera on the same entity has not been isolated (the "same entity" rule came from the shipped template working, not from a clean cross-entity test; earlier attempts were confounded by the shared TV texture and the broken material display path).
   - The recorder entity's transform is the camera pose (move/follow it to move the camera). First test: a recorder-only entity (virtual camera + RTT) at A and a screen-only entity (mesh + WorldWidget + atlas → same `.dtex`) at B.
2. **One recorder → multiple renderers** (different places, possibly attached to objects).
   - **Verified in-game 2026-12-25 (user):** several `SpawnScreen` screen-only entities (`SpawnScreen(5.5, ±2.8)`, `SpawnScreen(8.5, 0)`) showed the same live feed simultaneously; with `Follow` on the slot-a recorder all changed together. One recorder, many renderers works.
   - **Attach-to-player — VERIFIED in-game 2026-12-25 (user):** screen-only entities are tracked as screen slots 0..7 (`SCREEN_CAPTURE index=N`; camera-name prefix `liveview_cam_screen`), with native `LiveView_SetScreenPose(index, ...)` and `LiveView_ScreenInfo(index)`. CET `GetMod("LiveViewDev").FollowScreen(index, 1, dist, heightDelta)` keeps a screen floating in front of the player (per-frame root-transform update) — confirmed working. Attaching to vehicles/NPCs/props = feeding that object's world transform into the same SetScreenPose call (not built yet).
3. **Multiple recorder+renderer pairs created dynamically at runtime.**
   - Today: a pre-generated pool — 4 slots × 4 aspects, each with a unique `virtualCameraName`, own `.dtex`, own atlas/widget and own `.ent`, spawnable/cleared at runtime. Per-slot screen-only entities (`SpawnScreenFor(slot, dist, side)`) now exist for slots a-d (16:9 dtex targets) so independent recorder→renderer pairs can be tested: e.g. slot a 16:9 + slot b 16:9 + screen a + screen b.
   - Pending tests: two full slot panels at once; aspect presets via `Respawn`; two independent pairs (slot a screens vs slot b screens); `Diag1()`/`Diag2()`.
   - Creating brand-new pairs at runtime without pre-generated assets would need runtime resource creation (at least a fresh `DynamicTexture` per recorder) or RTTI-injected components + an owned texture — not implemented. A larger pre-generated pool is the practical route for now.
4. **Play external video files (e.g. drop an `.mp4` in a folder and play it in game).**
   - No engine path known. The display samples a texture (baked atlas texture or the dynamic `.dtex`), and the game's own video playback lives in the video archives (`basegame_5_video.archive`); no script/native API feeding an arbitrary file into a texture was found (`HolocallStartEvent.GetVideoPath` is a dead stub; holocalls are RTT, not video).
   - Research routes: (a) RE the engine's video player / look for an Ink video widget that can target a texture; (b) external decoder (ffmpeg / Media Foundation) + native plugin uploading RGBA frames into the panel texture every frame (how to write the D3D12 resource behind a `.dtex` is not explored).
5. **Live-streamed video (RTMP / HLS / WebRTC / ...).**
   - CP2077 has no generic network video decode. Same solution space as #4 with an external companion process (ffmpeg / OBS / Media Foundation) decoding the stream and IPC (shared memory / shared D3D12 texture) handing frames to the plugin.
   - Blocked on the same missing piece as #4: writing live frames into the game-side texture the widget samples each frame. Not achievable through redscript / CET Lua alone.

## Separation probe (exploration item 1) — VERIFIED in-game 2026-12-25

Question: can the recorder (virtual camera + RTT) be somewhere else than the screen that shows its output?

Probe assets (generated by `mods\LiveView\tools\build_sep_probe.py`, deployed as `LiveView_SepProbe.archive`) — one screen-only entity per panel slot (16:9, 3.2 x 1.8 m):

| Slot | Entity | Camera name (captured as screen index in spawn order) | Widget / atlas | Dtex read |
|---|---|---|---|---|
| a | `base\liveview\probe\lv_screen_x.ent` | `liveview_cam_screen_a` | `lv_widget_screen_x.inkwidget` / `lv_atlas_screen_x.inkatlas` | `lv_stream_a_169.dtex` |
| b | `base\liveview\probe\lv_screen_b.ent` | `liveview_cam_screen_b` | `lv_widget_screen_b` / `lv_atlas_screen_b` | `lv_stream_b_169.dtex` |
| c | `base\liveview\probe\lv_screen_c.ent` | `liveview_cam_screen_c` | `lv_widget_screen_c` / `lv_atlas_screen_c` | `lv_stream_c_169.dtex` |
| d | `base\liveview\probe\lv_screen_d.ent` | `liveview_cam_screen_d` | `lv_widget_screen_d` / `lv_atlas_screen_d` | `lv_stream_d_169.dtex` |

Each screen-only entity is 3.2 x 1.8 m mesh + WorldWidgetComponent -> inkwidget -> inkatlas -> that slot's `.dtex`; its own virtual camera and RTT are `isEnabled=0` (no active recorder on it); trigger areas/collider disabled; colors verified (82/82 fields, tintColor 255). The widget chain points at the slot's `.dtex`, so the screen reads whatever that slot's RTT is writing.

Test (CET console, after full restart so the archive loads):
```lua
GetMod("LiveViewDev").Spawn()                   -- slot a panel (recorder + its own display), 4 m ahead
GetMod("LiveViewDev").SpawnScreen(5.5, 2.4)     -- screen-only entity 5.5 m ahead, 2.4 m to one side (index 0, 1, ... printed in SCREEN_SPAWNED)

-- Independent pairs: screen reading slot b's dtex (slot b must be spawned as 16:9)
GetMod("LiveViewDev").SpawnScreenFor("b", 6.0, -2.4)

-- Attach a screen-only entity to the player: keep it floating dist metres ahead (new in v0.2.4)
GetMod("LiveViewDev").FollowScreen(0, 1, 3.0, 0.2)
GetMod("LiveViewDev").FollowScreen(0, 0)
GetMod("LiveViewDev").ScreenInfo(0)             -- native info: screens=N index=0 valid=1 entity=... pos=(...)
```
**Result (user, 2026-12-25): works.** The screen-only entity showed the same live feed as the slot-a panel. With `Follow(0, 1, 4.0, 0.0)` the slot-a panel (recorder) followed the player, its view changed as the player moved, and the static screen-only panel showed that same moving scene. So the recorder and the renderer are independent: the only link is the shared `.dtex`.

Note: in this test the virtual camera and the RTT stayed together on the recorder entity. Whether an RTT can live on a *different* entity than its virtual camera is still untested (see Exploration backlog item 1's open question).

## Invisible recorder / pinhole camera — VERIFIED in-game 2026-12-25 (LiveViewCore v0.2.4)

Question: must the recorder be a visible panel, or can it hide (e.g. a pinhole camera on a wall)?

Answer: the recording half is only `entVirtualCameraComponent` + `entRenderToTextureCameraComponent` + `.dtex`; the mesh and `WorldWidgetComponent` are just the display. You can hide a slot panel's display without stopping its RTT:

```lua
GetMod("LiveViewDev").Display(0, 0)   -- hide slot a's own mesh + WorldWidget; vcam + RTT keep running
GetMod("LiveViewDev").Display(0, 1)   -- show it again
```

`Display(slot, enabled)` → native `LiveView_SetDisplay(slot, enabled)`: hides the visual half only — the virtual camera and RTT are untouched and keep writing the slot's `.dtex`, so any screen-only entity reading that `.dtex` keeps showing the live feed.

Implementation notes (2026-12-25, two test rounds):
1. Switching `mesh->isEnabled` / `widget->isEnabled` alone left the hologram **mesh visible as a blank silhouette** (a "turned off panel").
2. Shrinking `mesh->visualScale` to `0.00001` at runtime also had **no visible effect** (the mesh resource was already created) — still a black panel.
3. Current mechanism: `SetDisplay` moves the mesh component 5000 m away with the engine's `entIPlacedComponent::SetTransform` and moves it back (+5000) on show. **Important detail learned from the retest:** for a component bound to the entity transform, `SetTransform` writes the component's **local** transform (`world = entity root + local`); the first attempt read/wrote `worldTransform`, so on show the root offset was added again and the mesh stayed underground (log: meshWorldZ -4951.78 then 71.33). The fix offsets `localTransform.Position.Z` by ∓5000, which is self-inverse and keeps the mesh glued to the entity while hidden (works with `Follow`). `displayEnabled` is respected by `Activate`; `SetSize` keeps `desiredScale` in sync.

Test (CET console after full restart):

```lua
GetMod("LiveViewDev").Spawn()                  -- slot-a recorder panel 4 m ahead
GetMod("LiveViewDev").SpawnScreen(6.0, 2.4)    -- screen-only entity showing slot a's dtex
GetMod("LiveViewDev").Display(0, 0)            -- the slot-a panel vanishes; the screen must keep showing live video
GetMod("LiveViewDev").Display(0, 1)            -- bring the recorder panel back
```

**Result (user, 2026-12-25): works.** `Display(0, 0)` made the slot-a panel disappear completely while the screen-only entity kept showing the live feed; `Display(0, 1)` brought the panel back (after the local-transform fix below).

For a permanent camera-only asset (deferred to API-design stage): author a **recorder-only** `.ent` — virtual camera + RTT + `.dtex` only (no mesh/WorldWidget components, or authored `isEnabled=0`), with its own capture/activate path that only toggles vcam + RTT. `Display(0, 0)` is the runtime equivalent on a full panel; it exists because the slot rigs are cloned full panels.

## 2026-12-26 retest findings & fixes (LiveViewCore v0.2.5)

1. **Blank `SpawnScreenFor` screens — asset filename bug (fixed; awaiting retest).** The screen generator emitted widget/atlas binaries under stale names (`lv_widget_lv_screen_b.inkwidget`, `lv_atlas_lv_screen_b.inkatlas`) after the stems were renamed, while the `.ent` files referenced `lv_widget_screen_b.inkwidget` / `lv_atlas_screen_b.inkatlas`. The widget resource was missing, so the screens rendered as blank black panels (projection tests on them were meaningless). `build_sep_probe.py` now names the JSON sources after the final resource paths so `convert deserialize` writes exactly the referenced files; regenerated and checked every `.ent` reference exists in the staged `gui/` folder.
2. **`Respawn` "tearing" (black rectangles/triangles flickering) — old blank mesh z-fighting the new panel (fixed; VERIFIED in-game 2026-12-26: Respawn works, panel resizes, no more tearing).** `Respawn` spawns the new entity at the same pose and clears the old slot, but `ClearSlot`/`DisablePanelLocked` only wrote `mesh->isEnabled=false`, which does not hide an already-created hologram mesh. The old panel's blank mesh stayed coplanar with the new live panel -> depth fighting -> black triangles/quads flashing across the screen. `DisablePanelLocked` now also moves the mesh 5000 m away (shared `meshMovedAway` state with `Display`), so `ClearSlot`/`Respawn`/`Stop`/`StopAll` leave nothing visible behind.
3. **Crash when loading a save with spawned panels (fixed; awaiting retest).** `Panel`/`Screen` stored `RED4ext::Handle<ent::Entity>` ref-counted handles. On save reload the old world is torn down while the plugin still holds those handles; the crash happened before `onInit`/`ResetRuntime` could log anything. State now holds raw `ent::Entity*` pointers (no refcount traffic), and `ResetRuntime` on session init still clears all state. This also drops the old workaround's handle copies.

---

## Where the remaining traces and logs live

Development traces are split between this folder and the workspace:

| What | Where |
|---|---|
| Build outputs, staging, `assets_manifest.json`, `deploy_when_closed.log`, `reds-check` | `mods\LiveView\build\` |
| Runtime native log (`CAPTURE` / `ACTIVATE` / hooks) | `<game>\red4ext\plugins\LiveViewCore\LiveViewCore.log` |
| Runtime CET dev log (console commands + results) | `<game>\bin\x64\plugins\cyber_engine_tweaks\mods\LiveViewDev\liveview_dev.log` |
| Crash info | `%LOCALAPPDATA%\CD Projekt Red\Cyberpunk 2077\CrashInfo.json` |
| RE / experiments (decompilations, extractions, verify dumps, `tearing_frames\`, `standalone_test\`, `lua_mock_test.lua`, screenshots) | `I:\CyberPortal\RE\liveview\` |
| Shipped source extracts (templates' origin) | `I:\CyberPortal\RE\holocall\extract_portals\` |
| Project history (progress + decision log) | `I:\CyberPortal\PROGRESS.md` |
| Verified engine facts & detail notes | `I:\CyberPortal\docs\ENGINE_NOTES.md` |
| Holocall RE / reusable asset contract | `I:\CyberPortal\docs\holocall\HOLOCALL_INVESTIGATION.md` |
| Stray early Lua dev log | `I:\CyberPortal\liveview_dev.log` |

The heavyweight `RE\liveview\verify_archive1\` (~5.5 GB extracted archive) is scratch only — does not need to be kept.

## 2026-12-26 — public API implemented (LiveViewCore v0.3.0)

- Built the `API_DESIGN.md` public surface in one go: all `LiveView.*` member functions (Version/Ping/Status/SlotCount/ScreenCount, PanelInfo/GetScreenInfo/ScreenInfo, SpawnPanel/SpawnPanelAt/ReplacePanel/StopPanel/StopAllPanels/ActivatePanel, SetPanelPose/Size/Fov/Projection/ProjectionPreset/Area/DisplayVisible, SpawnScreen/SetScreenPose, MakeWorldTransform/ResetRuntime) + legacy aliases.
- Natives added: `LiveView_Version`, `LiveView_SlotCount`, `LiveView_ScreenCount`, `LiveView_SpawnEntity`, `LiveView_QueueSpawnProps`, `LiveView_RespawnSlot`, `LiveView_SetProjectionPreset`.
- Spawning: redscript builds path + transform and calls native `LiveView_SpawnEntity`, which invokes CET's RTTI-registered `exEntitySpawner.Spawn` via `RED4ext::ExecuteFunction` (so CET is required for spawning; no CET Lua involvement needed).
- Native auto-activates a captured panel rig (`CapturePanel` applies queued width/height/fov props first: visualScale + projectionPlaneSize + fov on RTT/vcam, then `SetPanelRenderEnabledLocked(panel, true)`). `Activate` is idempotent for already-active panels. Lua `LiveViewDev` spawn also queues its width/height/fov props before spawn.
- `ReplacePanel` → `LiveView_RespawnSlot`: copies the old slot entity's root transform, hides/clears the old rig, spawns the new aspect rig at that pose.
- Redscript detail: mod redscript has no `String == String` operator → use `StrCmp(a, b) == 0` / `StrLen(s) == 0` (`StrCmp`/`StrLen` from the game's string library).
- Built + redscript-checked + Lua-checked, deployed (game was closed). Awaiting full in-game test of the API functions.
- Still pending from the proposal: manifest-driven pool + dynamic slot registry + `AcquirePanel`/`ReleasePanel`; recorder-only asset type; deferred topics (external video, live streams, oblique tuning, runtime-created pairs, generic attach).

## 2026-12-26 — attachment API (LiveViewCore v0.3.1)

- New public API: `AttachRecorderToPlayer/Target(slot, dist, heightDelta)`, `AttachRendererToPlayer/Target(index, dist, heightDelta)`, `DetachRecorder/DetachRenderer`, `DebugPlayerPose`. CET `LiveViewDev` forwarders added with the same names.
- Natives: `LiveView_AttachPanel(slot, target: ref<GameObject>, dist, heightDelta, hideDisplay)`, `LiveView_DetachPanel`, `LiveView_AttachScreen(index, target, dist, heightDelta)`, `LiveView_DetachScreen`.
- Recorder attach (`AttachRecorder*`) automatically hides the panel's own display (`displayEnabled=false` via `ApplyDisplayLocked`: mesh moved out, widget off) — invisible recorder, as required.
- Per-frame updates run natively in the RTT tick hook (`UpdateAttachments`): anchor pose from `anchor->transformComponent->worldTransform`; horizontal forward via RTTI `Entity::GetWorldForward` (candidate class names entEntity/Entity/gameObject/GameObject), fallback quaternion-rotated +X.
- Placement matches the verified Follow math: `anchorPos + forward*dist`, `z + (1.58 − 1.6) + heightDelta`, root quat `(-qj, qi, qr, -qk)`.
- Target (`*ToTarget`) = `GameInstance.GetTargetingSystem(gi).GetLookAtObject(player, true, true)` — point at an NPC/object. Anchor stored as raw `ent::Entity*` (detach / ResetRuntime clears it).
- `DebugPlayerPose()` returns player pos/fwd/quat so the forward-axis assumption can be confirmed in-game.
- Built + redscript-checked + Lua-checked, deployed (game closed). Awaiting in-game test.

## 2026-12-26 — docs/housekeeping

- Documented the attachment caveat: `Attach*ToTarget` anchors are raw `ent::Entity*` pointers to the look-at NPC/object — detach before the target despawns/destroys/streams out (dangling pointer can crash); save/session load clears attachments via `ResetRuntime`; `Attach*ToPlayer` is stable.
- Template JSONs in `assets\templates\` had stale `Header.ArchiveFileName` values pointing at `I:\CyberPortal\RE\liveview\fresh\...`; set them to the actual template paths `I:\CyberPortal\mods\LiveView\assets\templates\<file>`. Generators (`build_assets.py`, `build_sep_probe.py`, guide's `make_panel_assets.py`) now rewrite `Header.ArchiveFileName` to the generated binary path in `write_json` (so staging/verify JSONs no longer carry stale metadata). Header metadata only — compiled binaries unchanged.
