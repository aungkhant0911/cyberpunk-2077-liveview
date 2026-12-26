# LiveView API — design proposal

*Status: **implemented 2026-12-26 (LiveViewCore v0.3.1)**. Sections 1–6, 8–10 and 12 describe the public `LiveView` API that now exists (`LiveView.reds` + `LiveViewCore.dll`), including native auto-activate on capture. Section 7.3/7.4 (manifest-driven pool, dynamic registry, allocator) and section 9's deferred topics remain proposals / future work — see section 13.*

## 1. Scope

LiveView renders live engine camera views onto in-world panels. The pieces proven working today:

- a **panel rig** (slot 0..3 × aspect 16:9 / 2:1 / 1:1 / 4:3): one entity with the paired virtual camera + RTT + dedicated `DynamicTexture` + its own local display (mesh + `WorldWidgetComponent` + Ink widget/atlas → dtex);
- **aspect presets and runtime replace/resize** (`Respawn` works, tearing fixed);
- per-panel controls: pose, size, FOV, projection plane, screen-area multiplier, active on/off, **display visibility** (hide the panel while the recorder keeps rendering — invisible / pinhole recorder);
- **screen-only entities** (display half only, reading a slot's `.dtex`) at arbitrary places, tracked so they can be posed/followed — one recorder → many renderers;
- **separate recorder and renderer locations** (the only shared object is the `.dtex`).

Goals of the public API:

1. One stable, documented entry point for other mods (`LiveView` redscript class) instead of ad-hoc native/CET calls.
2. Clean vocabulary: **slot** (a panel rig), **screen** (display-only renderer), **display visibility**, **active**, **pool**.
3. Keep the CET `LiveViewDev` helper as a thin developer/diagnostic layer over the same core.
4. Make explicit what is a pre-generated pool resource vs. a runtime object, so gameplay code can allocate pairs predictably.

Out of scope / deferred (section 9): oblique-angle projection tuning, recorder-only assets, truly runtime-created brand-new pairs, generic object attachment, external video, network streams.

## 2. Layers

| Layer | Artifact | Role |
|---|---|---|
| Native core (RED4ext, C++) | `LiveViewCore.dll` (`src\native\LiveViewCore\LiveViewCore.cpp`) | `Entity::Assemble` hook → capture components by camera name; registry of panels/screens; all engine field writes and vtable calls; `LiveView_*` native functions |
| Public script API (redscript) | `r6\scripts\LiveView\LiveView.reds` — class `LiveView` | Stable functions callable from redscript and CET Lua (static methods) |
| Dev console layer (CET Lua) | `bin\x64\plugins\cyber_engine_tweaks\mods\LiveViewDev\init.lua` — `GetMod("LiveViewDev")` | Spawning helpers, player-relative placement, follow modes, diagnostics; wraps `LiveView` |
| Asset pool | `LiveView_Panels.archive`, `LiveView_SepProbe.archive` | Pre-generated rigs + screen-only probes with fixed names |

## 3. Concepts and data model

### 3.1 Panel slot / panel rig

A **slot** (0..3, displayed as `a`..`d`) is the runtime handle for one panel rig. A slot can host one rig at a time; it can be replaced with another aspect preset at runtime (`ReplacePanel`).

What a rig is made of (all names are derived from slot + aspect):

| Piece | Example (slot a, 16:9) |
|---|---|
| Entity template | `base\liveview\panels\lv_a_169.ent` |
| Virtual camera name | `liveview_cam_a_169` |
| Dynamic texture | `base\liveview\streams\lv_stream_a_169.dtex` |
| Ink widget / atlas | `lv_widget_a_169.inkwidget` / `lv_atlas_a_169.inkatlas` |
| Mesh | `common_holograms_a.mesh`, appearance `screen_ui`, scale = panel size |

The rig contains **both** halves: the **recorder** (virtual camera + RTT writing the `.dtex`) and the **local display** (mesh + WorldWidget + widget/atlas reading that same `.dtex`).

### 3.2 Aspect presets

| Key (API string) | Texture | Ink canvas | Physical size at width 3.2 m |
|---|---|---|---|
| `"16:9"` | 1920×1080 | 3840×2160 | 3.2 × 1.8 m |
| `"2:1"` | 2048×1024 | 3840×1920 | 3.2 × 1.6 m |
| `"1:1"` | 1024×1024 | 2160×2160 | 3.2 × 3.2 m |
| `"4:3"` | 1440×1080 | 2880×2160 | 3.2 × 2.4 m |

### 3.3 Screen (display-only renderer)

A **screen** is an entity with only the display half (mesh + WorldWidget + widget/atlas) whose atlas dynamic slot points at a slot's `.dtex`. It has no active camera/RTT of its own. Screens are tracked by the native core in **capture order**: `index` 0,1,2… up to 8. Each `SpawnScreen` returns the assigned index in its result line (`SCREEN_SPAWNED index=N`).

Current pool: 4 screen-only probes, slots a–d, **16:9 dtex only** (`lv_screen_x/ b/ c/ d.ent` → `lv_stream_<slot>_169.dtex`), camera names `liveview_cam_screen_<slot>`.

### 3.4 State words

- **captured** — the native hook has seen the entity assemble and stored its component pointers (`PanelInfo` → `valid=1`). Spawn is asynchronous (~1 s).
- **active** — RTT + virtual camera toggled on (`Activate`); the panel is recording into its `.dtex`.
- **display visible** — the slot panel's own mesh + widget are on-screen. When hidden (`Display(slot, 0)`), the mesh is moved 5 km away and the widget disabled, while the recorder keeps running: any screen reading the slot's `.dtex` still shows the live feed (invisible / pinhole recorder).
- **pool** — the fixed set of pre-generated rigs and screens in the archives (section 7).

## 4. Public API (redscript `class LiveView`) — implemented in v0.3.0

All functions are static and return a `String` status/diagnostic line (section 6). Geometry uses the engine's `WorldTransform` conventions: position `x,y,z` + quaternion `qi,qj,qk,qr`.

### 4.1 Runtime & discovery

| Proposed function | Returns | Behaviour | Current equivalent |
|---|---|---|---|
| `Version() -> String` | version string | Core plugin version, e.g. `0.2.5` | (`Ping()` text) |
| `Ping() -> String` | status line | Ready check | `Ping()` |
| `Status() -> String` | status line | Hook state, counters, per-slot valid/active | `Status()` |
| `SlotCount() -> Int32` | 4 today | Number of panel slots in the pool | — (constant) |
| `ScreenCount() -> Int32` | 0..8 | Number of tracked screen entities | — |
| `PanelInfo(slot) -> String` | info line | Captured state, component ptrs, camera name, dtex path, resolution/FOV, sizes, counters | `PanelInfo(slot)` |
| `ScreenInfo(index) -> String` | info line | Screen captured state + world position + count | `ScreenInfo(index)` |

### 4.2 Panel lifecycle

| Proposed function | Signature | Behaviour | Current equivalent |
|---|---|---|---|
| `SpawnPanel` | `(dist: Float, aspect: String, width: Float, fov: Float, slot: Int32) -> String` | Spawn rig `slot`/`aspect` `dist` m ahead of the player at eye height, facing the player; activate after assemble | CET `Spawn` + auto-activate |
| `SpawnPanelAt` | `(x, y, z, qi, qj, qk, qr, aspect, width, slot, fov) -> String` | Spawn at an explicit world pose | CET `SpawnAt` |
| `ReplacePanel` | `(slot: Int32, aspect: String, width: Float, fov: Float) -> String` | Replace the slot rig at its current pose with another aspect/size/FOV; old mesh hidden | CET `Respawn` |
| `StopPanel` | `(slot: Int32) -> String` | Deactivate + hide the slot's display; slot becomes free | `ClearSlot` + CET `Stop` |
| `StopAllPanels` | `() -> String` | Stop + hide every slot panel | `ClearAll` |
| `ActivatePanel` | `(slot: Int32, enabled: Bool) -> String` | Turn RTT/vcam (+ display if visible) on/off | `Activate(slot, 0|1)` |

### 4.3 Panel controls

| Proposed function | Signature | Behaviour | Current equivalent |
|---|---|---|---|
| `SetPanelPose` | `(slot, x, y, z, qi, qj, qk, qr) -> String` | Move the panel entity root (recorder + display) | `SetPose` |
| `SetPanelSize` | `(slot, width: Float, height: Float) -> String` | Set physical size (mesh scale) and keep `projectionPlaneSize = (1, height/width)` | `SetSize` |
| `SetPanelFov` | `(slot, fov: Float) -> String` | Set FOV 20..140 on both RTT and virtual camera | `SetFov` |
| `SetPanelProjection` | `(slot, x: Float, y: Float) -> String` | Direct `projectionPlaneSize` write | `SetProjection` |
| `SetPanelArea` | `(slot, multiplier: Float) -> String` | `screenAreaMultiplier` | `SetAreaMultiplier` |
| `SetPanelDisplayVisible` | `(slot, visible: Bool) -> String` | Show/hide the local display only; recorder keeps running | `SetDisplay(slot, 0|1)` |
| `SetPanelProjectionPreset` | `(slot, preset: String) -> String` | `"aspect"` \| `"square"` \| `"tv"` convenience values | CET `ProjectionPreset` |

### 4.4 Screens (display-only renderers)

| Proposed function | Signature | Behaviour | Current equivalent |
|---|---|---|---|
| `SpawnScreen` | `(slot: Int32, dist: Float, side: Float) -> String` | Spawn the screen-only entity for `slot` `dist` m ahead and `side` m sideways; reads that slot's `.dtex` | CET `SpawnScreenFor` |
| `SetScreenPose` | `(index: Int32, x, y, z, qi, qj, qk, qr) -> String` | Move a tracked screen entity | `SetScreenPose` |
| `GetScreenInfo` | `(index: Int32) -> String` | Screen state + position | `ScreenInfo` |

Dev-layer conveniences (not public redscript API in v0; CET Lua computes player-relative poses each frame):

- `FollowPanel(slot, enabled, dist, heightDelta)` — panel rig floats in front of the player;
- `FollowScreen(index, enabled, dist, heightDelta)` — screen floats in front of the player (demonstrates attaching a renderer to a moving object).

### 4.6 Attachment (follow the player or the pointed-at target) — added v0.3.1

| Proposed function | Signature | Behaviour |
|---|---|---|
| `AttachRecorderToPlayer` | `(slot: Int32, dist: Float, heightDelta: Float) -> String` | Panel rig (recorder) follows the player each frame at `dist` m ahead, `heightDelta` up; **its own display is hidden automatically** (invisible recorder: the recorder keeps writing its `.dtex`, `Display(slot,0)` semantics) |
| `AttachRecorderToTarget` | `(slot: Int32, dist: Float, heightDelta: Float) -> String` | Same, but anchored to the game's current "look at" object (`GetLookAtObject`); point at an NPC and call |
| `AttachRendererToPlayer` | `(index: Int32, dist: Float, heightDelta: Float) -> String` | Screen-only entity (`index` from `SpawnScreen`) follows the player |
| `AttachRendererToTarget` | `(index: Int32, dist: Float, heightDelta: Float) -> String` | Screen-only entity follows the pointed-at object |
| `DetachRecorder` / `DetachRenderer` | `(slot) -> String` / `(index) -> String` | Stop following (object stays at its current pose) |
| `DebugPlayerPose` | `() -> String` | Player pos / forward / quaternion (tuning helper) |

Implementation: native attach state (`anchor` raw entity pointer + `dist` + `heightDelta`); the
`Entity::GetWorldForward` script function (found through RTTI) gives the anchor's horizontal forward,
with a quaternion fallback. Placement is the same math as the verified CET `Follow` helper:
`anchorPos + forward*dist`, `z + (1.58 − 1.6) + heightDelta`, root quat `(-qj, qi, qr, -qk)`.
Updates run natively in the per-frame RTT tick hook (any active panel's RTT tick drives all attached
panels + screens). `AttachRecorder*` sets `displayEnabled=false` (mesh moved out + widget off) so the
recorder is not visible. Target anchors are raw `ent::Entity*` pointers, cleared by `Detach*` and by
`ResetRuntime` on session load.

> **Caveat — target (NPC/object) anchors:** `AttachRecorderToTarget` / `AttachRendererToTarget` store a
> raw entity pointer to the current "look at" object (no ref-count). If that NPC/object despawns, is
> destroyed, or streams out while still attached, the per-frame update dereferences a dangling pointer
> and may crash the game. Always `DetachRecorder(slot)` / `DetachRenderer(index)` before the target
> despawns or before walking far enough for it to stream out. A save/session load clears all
> attachments via `ResetRuntime` (CET `onInit`). `Attach*ToPlayer` anchors to the player entity, which
> stays alive for the session and is safe.

### 4.5 Utility

| Proposed function | Signature | Notes |
|---|---|---|
| `MakeWorldTransform` | `(x, y, z, qi, qj, qk, qr) -> WorldTransform` | Needed by Lua `exEntitySpawner.Spawn`; keep as-is |
| `ResetRuntime` | `() -> String` | Called on session init (CET `onInit`); clears all captured state on save load |

## 5. Naming & behaviour rules

1. **Slot is the handle**: 0..3 (accept `"a"`..`"d"` only in the dev layer). Invalid → `BAD_SLOT`.
2. **All mutating calls require a captured, valid slot**; otherwise they return an explicit `*_NO_PANEL` code (no silent no-op).
3. **Aspect strings in the public API are the display forms**: `"16:9"`, `"2:1"`, `"1:1"`, `"4:3"` (dev Lua also accepts the internal keys `169`/`21`/`11`/`43`).
4. **Asynchronous spawn**: `SpawnPanel`/`SpawnScreen` return before the entity is captured. Callers either poll `PanelInfo`/`ScreenInfo` for `valid=1` or use the dev auto-activate helper. Proposal: add native auto-activate so `SpawnPanel` is one-call for API users.
5. **Booleans** are redscript `Bool` in the public API (native bridge still passes `Int32` 0/1).
6. **No despawn exists** in this CET build: `StopPanel` deactivates the RTT and moves the display mesh away; the entity stays inert until the cell unloads.
7. **Save/session reload**: all captured state is cleared by `ResetRuntime` in CET `onInit`; every slot/screen handle from before the load is invalid. Re-spawn after load.

## 6. Result / error convention

Today every function returns a `String` — either a diagnostic line starting with an upper-case verb (`SPAWN …`, `ACTIVATE …`, `SIZE …`) or an error token. Proposal: keep strings for v0 (log-friendly across the native/redscript/console boundary) and standardise error tokens:

| Token | Meaning |
|---|---|
| `BAD_SLOT` / `BAD_SCREEN` | index out of range |
| `BAD_ASPECT` | unknown aspect string |
| `SIZE_INVALID`, `FOV_INVALID`, `PROJECTION_INVALID`, `AREA_INVALID` | parameter out of range |
| `*_NO_PANEL` / `NO_PANEL` | slot has no captured panel |
| `NO_SCREEN` | screen index not tracked |
| `SPAWN_FAILED` / `BAD_TRANSFORM` | `exEntitySpawner.Spawn` failed / transform invalid |
| `NO_PLAYER` | no player (spawn helpers) |

Success lines carry the resulting state (same fields the logs show), so a caller can also parse values from the return string.

## 7. Pool, pairs, and adding new pairs

### 7.1 What exists today

- Panel rig pool: **4 slots × 4 aspects = 16 pre-generated rigs** (`LiveView_Panels.archive`).
- Screen-only probes: **4** entities (slots a–d), wired to each slot's **16:9** `.dtex` only (`LiveView_SepProbe.archive`).
- A "pair" is not a separate object: the panel rig's own display is the renderer; screens are additional renderers that read the rig's `.dtex`.
- All names are derived: camera `liveview_cam_<slot>_<aspect>`, dtex `lv_stream_<slot>_<aspect>.dtex`, etc.

### 7.2 Do newer pairs require manually adding things to files?

- **Using another pair right now: no file edits.** Use another free slot (`0..3`) and/or aspect — the rig already exists. `SpawnPanel` on a slot that already hosts a panel replaces it (see `ReplacePanel`). Up to 4 independent panels (and 4 additional 16:9 screens for those slots) can exist without touching any file.
- **More than 4 slots, or a new aspect preset: code changes + rebuild, no hand-editing of assets.** The generator scripts rewrite the JSON/CR2W; what must change is constants in three places:
  1. `mods\LiveView\tools\build_assets.py` — `SLOTS` list (and `ASPECTS` for a new aspect); `build_sep_probe.py` — `SCREENS` list for extra screen variants;
  2. `mods\LiveView\src\native\LiveViewCore\LiveViewCore.cpp` — slot array sizes (4), accepted slot chars `'a'..'d'`, `IsKnownAspect` list;
  3. `mods\LiveView\src\cet\LiveViewDev\init.lua` — `SLOT_COUNT`, `SLOT_CHARS`, `ASPECTS` table/aliases.
  Then: rebuild plugin + reds, regenerate archives (`build_assets.py`, `build_sep_probe.py`), deploy, **restart the game** (archives load at startup). So it is scripted but not data-driven — this is the gap the proposal below closes.

### 7.3 Proposed pool design

1. **Manifest-driven generator** — one JSON manifest describing every rig and screen in the pool (slot id, aspect, texture/canvas/hero sizes, camera name, dtex/widget/atlas/ent paths). `build_assets.py` reads it; adding a pool entry = edit manifest + rerun generator + restart (no code edits).
2. **Dynamic native registry** — replace fixed arrays with a map keyed by parsed camera name (`liveview_cam_<slotId>_<aspectId>`), arbitrary number of slots (e.g. 8–16), `SlotCount()` from the manifest/registry.
3. **Allocator API for gameplay code** (future; needs gameplay usage):
   - `AcquirePanel(aspect: String) -> Int32` — returns a free slot index (and marks it), or `-1` if pool exhausted;
   - `ReleasePanel(slot: Int32) -> String` — stops + frees the slot;
   - `GetFreeSlotCount() -> Int32`.
   With this, "newer pairs" = **allocate an unused pre-generated slot**; no per-pair files or code changes.
4. **Runtime-created pairs (no pre-generated assets)** remain **deferred**: a brand-new camera name + new `DynamicTexture` would require runtime resource creation (or RTTI-injected components + owned texture). When that exists it can slot in behind the same `AcquirePanel` API.

### 7.4 Screen variants

Screens are currently generated per slot for 16:9 only. Proposed: screen entries in the same manifest (`screen` id → target slot/aspect dtex), with `SpawnScreen(targetSlot, aspect, dist, side)` selecting the matching screen asset; `ScreenCount` no longer capped arbitrarily (bounded by tracked entity limit).

## 8. Lifecycle details (for API users)

1. `SpawnPanel(slot, aspect…)` → registers pending; entity assembles ~0.85 s later; native captures it (`valid=1`).
2. `PanelInfo(slot)` → check `valid=1`.
3. Optional: `SetPanelSize/Fov/Projection/…`, `SetPanelPose`.
4. `ActivatePanel(slot, 1)` (or auto-activate in next iteration) → RTT + vcam on; display visible per `displayEnabled`.
5. `SetPanelDisplayVisible(slot, 0)` → hides the panel mesh; recorder keeps feeding the `.dtex`; screens reading it keep showing the live feed.
6. `ReplacePanel(slot, newAspect…)` → old rig deactivated & its mesh moved out of the world (no ghost mesh / no z-fighting), new rig spawned at same pose; re-capture; auto-reactivate (dev helper does this).
7. `StopPanel(slot)` → RTT/vcam off, mesh moved away, widget off; slot is free for a new rig.
8. Save load → `ResetRuntime` via CET `onInit`; all slots/screens invalid; re-spawn.

## 9. Deferred to later stages

| Topic | Status |
|---|---|
| Oblique-angle stretch investigation / projection tuning (`ProjectionPreset` A/B) | **Parked** 2026-12-26 — revisit later; `SetPanelProjection`/`SetPanelProjectionPreset` stay available |
| Recorder-only "pinhole camera" asset (vcam + RTT + dtex only, no mesh/WorldWidget) | Deferred; today equivalent = `Display(0,0)` hide on a full rig |
| Truly runtime-created pairs (new camera names / dtex at runtime) | Deferred; needs runtime resource creation |
| Generic object attachment (vehicles, NPCs, props) | Deferred; today screens can follow the player via CET helper |
| External video files (.mp4) on panels | Not started; no engine path known yet |
| Live network streams | Not started; same solution space as external video |
| Runtime save/reload crash fix verification, per-slot screen retest | Pending in-game retest (v0.2.5) |

## 10. Current → proposed name map

| Current (`LiveView.*` / CET `LiveViewDev.*`) | Proposed public name |
|---|---|
| `LiveView.Ping()` | `LiveView.Ping()` / `Version()` |
| `LiveView.Status()` | `LiveView.Status()` |
| `LiveView.PanelInfo(slot)` | `LiveView.PanelInfo(slot)` |
| CET `Spawn(dist, aspect, width, fov, slot)` | `LiveView.SpawnPanel(...)` |
| CET `SpawnAt(...)` | `LiveView.SpawnPanelAt(...)` |
| CET `Respawn(slot, aspect, width, fov)` | `LiveView.ReplacePanel(...)` |
| `LiveView.Activate(slot, 0|1)` | `LiveView.ActivatePanel(slot, enabled)` |
| CET `Stop(slot)` / `LiveView.ClearSlot(slot)` | `LiveView.StopPanel(slot)` |
| CET `StopAll()` / `LiveView.ClearAll()` | `LiveView.StopAllPanels()` |
| `LiveView.SetPose` | `LiveView.SetPanelPose` |
| `LiveView.SetSize` | `LiveView.SetPanelSize` |
| `LiveView.SetFov` | `LiveView.SetPanelFov` |
| `LiveView.SetProjection` | `LiveView.SetPanelProjection` |
| `LiveView.SetAreaMultiplier` | `LiveView.SetPanelArea` |
| `LiveView.SetDisplay` | `LiveView.SetPanelDisplayVisible` |
| CET `ProjectionPreset` | `LiveView.SetPanelProjectionPreset` |
| CET `SpawnScreenFor` / `SpawnScreen` | `LiveView.SpawnScreen(slot, dist, side)` |
| `LiveView.SetScreenPose` | `LiveView.SetScreenPose(index, ...)` |
| `LiveView.ScreenInfo` | `LiveView.GetScreenInfo(index)` |
| `LiveView.MakeWorldTransform` | `LiveView.MakeWorldTransform` |
| `LiveView.ResetRuntime` | `LiveView.ResetRuntime` |
| CET `Follow` / `FollowScreen` | dev-layer helpers only (unchanged) |
| CET `SpawnShippedProbe`, `Diag0/1/2` | dev diagnostics only (not public API) |

## 11. Implementation order

1. ✅ **Done (v0.3.0)** — public names added to the redscript `LiveView` class; old names kept as aliases; `Version`, `SlotCount`, `ScreenCount` added.
2. ✅ **Done (v0.3.0)** — `SpawnPanel` / `SpawnPanelAt` / `ReplacePanel` / `StopPanel` / `StopAllPanels` / `ActivatePanel` and the `SetPanel*` control names live in redscript `LiveView` (player pose math + aspect/slot mapping included; no CET Lua required).
3. ✅ **Done (v0.3.0)** — native auto-activates a captured panel rig (no polling helper needed).
4. ⏳ **Pending** — manifest-driven generator + dynamic slot registry + `AcquirePanel`/`ReleasePanel`/`GetFreeSlotCount`.
5. ⏳ **Pending** — recorder-only/screen-only asset types as first-class API objects (today: full slot rigs + `LiveView_SepProbe.archive` screens).

## 12. Use-case scenarios (with examples)

All examples below run in the CET console today via `GetMod("LiveViewDev")`; the "Proposed API" blocks show the same operation through the proposed public `LiveView` class. **Verified** means observed in-game during the 2026-12-25/26 sessions; the multi-pair test is pending retest after the screen filename fix.

### 12.1 Basic live panel
*Verified.* Spawn a 16:9 3.2 × 1.8 m panel 4 m ahead at eye height; it shows the live scene from its own camera.

```lua
GetMod("LiveViewDev").Spawn()
```
```redscript
LiveView.SpawnPanel(4.0, "16:9", 3.2, 90.0, 0);
```

### 12.2 Security-camera feed — recorder and screen in different places
*Verified (2026-12-25).* The recorder rig sits at the camera location; a **screen-only** entity elsewhere reads the same `.dtex` and shows its feed. Only the `.dtex` is shared.

```lua
GetMod("LiveViewDev").Spawn()                 -- slot a rig at the camera spot (4 m ahead)
GetMod("LiveViewDev").SpawnScreen(5.5, 2.4)   -- screen-only panel 5.5 m ahead, 2.4 m to the side
```
The screen-only entity has no active camera/RTT of its own. In the test the slot-a panel and the screen both showed the same live image; when the slot-a rig followed the player (`Follow(0,1,4,0)`), the static screen followed the changing feed.

```redscript
LiveView.SpawnPanel(4.0, "16:9", 3.2, 90.0, 0);
LiveView.SpawnScreen(0, 5.5, 2.4);            -- screen reading slot 0's dtex
```

### 12.3 Moving recorder — drone / bodycam feed on a static screen
*Verified (Follow + screen; 2026-12-25).* The recorder rig's entity transform is the camera pose, so moving the rig moves the camera. A static screen shows the moving camera's view.

```lua
GetMod("LiveViewDev").Spawn()
GetMod("LiveViewDev").SpawnScreen(5.5, 2.4)
GetMod("LiveViewDev").Follow(0, 1, 4.0, 0.0)  -- recorder rig floats with the player; walk/turn
```
The world-anchored screen changed with every step/turn. Combine with 12.6 (display hidden) for a fully invisible moving recorder.

```redscript
LiveView.SpawnPanel(4.0, "16:9", 3.2, 90.0, 0);
LiveView.SpawnScreen(0, 5.5, 2.4);
// dev helper drives SetPanelPose each frame: LiveViewDev.Follow(0, 1, 4.0, 0.0)
```

### 12.4 One recorder → many renderers
*Verified (2026-12-25).* A `DynamicTexture` is one writer / many readers: every screen whose widget chain points at the slot's `.dtex` shows the same feed.

```lua
GetMod("LiveViewDev").Spawn()
GetMod("LiveViewDev").SpawnScreen(5.5, -2.8)  -- screen index 0
GetMod("LiveViewDev").SpawnScreen(5.5,  2.8)  -- screen index 1
GetMod("LiveViewDev").SpawnScreen(8.5,  0.0)  -- screen index 2
-- optional: GetMod("LiveViewDev").Follow(0, 1, 4.0, 0.0) -> all screens change together
```
```redscript
LiveView.SpawnPanel(4.0, "16:9", 3.2, 90.0, 0);
LiveView.SpawnScreen(0, 5.5, -2.8);
LiveView.SpawnScreen(0, 5.5,  2.8);
LiveView.SpawnScreen(0, 8.5,  0.0);
```

### 12.5 Screen attached to a moving object (player "tablet")
*Verified (2026-12-25).* A screen-only entity can be moved with an object each frame: `FollowScreen(index, on, dist, heightDelta)` keeps it floating in front of the player while it shows the recorder's live feed (a HUD panel / held screen).

```lua
GetMod("LiveViewDev").Spawn()                        -- recorder (slot a)
GetMod("LiveViewDev").SpawnScreenFor("a", 7.0, 2.4)   -- screen index 0
GetMod("LiveViewDev").FollowScreen(0, 1, 2.2, 0.3)    -- attach screen 0 to the player (2.2 m ahead, +0.3 m)
GetMod("LiveViewDev").ScreenInfo(0)                   -- valid=1, pos updates while moving
GetMod("LiveViewDev").FollowScreen(0, 0)              -- detach (stays where it is)
```
This is player-attachment via per-frame `SetScreenPose`. Attaching to a vehicle/NPC/prop (deferred) = feeding that object's world transform into the same `SetScreenPose` call.

### 12.6 Invisible recorder — pinhole camera / hidden camera
*Verified (2026-12-25).* `Display(slot, 0)` hides the slot panel's own mesh + widget **while the virtual camera + RTT keep recording** into the `.dtex`; screens reading it keep showing live video. `Display(slot, 1)` restores the panel.

```lua
GetMod("LiveViewDev").Spawn()                 -- slot a recorder panel 4 m ahead
GetMod("LiveViewDev").SpawnScreen(6.0, 2.4)   -- screen elsewhere
GetMod("LiveViewDev").Display(0, 0)           -- panel disappears completely; screen keeps live video
GetMod("LiveViewDev").Display(0, 1)           -- panel comes back (original size)
```
Hidden + moving recorder (invisible drone/bodycam):

```lua
GetMod("LiveViewDev").Display(0, 0)
GetMod("LiveViewDev").Follow(0, 1, 4.0, 0.0)  -- hidden recorder follows the player; screens show the moving view
```
Fixed pinhole at a world spot: spawn the rig with `SpawnAt(x, y, z, qi, qj, qk, qr, "16:9", 3.2, 0, 90)` at the desired camera pose, then `Display(0, 0)`; put screens anywhere with `SpawnScreenFor` + `SetScreenPose`.

```redscript
LiveView.SpawnPanelAt(x, y, z, qi, qj, qk, qr, "16:9", 3.2, 0, 90.0);
LiveView.SetPanelDisplayVisible(0, false);   // recorder keeps writing its dtex
LiveView.SpawnScreen(0, 6.0, 2.4);
```
> Note: a dedicated recorder-only asset (camera + RTT only, no mesh/WorldWidget components at all) is deferred to API design later; `Display(0,0)` is the runtime equivalent on the current full rigs.

### 12.7 Aspect / size changes at runtime
*Verified (2026-12-26; Respawn tearing fixed).* Replace the rig of a slot with another aspect preset at the same pose:

```lua
GetMod("LiveViewDev").Spawn()                 -- slot a 16:9 (3.2 × 1.8)
GetMod("LiveViewDev").Respawn(0, "2:1")       -- 3.2 × 1.6
GetMod("LiveViewDev").Respawn(0, "1:1")       -- 3.2 × 3.2
GetMod("LiveViewDev").Respawn(0, "4:3")       -- 3.2 × 2.4
GetMod("LiveViewDev").Respawn(0, "16:9")
```
```redscript
LiveView.ReplacePanel(0, "2:1", 3.2, 90.0);
```
The old rig's mesh is moved out of the world (no ghost mesh / no z-fighting). Runtime size/FOV/projection: `SetSize`, `SetFov`, `SetProjection`, `SetAreaMultiplier` → proposed `SetPanelSize`, `SetPanelFov`, `SetPanelProjection`, `SetPanelArea`.

### 12.8 Two independent recorder → screen pairs
*Built; pending retest after the per-slot screen filename fix.* Slot a face direction A, slot b face direction B; screen a reads slot a's dtex, screen b reads slot b's dtex.

```lua
-- reload save first for a clean state
GetMod("LiveViewDev").Spawn()                           -- slot a, 16:9, facing A
-- turn ~90° to face B:
GetMod("LiveViewDev").Spawn(4.0, "16:9", 3.2, 90, 1)    -- slot b, 16:9, facing B
GetMod("LiveViewDev").SpawnScreenFor("a", 6.0, 2.4)     -- screen 0 -> slot a dtex (a = lv_stream_a_169)
GetMod("LiveViewDev").SpawnScreenFor("b", 6.0, -2.4)    -- screen 1 -> slot b dtex (b = lv_stream_b_169)
```
Expected: screen 0 shows view A, screen 1 shows view B (screens are wired to 16:9 slot dtexes; spawn those slots as 16:9). `Follow(0, 1, 4.0, 0.0)` should change only screen 0.

### 12.9 Diagnostics (dev only)
- `SpawnShippedProbe()` / `Diag0()` / `Diag1()` / `Diag2()` — baselines against the shipped template and diagnostics (see README). Not part of the public API.
- `Status()`, `PanelInfo(slot)`, `ScreenInfo(index)` — counters/state for debugging.

### 12.10 Scenarios enabled only after deferred work
| Scenario | Needs |
|---|---|
| Panel showing an `.mp4` from disk | external video route (deferred item 4) |
| Panel showing an RTMP/HLS live stream | external decoder + texture upload (item 5) |
| Recorder object with no display components at all | recorder-only asset type |
| "Spawn a new pair with a brand-new camera/texture at runtime" | runtime resource creation or injection |
| Screen mounted on a vehicle/NPC that follows it | generic attach (feed object transform into `SetScreenPose`) |
| Recursive / portal-style views | (separate feature group) |

## 13. Implementation notes (v0.3.0, 2026-12-26)

What exists now in `mods\LiveView\src\redscript\LiveView.reds` and `LiveViewCore.cpp`:

- **Natives added:** `LiveView_Version`, `LiveView_SlotCount`, `LiveView_ScreenCount`, `LiveView_SpawnEntity(path, worldTransform, appearance)`, `LiveView_QueueSpawnProps(slot, width, height, fov)`, `LiveView_RespawnSlot(slot, aspectKey)`, `LiveView_SetProjectionPreset(slot, mode)`, plus the earlier `LiveView_*` primitives.
- **Spawning:** redscript `SpawnPanel` / `SpawnPanelAt` compute the player-relative pose and build the entity path (`base\liveview\panels\lv_<slot>_<aspect>.ent`), queue width/height/fov overrides, then call native `LiveView_SpawnEntity`. The native side invokes CET's RTTI-registered `exEntitySpawner.Spawn` (class `exEntitySpawner`, static function `Spawn`) through `RED4ext::ExecuteFunction` — i.e. spawning still relies on CET being installed (as before), but callers no longer need CET Lua.
- **Auto-activate:** in the `Entity::Assemble` capture hook, queued width/height/fov props are applied (`visualScale`, `projectionPlaneSize`, `fov` on RTT + vcam) and the rig is activated immediately (`SetPanelRenderEnabledLocked(panel, true)`). `Activate` is idempotent for an already-active panel.
- **ReplacePanel:** `LiveView_RespawnSlot` reads the current entity's root transform, hides + clears the old slot rig, then spawns the new aspect rig at the same pose (queued props were set just before).
- **Screens:** `SpawnScreen(slot, dist, side)` builds the screen-only entity path (`lv_screen_x.ent` for slot a / `lv_screen_b|c|d.ent` for b–d) at the player-relative pose; screen index = capture order as before.
- **ProjectionPreset:** computed natively from the panel's stored/current `visualScale` (`aspect` = `(1, height/width)`, `square` = `(1,1)`, `tv` = `(1,0.45)`).
- **Redscript note:** mod redscript has no `String == String` operator — string compares use `StrCmp(...) == 0` / `StrLen(...) == 0` (from the game's string library).
- **Not done yet:** manifest-driven pool / dynamic registry / allocator (`AcquirePanel` etc.), recorder-only asset type, and the deferred topics in section 9.

- **Attachment API (v0.3.1):** `LiveView.AttachRecorderToPlayer/Target(slot, dist, heightDelta)`,
  `LiveView.AttachRendererToPlayer/Target(index, dist, heightDelta)`, `LiveView.DetachRecorder/Renderer`,
  `LiveView.DebugPlayerPose()`; natives `LiveView_AttachPanel(slot, ref:GameObject target, dist, heightDelta,
  hideDisplay)`, `LiveView_DetachPanel`, `LiveView_AttachScreen`, `LiveView_DetachScreen`.
  Recorder attachment hides the panel's display (`displayEnabled=false`) so the recorder is invisible.
  Anchor pose: transform from the anchor entity; horizontal forward via the RTTI script function
  `GetWorldForward` (fallback: quaternion-rotated +X); per-frame updates run inside the RTT tick hook.
  Target = `GameInstance.GetTargetingSystem(gi).GetLookAtObject(player, true, true)`.
