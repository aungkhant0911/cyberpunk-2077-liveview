# Live camera views on in-world screens — a beginner's guide

*For first-time Cyberpunk 2077 mod makers. No prior knowledge of RED4ext, redscript, CET, WolvenKit or RTTI is assumed. This folder is self-contained: the guide plus the code it needs to reproduce **both working strategies**.*

**What is in this folder**

```text
mods\LiveView\docs\live_panel_guide\
  README.md                            <- this guide
  code\native\LivePanelCore.cpp        <- minimal RED4ext plugin (compile-tested against RED4ext.SDK 1.1.0)
  code\redscript\LivePanel.reds        <- redscript bridge: native declarations + WorldTransform builder
  code\LivePanelDev\init.lua           <- minimal CET console helper (spawn / info / on / off)
  code\tools\make_panel_assets.py      <- Strategy 2: clones the shipped rig into your own assets + archive
```

This guide is part of the full LiveView mod folder. The full, multi-slot implementation (4 slots × 4 aspects + screens, API proposal) is two levels up: `..\..\README.md` (mod docs, commands), `..\DEVLOG.md` (verified history, findings, backlog) and `..\API_DESIGN.md` (API proposal).

Everything here was exercised against **Cyberpunk 2077 2.51 (EXE 3.0.5832351)**. Field offsets, function RVAs and the `Entity::Assemble` hash are version-specific — re-verify after a game patch.

---

## 1. Preview — what is this about?

In-game TVs, monitors and video calls show moving pictures. This guide is about **putting a live, real-time view of the game world onto a screen object of your own** — a floating panel, a wall monitor, a magic mirror.

"Live" is the important word:

- It is **not** a pre-recorded video file or a looping texture.
- It is the game's own renderer drawing the 3D world from a camera you control, **every frame**, into a texture, and that texture is shown on a surface in the world.
- If a car drives by in front of the camera, you see the car on the panel. Turn the camera, and the panel view turns.

Cyberpunk 2077 already has all the machinery for this (in-game TVs, advertising screens, holocalls, some cut content use it), but the engine does not hand scripts a neat "render this camera onto that screen" button. To do it from a mod you reuse or recreate the exact combination of internal components the engine expects. There are two working ways to do it:

| # | Strategy | Idea | Effort | What you get |
|---|---|---|---|---|
| **1** | **Spawn the shipped panel entity** | The base game contains a complete entity (`portal_4x8m.ent`) that already holds the whole matched rig. Spawn it from CET and toggle its render-to-texture component on from a native plugin. | Small: ~250 lines of C++, 30 lines of redscript, 100 lines of Lua. No asset work. | An 8 × 4 m live panel. Fixed size/FOV/camera name; only one can be shown at a time. |
| **2** | **Clone the shipped rig into your own assets** | Copy that entity + its Ink widget/atlas + its DynamicTexture, rename the camera, give it your own paths/sizes/aspect, pack your own archive. | Medium: Strategy 1 code, plus running one Python script that edits and packs the assets. | Your own panels in any size/aspect; unique camera names so several panels can coexist. |

Everything needed to build both is in this folder. Sections 2–5 explain the machinery and one-time setup; sections 6–7 are the complete step-by-step recipes; section 8 explains the approaches that do **not** work (so you don't waste days on them).

### What "success" looks like

A panel spawned 4 metres ahead of you shows the street behind it — moving traffic, lighting, NPCs — from a fixed camera attached to the panel (not from your eyes). With Strategy 1 you get the shipped 8 × 4 m panel; with Strategy 2 you can generate your own 16:9 3.2 × 1.8 m panel.

---

## 2. The pipeline in one picture

The engine's live-panel machinery is four loosely coupled pieces that must all line up:

```text
3D world
   │
   ▼
entVirtualCameraComponent  (virtual camera: name X, transform, FOV, resolution, enabled)
   │   engine looks up camera X by name (the RTT only stores the name)
   ▼
entRenderToTextureCameraComponent  (RTT: virtualCameraName X, dynamicTextureRes, resolution, FOV, enabled)
   │   renders camera X's view every frame into the texture
   ▼
DynamicTexture  (.dtex)  — a GPU texture the renderer writes into
   │
   ▼
inkatlas (.inkatlas)     — an Ink texture atlas whose part "stream" has a dynamic-texture slot = the .dtex
   │
   ▼
inkwidget (.inkwidget)   — an Ink UI tree with an image widget sampling that atlas part
   │
   ▼
WorldWidgetComponent     — projects that widget onto a mesh; bound by component name (meshTargetBinding.bindName)
   │
   ▼
entMeshComponent         — the visible panel geometry (mesh + appearance + visualScale)
```

The details that matter:

- **`entVirtualCameraComponent`** — a virtual camera. It has a name (`virtualCameraName`, a `CName`), a resolution, a FOV, near/far, `drawBackground`, `isEnabled`, and — importantly — a transform, because it is a component on an entity (the entity's root transform plus the component's local transform). It is the camera that actually "sees" the world.
- **`entRenderToTextureCameraComponent`** — the RTT. It has `virtualCameraName` (must match the virtual camera's name), `dynamicTextureRes` (a resource path to the `.dtex`), `resolutionWidth`/`resolutionHeight`, `fov`, `renderingMode = Shaded`, feature flags, `renderFrequency`, `isEnabled`. The engine calls its per-frame tick and submit functions while it is enabled. It has **no transform/FOV of its own that governs the view** — the view comes from the named virtual camera. That is why a lone RTT does nothing.
- **`DynamicTexture` (.dtex)** — a tiny CR2W resource describing a GPU texture: `RGBA_Uint8_SRGB`, width/height, mip settings. Normal textures are baked pixels; a `.dtex` is a live render target.
- **Ink widget + atlas** — the game's UI system ("Ink"). The shipped manifest keeps the display text-free: a `.inkwidget` contains one image widget; its `textureAtlas` points to an `.inkatlas`; the atlas' part `stream` has a **dynamic texture slot** pointing at the `.dtex` (instead of a baked texture). The image therefore shows whatever the RTT wrote into the `.dtex`.
- **`WorldWidgetComponent`** — renders an Ink widget (`widgetResource`) onto a target mesh component (`meshTargetBinding`, matched by `bindName` = the mesh component's name). It has `sceneWidgetProperties.projectionPlaneSize` (a Vector2 that maps widget space onto the mesh plane), `screenAreaMultiplier`, and `isEnabled`.
- **`entMeshComponent`** — the visible surface: `mesh` (e.g. `common_holograms_a.mesh`), `meshAppearance` (e.g. `screen_ui`), `visualScale` (X = width, Y = 1, Z = height in metres).

Two components are paired by **name** (`virtualCameraName`); the widget is paired to the mesh by **name** (`bindName`); the widget, atlas and dtex are paired by **resource paths**. If any link is off (wrong name, shared name, wrong path), you get a blank panel with healthy-looking logs.

---

## 3. Tools and vocabulary

You need a small modding stack. All of it is free and standard for CP2077 modding.

| Tool | What it is | Used for here |
|---|---|---|
| **Cyberpunk 2077 2.51** (`3.0.5832351`) | the game | the target build; all RVAs/offsets below are for this version |
| **RED4ext** (1.32.3) | native plugin loader | loads `LivePanelCore.dll`; gives us hooking + native functions callable from redscript |
| **RED4ext.SDK** (1.1.0, `github.com/WopsS/RED4ext.SDK`) | C++ headers for RED4ext plugins | our plugin is compiled against `include\RED4ext\...` |
| **redscript** (ships with the game; `scc.exe` in `engine\tools\`) | game's own scripting language | declares the native functions we add, and builds a `WorldTransform` for Lua |
| **CET** (Cyber Engine Tweaks) | Lua mod loader + console | spawns the entity from the console, waits, calls our native toggle |
| **ArchiveXL** | archive loader mod | lets the game load our own `.archive` from `archive\pc\mod\` |
| **WolvenKit CLI 10.x** (`WolvenKit.CLI.exe`) | community resource converter/packer | extract / binary↔JSON / pack the `.ent`, `.inkwidget`, `.inkatlas`, `.dtex` assets |
| **Visual Studio Build Tools (C++ x64)** | compiler | builds `LivePanelCore.cpp` into a DLL (`cl` + `link`) |
| **Python 3.9+** (optional) | script language | only for Strategy 2's asset script; the editing can also be done by hand |

### Vocabulary

- **Entity / entity template (`.ent`)** — an object in the world. The `.ent` is a template listing its **components**. `exEntitySpawner.Spawn(templatePath, worldTransform, appearance)` creates an entity from it.
- **Component** — a small object owned by an entity (mesh, camera, collider, widget...). You find them in the entity's component list by RTTI type.
- **RTTI** — engine runtime type info. Through RED4ext you can ask `component->GetType()->IsA(class)` / `class->IsA(...)` and read typed fields.
- **CName** — a hashed string used across the engine (`virtualCameraName`, `bindName`, appearance `"default"`). In scripts: `CName.new("default")`.
- **CR2W / JSON** — WolvenKit's binary resource format and its JSON form. `WolvenKit.CLI.exe convert serialize <file>` = binary → `.json`; `convert deserialize <file.json>` = JSON → binary; `pack <dir> -o <outdir>` = folder → `.archive`.
- **RTT** — "render to texture".
- **WorldTransform** — position (Vector4) + orientation (Quaternion `i,j,k,r`). Lua cannot build one directly; our redscript helper `LivePanel.MakeWorldTransform(...)` does it.
- **CET console scoping** — in the CET console, bare global names from a mod chunk are not visible (`_G` is nil in its sandbox). Always call your mod through `GetMod("ModName").Function()`. Our mod returns a table named `LivePanelDev`, so the console calls are `GetMod("LivePanelDev").Spawn()` etc.

---

## 4. The code in this folder

All four files are complete, compile/parse-checked, and minimal. Read them alongside sections 6–7.

| File | What it is |
|---|---|
| [`code/native/LivePanelCore.cpp`](code/native/LivePanelCore.cpp) | RED4ext v1 plugin, ~430 lines. Hooks `ent::Entity::Assemble`; when an entity assembles whose RTT `virtualCameraName` equals `kCameraName`, it stores the RTT / virtual camera / mesh / world-widget pointers, disables the leftover cut-content triggers/collider, and registers four native functions: `LivePanel_Ping`, `LivePanel_Info`, `LivePanel_Activate(Int32)`, `LivePanel_Reset`. |
| [`code/redscript/LivePanel.reds`](code/redscript/LivePanel.reds) | Declares those natives (`public static native func LivePanel_...`), wraps them in `class LivePanel`, and adds `LivePanel.MakeWorldTransform(x,y,z, qi,qj,qk,qr) -> WorldTransform`. |
| [`code/LivePanelDev/init.lua`](code/LivePanelDev/init.lua) | CET console helper (returned as `LivePanelDev`). `Spawn([entityPath[, dist]])` reads the player pose, computes the transform (4 m ahead, eye height, rotated 180°), calls `exEntitySpawner.Spawn`, waits ~1 s for the engine to assemble the entity, then calls `LivePanel.Activate(1)`. Also `Info()`, `On()`, `Off()`. |
| [`code/tools/make_panel_assets.py`](code/tools/make_panel_assets.py) | Strategy 2 asset generator. Takes the 4 shipped files (extracted), converts them with WolvenKit, edits them for one panel (`--slot`, `--aspect`, `--width`, `--fov`), converts back, verifies the color fields survived, and packs `LivePanel_Panels.archive`. Run `python code\tools\make_panel_assets.py -h` for options. |

Two knobs select the strategy:

- In `LivePanelCore.cpp`: `constexpr const char* kCameraName = "virtual_camera_portal";` — keep it for Strategy 1, or set it to the camera name your Strategy 2 script generated (e.g. `livepanel_cam_a_169`).
- In `init.lua`: `Spawn()` with no argument spawns the shipped `portal_4x8m.ent`; pass your entity path for Strategy 2.

---

## 5. One-time setup

### 5.1 Where the files go

For the minimal example (both strategies use the same layout):

```text
<game>\red4ext\plugins\LivePanelCore\LivePanelCore.dll      <- compiled from code\native\LivePanelCore.cpp
<game>\r6\scripts\LivePanel\LivePanel.reds                  <- copied from code\redscript\LivePanel.reds
<game>\bin\x64\plugins\cyber_engine_tweaks\mods\LivePanelDev\init.lua   <- copied from code\LivePanelDev\init.lua
<game>\archive\pc\mod\LivePanel_Panels.archive              <- Strategy 2 only (output of make_panel_assets.py)
```

`<game>` is your install root (e.g. `E:\Games\Cyberpunk2077`).

### 5.2 Compile the plugin (tested commands)

Open an **x64 Native Tools Command Prompt for Visual Studio** (so `cl` and `link` are on `PATH`; it is `vcvars64.bat` from your VS Build Tools), `cd` into this guide's folder, and run (replace `<red4ext-sdk>` with your RED4ext.SDK checkout — in this repository it is `I:\CyberPortal\third_party\red4ext-sdk`):

```bat
cl /nologo /std:c++20 /EHsc /O2 /DNDEBUG /MD /W4 /c /DWIN32_LEAN_AND_MEAN /DNOMINMAX ^
   /I "<red4ext-sdk>\include" ^
   /I "<red4ext-sdk>\vendor\D3D12MemAlloc" ^
   code\native\LivePanelCore.cpp /Fo:LivePanelCore.obj
link /nologo /DLL /OUT:LivePanelCore.dll /IMPLIB:LivePanelCore.lib LivePanelCore.obj user32.lib
```

(If you only have the compiled SDK headers, any RED4ext SDK 1.1.0+ layout works; the two `/I` directories are `include` and `vendor\D3D12MemAlloc` from the SDK repo.)

Copy `LivePanelCore.dll` to `<game>\red4ext\plugins\LivePanelCore\LivePanelCore.dll`.

### 5.3 redscript and Lua

- **redscript**: copy `code\redscript\LivePanel.reds` to `<game>\r6\scripts\LivePanel\LivePanel.reds`. redscript compiles it automatically at game startup (`engine\tools\scc.exe` writes the modded script blob). Compile errors, if any, appear in `<game>\r6\logs\redscript_rCURRENT.log`.
- **Lua**: copy `code\LivePanelDev\init.lua` to `<game>\bin\x64\plugins\cyber_engine_tweaks\mods\LivePanelDev\init.lua`.

### 5.4 Restart and console

A **full game restart** is required whenever you add/change the DLL, the `.reds` or an `.archive`. A Lua-only change can be reloaded in-game via CET's **Reload Mods** (F12).

Open the CET console (default `~`) to type the commands in sections 6–7. All commands go through `GetMod("LivePanelDev")`:

```lua
GetMod("LivePanelDev").Spawn()        -- Strategy 1 (no argument: shipped panel path)
GetMod("LivePanelDev").Info()         -- what the native plugin currently holds
GetMod("LivePanelDev").Off()          -- toggle the RTT/virtual camera/mesh/widget off
GetMod("LivePanelDev").On()           -- toggle back on
```

> Note: `Off()` stops the RTT and blanks the widget, but the hologram mesh stays visible as a blank panel (an engine quirk: writing `mesh->isEnabled=false` or `visualScale` on a live mesh does not hide it — see pitfall 15). The full LiveView mod's `Display(slot,0)` hides the mesh completely by moving it out of the world while the recorder keeps running.

### 5.5 How the minimal code works (map to sections 6–7)

`LivePanelCore.cpp`:

1. **Load** — writes `LivePanelCore.log` next to the DLL, registers native functions in a post-RTTI callback, resolves `ent::Entity::Assemble` by its address hash `2182550867`, and hooks it (`sdk->hooking->Attach`).
2. **`OnAssemble`** — calls the original, then `CapturePanel(entity)`.
3. **`CapturePanel`** — walks `entity->components` and collects the four components by RTTI type (`entRenderToTextureCameraComponent`, `entVirtualCameraComponent`, `WorldWidgetComponent`, `entMeshComponent`). If the RTT's `virtualCameraName` equals `kCameraName` and all four exist, it disables every *other* enabled component on the entity (the leftover trigger areas/collider), stores the four pointers, and logs `CAPTURE ...`.
4. **`LivePanel_Activate(enabled)`** (from the console via redscript) — calls `CallVirtualCameraEnable` then `CallRttToggle`, enables the mesh and widget, and logs `ACTIVATE ...`.
   - `CallRttToggle`: `rtt->isEnabled = enabled;` then calls the RTT's **vtable slot 60** (the engine's toggle function, RVA `0x179C6A0` in 2.51) with the bool.
   - `CallVirtualCameraEnable`: sets `vcam->isEnabled` and calls its submit slot 48 (RVA `0x16D58B0`) if it was previously off; the shipped template already has the virtual camera enabled, so this is a no-op there.
5. **`LivePanel_Reset()`** — clears the stored pointers without touching them. Called by the Lua mod's `onInit` every session load, because component pointers from a previous save/session are stale (using them crashed the game in testing).
6. **`LivePanel_Info()`** — prints captured state, pointer values, names, enabled flags.

`init.lua`: `Spawn` builds a `WorldTransform` through the redscript helper, calls `exEntitySpawner.Spawn`, and waits ~1 s (spawn/assemble is asynchronous). Its `onUpdate` then reads `LivePanel.Info()` and, if `captured=1`, calls `LivePanel.Activate(1)`.

Why the rotation: the panel mesh is single-sided; from behind there is nothing to see. `front_facing_quat(qi,qj,qk,qr) = (-qj, qi, qr, -qk)` rotates the player's orientation 180° around the vertical axis, so the panel's front faces the player while its camera looks forward into the scene. Placement: `player + forward × distance`, with `z = playerZ + 1.58 − 1.6` (the template's camera/RTT sit 1.6 m above the entity root; the mesh centre is +2.0 m; 1.58 is eye height).

---

## 6. Strategy 1 — spawn the shipped panel entity (complete recipe)

The base game archives contain a self-contained 8 × 4 m panel entity used by cut content:

```text
base\gameplay\devices\portals\appearences\portal_4x8m.ent
```

It is a plain asset — no script, no gameplay. On **one entity** it holds the entire matched rig:

| Component | Name | Key fields |
|---|---|---|
| `entVirtualCameraComponent` | `virtual_camera_portal` | `virtualCameraName = virtual_camera_portal`, 2048×1024, FOV 100, near 0.1 / far 1000, `drawBackground=0`, **`isEnabled=1`** |
| `entRenderToTextureCameraComponent` | `render_to_texture_component` | **same** `virtualCameraName`, 2048×1024, FOV 100, `dynamicTextureRes = base\gameplay\gui\world\portals\portal_stream_texture_1x2.dtex`, `Shaded`, **`isEnabled=0`** |
| `entMeshComponent` | `stream_video_screen` | mesh `base\environment\decoration\advertising\holograms\common\common_holograms_a.mesh`, appearance `screen_ui`, `visualScale (8,1,4)`, AlwaysVisible LOD |
| `WorldWidgetComponent` | `stream_view_ui` | `widgetResource = base\gameplay\gui\world\portals\portal_1x2_ui.inkwidget`; `meshTargetBinding.bindName = stream_video_screen` |
| Ink chain | – | `portal_1x2_ui.inkwidget` (image `stream`) → `portal_textures_1x2.inkatlas` (part `stream`, dynamic slot) → `portal_stream_texture_1x2.dtex` |
| cut-content leftover | trigger areas, collider | disabled by `CapturePanel` (and `isEnabled=0` in Strategy 2 assets) |

The virtual camera and the RTT are siblings on the same entity with the same transform, the same name, the same resolution and FOV. The virtual camera is already enabled; only the RTT is off.

### Steps

1. Keep `kCameraName = "virtual_camera_portal"` in `code\native\LivePanelCore.cpp` (the default). Compile it and copy the three files to the game (section 5).
2. Start the game, load a save, stand in an open area (e.g. a street or plaza) and open the CET console.
3. Spawn the entity and wait ~1 s:

   ```lua
   GetMod("LivePanelDev").Spawn()
   ```

   Expected console output (in order): `[LivePanel] SPAWNED base\gameplay\devices\portals\appearences\portal_4x8m.ent at (...)`, then ~1 s later `[LivePanel] INFO captured=1 ...` and `[LivePanel] ACTIVATE captured=1 enabled=1 rttOn=1 vcamOn=1 meshOn=1 widgetOn=1`.
4. Look 4 m ahead: an 8 × 4 m holographic panel shows the street in front of the panel's camera, moving live.
5. Useful console commands:

   ```lua
   GetMod("LivePanelDev").Info()   -- e.g. captured=1 active=1 ... camName=virtual_camera_portal
   GetMod("LivePanelDev").Off()    -- stop rendering (rttOn=0 ...)
   GetMod("LivePanelDev").On()     -- start again
   ```

6. Check the native log `<game>\red4ext\plugins\LivePanelCore\LivePanelCore.log`:

   ```text
   LOAD LivePanelCore
   HOOK_OK assemble=0x...
   NATIVES_REGISTERED
   CAPTURE camera=virtual_camera_portal entity=0x... rtt=0x... vcam=0x... mesh=0x... widget=0x... rttRes=2048x1024 vcamRes=2048x1024 fov=100/100 rttOn=0 vcamOn=1 disabledExtras=3
   ACTIVATE captured=1 enabled=1 rttOn=1 vcamOn=1 meshOn=1 widgetOn=1
   ```

### What you should understand from this

- You did **not** create any camera or texture. You spawned an entity whose components were already paired by the game's authors, then called one engine toggle (RTT vtable slot 60) — after making sure the component pointers were captured in `Entity::Assemble`.
- The leftover cut-content components (`gameStaticTriggerAreaComponent` × 3 and `entSimpleColliderComponent` × 1 in this template) are switched off in `CapturePanel` (`disabledExtras=3` in the log — 3 enabled extras were found and disabled).

### Limitations (why Strategy 2 exists)

- **Single instance.** `virtual_camera_portal` and `portal_stream_texture_1x2.dtex` exist once in the game. Spawning a second panel overwrites the native capture and both panels fight over the same camera name and texture — they go blank or show each other's frames.
- **Fixed 8 × 4 m, 2:1, FOV 100.** The template's own `projectionPlaneSize` is `(1,1)` on a 2:1 mesh; at oblique angles this can look stretched.
- You cannot change the camera name / texture / widget without editing assets — that is Strategy 2.

### Troubleshooting (Strategy 1)

| Symptom | Likely cause / fix |
|---|---|
| No `LivePanelCore.log` at all | DLL not at `<game>\red4ext\plugins\LivePanelCore\LivePanelCore.dll`, or not a valid x64 DLL, or RED4ext did not load it. Check `<game>\red4ext\logs\red4ext-*.log`. |
| Log stops after `LOAD LivePanelCore`, no `HOOK_OK` | Game build mismatch (hash `2182550867` is for 2.51 / 3.0.5832351). |
| `Spawn()` prints `NO_REDSCRIPT_WRAPPER` | `LivePanel.reds` is not compiled: check it is in `<game>\r6\scripts\LivePanel\LivePanel.reds` and restart the game; look at `r6\logs\redscript_rCURRENT.log`. |
| `SPAWN_FAILED: ...` | Entity path wrong or the template didn't load; for Strategy 1 you don't need an archive — the template is in the base game. |
| `INFO captured=0 ...` after 1 s | The entity assembled but its RTT `virtualCameraName` didn't match `kCameraName` (or the spawn failed). Compare the camera name in the log / asset. |
| `captured=1`, `ACTIVATE ... rttOn=1`, but panel is black | Check you're looking at the panel front (it is single-sided; try `Spawn` again facing a different direction). If Strategy 2 assets were edited, run the color check (section 9, pitfall 1). |
| Two panels blank each other | Expected with Strategy 1; use Strategy 2 for multiple panels. |

---

## 7. Strategy 2 — clone the shipped rig into your own assets (complete recipe)

Goal: your own panel entity/assets with a **unique virtual-camera name**, **your own `.dtex`/`.inkatlas`/`.inkwidget`**, **your own size and aspect** — so several panels can coexist and nothing collides with the shipped template.

The principle: copy the shipped template's structure exactly and change only identifiers, paths and dimensions. Do not invent a new component arrangement.

### Step 1 — Extract the four shipped files

They live in `basegame_4_gamedata.archive`. This exact command was tested and extracts them with their game-folder layout:

```powershell
WolvenKit.CLI.exe extract "E:\Games\Cyberpunk2077\archive\pc\content\basegame_4_gamedata.archive" -o ".\originals" -r "portal_4x8m|portal_1x2_ui|portal_stream_texture_1x2|portal_textures_1x2"
```

Result:

```text
originals\base\gameplay\devices\portals\appearences\portal_4x8m.ent
originals\base\gameplay\gui\world\portals\portal_1x2_ui.inkwidget
originals\base\gameplay\gui\world\portals\portal_textures_1x2.inkatlas
originals\base\gameplay\gui\world\portals\portal_stream_texture_1x2.dtex
```

Keep these binaries untouched; the script copies them into a work folder. (If your WolvenKit build doesn't accept `extract`, the same thing is available in the WolvenKit GUI: open the archive, find the files, extract.)

### Step 2 — Run the asset generator

```powershell
python code\tools\make_panel_assets.py ^
  --originals ".\originals" ^
  --wk "E:\CyberpunkModding\WolvenKitConsole\WolvenKit.CLI.exe" ^
  --work ".\build" ^
  --out-archive-dir ".\out" ^
  --slot a --aspect 169 --width 3.2 --fov 90
```

It runs in about a minute (WolvenKit converts ~9 files), prints a `[make_panel]` line per step, and ends with something like:

```text
[make_panel] verify OK: 82 color fields intact; WorldWidget tintColor = 255,255,255,255
[make_panel] entity       : base\livepanel\panels\lp_a_169.ent
[make_panel] camera name  : livepanel_cam_a_169
[make_panel] texture      : base\livepanel\streams\lp_stream_a_169.dtex
[make_panel] archive      : .\out\LivePanel_Panels.archive
[make_panel] set kCameraName in LivePanelCore.cpp to: livepanel_cam_a_169
```

What the script does, in order (this is the complete list of edits — useful if you want to do it by hand or change something):

1. Copies the four extracted files into `build\originals\...` and runs **current** `WolvenKit.CLI.exe convert serialize <file>` on each to obtain JSON.
   - **Never use JSON exported by WolvenKit 9.1.1** (or any old export): it zeroed every `Color` field — see pitfall 1.
2. Edits the JSON for your panel (`slot = a`, `aspect = 169`, `width = 3.2`, `fov = 90`):
   - **`.ent`**
     - Replaces the camera name `virtual_camera_portal` with `livepanel_cam_a_169` **everywhere** it occurs (component fields and embedded copies; a string replace on the JSON does this).
     - Replaces the widget path with `base\livepanel\gui\lp_widget_a_169.inkwidget` and the dtex path with `base\livepanel\streams\lp_stream_a_169.dtex`.
     - `entRenderToTextureCameraComponent`: `resolutionWidth/Height` = 1920 / 1080, `fov = 90`, `isEnabled = 0`, `renderingMode = Shaded`, `renderFrequency = 1`, `renderPhase = 0`, `streamingDistance = 1`, `aspectRatio = 0`, `zoom = 1`, `motionBlurScale = 1`, features: AA/reflections/SSAO = `RTFP_All`, depthOfField/motionBlur = `RTFP_All`, stereo = 0, localShadows = 1, renderDecals = 1, renderParticles = 1, contactShadows = 0, renderForwardNoTXAA = 0.
     - `entVirtualCameraComponent`: same resolution, same `fov = 90`, `isEnabled = 1`, `drawBackground = 0`, `zoom = 1`, `motionBlurScale = 1`.
     - `entMeshComponent` `stream_video_screen`: `visualScale = (3.2, 1, 1.8)` (X = width metres, Y = 1, Z = height metres); `autoHideDistance = 250`; `LODMode = AlwaysVisible`; `isEnabled = 1`.
     - `WorldWidgetComponent` `stream_view_ui`: `isEnabled = 1`; `widgetResource` → your widget; `sceneWidgetProperties.projectionPlaneSize = (1, height/width)` = `(1, 0.5625)`; `isAlwaysVisible = 1`; `screenAreaMultiplier = 1`; interaction fields neutral (as in the script).
     - Every other component (the 3 trigger areas and the collider) gets `isEnabled = 0`.
   - **`.inkwidget`** — replaces the atlas path with `base\livepanel\gui\lp_atlas_a_169.inkatlas`; sets the root `inkCanvasWidget.size` to the canvas size for the aspect (3840 × 2160 for 16:9). It leaves layout anchors/other properties untouched (changing the root anchor from `TopLeft` to something else broke rendering in testing).
   - **`.inkatlas`** — replaces the dtex path with `base\livepanel\streams\lp_stream_a_169.dtex`.
   - **`.dtex`** — sets `width`/`height` = 1920 / 1080; keeps `dataFormat = RGBA_Uint8_SRGB`, `mipChain = 0`, `samplesCount = 1`, `scaleToViewport = 0`.
3. Writes the edited JSON to the staging tree `build\LivePanel_Panels\base\livepanel\...` and runs `convert deserialize` on each (JSON → binary CR2W), then deletes the JSON sources.
4. **Verifies the colour fields survived** — copies the compiled `.ent`, serializes it back to JSON (`build\verify\lp_a_169.ent.json`), compares all 82 `Color` values in order with the original template (they must match), and counts that `WorldWidgetComponent.tintColor` is `255,255,255,255`. If not, it aborts.
5. Packs `build\LivePanel_Panels` with `WolvenKit.CLI.exe pack` into `out\LivePanel_Panels.archive`.

Aspect table (used by the script; texture == ink canvas aspect == mesh aspect):

| `--aspect` | Texture | Ink canvas | 3.2 m-wide physical panel |
|---|---|---|---|
| `169` | 1920×1080 | 3840×2160 | 3.2 × 1.8 m |
| `21` | 2048×1024 | 3840×1920 | 3.2 × 1.6 m |
| `11` | 1024×1024 | 2160×2160 | 3.2 × 3.2 m |
| `43` | 1440×1080 | 2880×2160 | 3.2 × 2.4 m |

### Step 3 — Deploy the archive and point the plugin at your camera name

1. Copy `out\LivePanel_Panels.archive` to `<game>\archive\pc\mod\LivePanel_Panels.archive` (ArchiveXL is required to load archives from `archive\pc\mod`).
2. Edit `code\native\LivePanelCore.cpp`:

   ```cpp
   constexpr const char* kCameraName = "livepanel_cam_a_169";
   ```

3. Rebuild, copy the new `LivePanelCore.dll` into `<game>\red4ext\plugins\LivePanelCore\`, and restart the game.

### Step 4 — Spawn your own panel

```lua
GetMod("LivePanelDev").Spawn("base\\livepanel\\panels\\lp_a_169.ent")
```

Expect: `[LivePanel] SPAWNED ...`, then ~1 s later `INFO captured=1 ... camName=livepanel_cam_a_169` and `ACTIVATE ... rttOn=1 vcamOn=1 ...`. You should now see a 3.2 × 1.8 m (16:9) live panel, with the camera 4 m ahead at eye height.

### Step 5 — More panels

Run the script again with other values, e.g.:

```powershell
python code\tools\make_panel_assets.py --originals ".\originals" --wk "<...WolvenKit.CLI.exe>" ^
  --work ".\build_b" --out-archive-dir ".\out_b" --slot b --aspect 21 --width 3.2 --fov 90
```

That produces `base\livepanel\panels\lp_b_21.ent` with camera name `livepanel_cam_b_21` and its own dtex/atlas/widget. Deploy; spawn with the second path.

**Note on the minimal plugin:** `LivePanelCore.cpp` keeps a single `g_panel` and matches one exact `kCameraName`, so the minimal code shows one panel at a time. To run several panels simultaneously you match a name pattern and keep per-slot state — that is what the full `mods\LiveView` implementation does (`liveview_cam_<slot>_<aspect>` → slots 0..3; see `mods\LiveView\src\native\LiveViewCore\LiveViewCore.cpp`). The asset/recipe mechanics are identical.

### Troubleshooting (Strategy 2)

| Symptom | Likely cause / fix |
|---|---|
| `SPAWN_FAILED` when spawning `base\livepanel\...` | Archive not in `<game>\archive\pc\mod\`, ArchiveXL not installed/loaded, or the entity path doesn't match what the script printed. |
| `captured=0` after Spawn | Your `.ent`'s virtual camera name doesn't match `kCameraName` (default is `virtual_camera_portal` — for your assets set it to the printed `livepanel_cam_<slot>_<aspect>` and rebuild the plugin). |
| `captured=1`, `ACTIVATE ... rttOn=1`, blank panel | Colors were zeroed during asset generation: rerun the script and look for `verify OK ... 82 color fields intact`; also try a fresh current-WolvenKit export. Check the panel is not facing away (you spawn it 4 m ahead facing you). |
| Panel is there but squashed/stretched at a normal angle | Your texture/canvas/physical-size aspects don't match: keep texture aspect == canvas aspect == mesh aspect (see table), and `projectionPlaneSize = (1, height/width)`. |
| Script aborts `VERIFY FAILED: Color fields changed` | The JSON round trip zeroed colors (bad/old WolvenKit export or old templates). Make sure the files in `originals\` are the extracted binaries and `--wk` is WolvenKit 10.x; re-serialize fresh. |
| `python` says a module is missing | The script uses only the standard library (Python 3.9+). |

---

## 8. What does not work (learned the hard way — don't repeat these)

Two other approaches look reasonable on paper and were tried extensively. Both fail; understanding why saves a lot of time.

### Approach A — push the render texture into an existing screen material (material parameter / decals)

Idea: find a screen material with a texture parameter (e.g. `screen_advert.mi`'s `UIRenderTexture`), write the RTT's texture into that parameter (or draw the texture onto surfaces as a decal), and let the normal material shader display it.

What actually happened:

- An injected RTT did tick and load its DynamicTexture, but binding the texture into `screen_advert.mi` produced black screens.
- `screen_advert.mi`'s shader has no decal vertex factory, so using it as a decal material is invalid (crash); a real decal material (`paint_patch_a_lime_green.mi`) attached, carried the right layer mask, and still drew nothing visible. Decals are not a display path for a live texture.
- The global TV texture `base\gameplay\gui\global_tv\studio_dynamic_texture.dtex` is written by the game's own TV/advert systems; using it as your target makes your image and the game's TV content fight over the same texture (stale/black/area-dependent results).

Why: you're trying to bolt a render target onto a shader path that was never meant to display it. The engine already has a display path for UI textures on world surfaces — the Ink widget chain used by Strategy 1/2.

### Approach B — build the camera rig out of injected components on a plain entity

Idea: spawn a safe marker entity, hook `Entity::Assemble`, create an `entRenderToTextureCameraComponent` via RTTI, attach it, set fields (camera name, dtex, resolution, FOV, Shaded, ...), and also create/enable an `entVirtualCameraComponent` with the same name and some transform; toggle and look at a screen.

What actually happened:

- The components were real: the engine ticked the RTT every frame, it submitted every frame, counters climbed, the `.dtex` loaded — and the panel stayed black.
- Every combination tried (camera and RTT on the same entity vs separate entities, various FOVs, resolutions, render modes, `drawBackground`, zoom, near/far, enabling the virtual camera via its submit slot) produced nothing visible.
- Key insight from reading the engine's submit function: the RTT reads only its own `virtualCameraName`; it has **no transform/FOV of its own** — it renders purely from the named virtual camera. A "bare" RTT attached after the entity assembled is fragile on top of that: fields you don't set default to zero, and the virtual camera must actually be enabled/submitted for its name to produce a view.
- On top of that, the shared global TV texture and a hacked display path (Approach A) were still in the picture.

Why: injecting components after `Assemble` means nothing wires them the way the engine's shipped templates are wired. The shipped panel entity (one entity, matched camera+RTT siblings, dedicated dtex, Ink widget display) already has the exact arrangement the renderer likes. Start from it (Strategy 1) and clone it (Strategy 2).

---

## 9. Pitfalls checklist

1. **Blank screen with perfectly healthy logs → check colors first.**
   - The 2026-12-22 JSON template exports came from WolvenKit **9.1.1**, which wrote **0 for every `Color` field**. Deserializing them baked zeros into the cloned `.ent`: `WorldWidgetComponent.tintColor` became `(0,0,0,0)` instead of `(255,255,255,255)`. Result: mesh visible, RTT ticks/submits, dtex loads, widget + `bindName` present — the widget simply composites fully transparent.
   - Fix: export the shipped binaries with **current WolvenKit** (10.x nightly); a round trip of a fresh WK10 export through `deserialize` → `serialize` keeps all colors (verified: 82/82 color fields).
   - Check after every asset regeneration: re-serialize the compiled `.ent` and confirm `tintColor = 255,255,255,255`. Our `make_panel_assets.py` does this check automatically.
2. **Two panels blank each other** → same `virtualCameraName` and/or same `.dtex`. Every simultaneous panel needs its own camera name, own `.dtex`, own atlas/widget. (The shipped template has a single name/texture — fine for one panel only.)
3. **Shared TV texture** (`studio_dynamic_texture.dtex`) → other game systems write it. Use your own `.dtex`.
4. **RTT alone has no camera** → `entRenderToTextureCameraComponent` renders from the named `entVirtualCameraComponent` only. Keep the pair siblings on one entity with the same name, transform, resolution, FOV, and the virtual camera enabled.
5. **Activation is asynchronous** → `exEntitySpawner.Spawn` returns before the entity exists in the world. Wait ~1 s (or poll `Info()` for `captured=1`) before calling `Activate`.
6. **Stale component pointers across save/session loads** → clear cached pointers at session start (`LivePanel.Reset()` is called from `init.lua`'s `onInit`). Keeping old RTT/vcam pointers across a reload crashed in testing. Also avoid storing ref-counted `RED4ext::Handle<Entity>` in long-lived state — see pitfall 16.
7. **CET console scoping** → use `GetMod("LivePanelDev").Spawn()`, not `LivePanelDev.Spawn()`. In CET's Lua sandbox `_G` is nil, so bare globals from your mod chunk aren't visible in the console.
8. **The panel is single-sided** → spawn it rotated to face the player (180° yaw flip: `(qi,qj,qk,qr) → (-qj, qi, qr, -qk)`); from behind there is nothing to see.
9. **Leftover cut-content components** → the shipped template carries 3 trigger areas and a collider. Disable them in the asset (`isEnabled=0`) and again at capture (our plugin does).
10. **Placement vs camera height** → in the template the virtual camera/RTT sit **+1.6 m** above the entity root and the mesh centre sits at **+2.0 m**. Spawning the root at `playerZ + 1.58 − 1.6` puts the camera at eye height.
11. **Ink widget layout** → only resize the root `inkCanvasWidget.size` to the canvas resolution matching your aspect. Don't change layout anchors (changing the root anchor from `TopLeft` broke rendering in testing).
12. **Texture/canvas/mesh aspect must agree** → texture width:height == Ink canvas width:height == physical panel width:height; and set `projectionPlaneSize = (1, height/width)`. Mixing aspects gives squashed or stretched images.
13. **WolvenKit CLI quirks** → it prints "Long path support is disabled" (harmless); `convert` handles one file per invocation (~1.5 s each). `pack <folder>` names the archive after the folder (we stage in a folder called `LivePanel_Panels` so the archive is `LivePanel_Panels.archive`).
14. **After adding/changing DLL, redscript or archive → full game restart.** Only Lua changes can be reloaded in-game with CET's Reload Mods (F12).
15. **Hiding a panel at runtime: `isEnabled=false` / `visualScale` do NOT hide an already-created mesh.** On a live `entMeshComponent`, writing `mesh->isEnabled = false` (and even shrinking `visualScale` to 0.00001) leaves the hologram mesh rendered — you get a blank "turned off" panel silhouette. To really hide it:
    - `WorldWidgetComponent.isEnabled = false` blanks the widget; **move the mesh out of the world** by offsetting its `localTransform.Position.Z` by −5000 via `entIPlacedComponent::SetTransform` (restore +5000). Note `SetTransform` on a transform-bound component writes the **local** transform (`world = entity root + local`); reading `worldTransform` and adding +5000 restores to the wrong place.
    - This also matters when replacing a panel at the same pose: an old blank mesh left in place z-fights the new panel → black rectangles/triangles flickering. Always move the old display out (the full mod does this in `DisablePanelLocked`).
16. **Don't hold `RED4ext::Handle<Entity>` across save reloads.** On Load Game the old world is torn down before CET `onInit` runs; ref-counted handles to old entities were the likely cause of crashes during reload/reset. The full mod stores raw `ent::Entity*` pointers (no refcount traffic) and clears all state in `ResetRuntime` from `onInit`.

---

## 10. Cheat sheet — fields, offsets, RVAs (CP2077 2.51, build 3.0.5832351)

Offsets are from the component base pointer. They are **version-specific**; after a game update re-derive them (or use the RED4ext SDK's typed struct members, which is what `LivePanelCore.cpp` does via `RED4ext::ent::...` / `RED4ext::WorldWidgetComponent`).

### Component fields

| Component | Field | Offset |
|---|---|---|
| `entRenderToTextureCameraComponent` | `dynamicTextureRes` (resource path; hash at +0x0) | `+0x1E0` |
| | resolution width / height | `+0x258` / `+0x25C` |
| | `virtualCameraName` (CName) | `+0x270` |
| | `renderingMode` / `renderingQuality` | `+0x2A0` / `+0x2A4` |
| | feature flags | `+0xA51..+0xA5B` |
| | `streamingDistance` / `aspectRatio` / `renderFrequency` | `+0xA34` / `+0xA38` / `+0xA48` |
| | `isEnabled` | `+0x8B` |
| `entVirtualCameraComponent` | `virtualCameraName` (CName) | `+0x1E0` |
| | resolution width / height | `+0x1E8` / `+0x1EC` |
| | `drawBackground` | `+0x1F0` |
| | `fov` / `zoom` / near / far / motionBlurScale | `+0x128` / `+0x15C` / `+0x168` / `+0x16C` / `+0x170` |
| | `isEnabled` | `+0x8B` |
| `WorldWidgetComponent` | `meshTargetBinding` handle (bindName at +0x68, enabled +0x30) | `+0x200` |
| | `widgetResource` (resource path; hash at +0x0) | `+0x2D0` |
| | `sceneWidgetProperties` (projectionPlaneSize at +0x30C) | `+0x300` |
| | `screenAreaMultiplier` | `+0x294` |
| | `isEnabled` | `+0x8B` |
| `entMeshComponent` | `mesh` (ResourceRef) | `+0x150` |
| | `visualScale` | `+0x178` |
| | `meshAppearance` | `+0x190` |
| | `isEnabled` | `+0x8B` |

### Engine functions

| Function | RVA / hash | Notes |
|---|---|---|
| RTT per-frame tick | RVA `0x179C490` | engine calls while enabled |
| RTT render submit | RVA `0x179E140` | reads `virtualCameraName`; builds the render request |
| RTT enable (loads the DynamicTexture) | RVA `0x179C120` | |
| RTT disable | RVA `0x179C150` | |
| RTT vtable slot 60 — toggle | RVA `0x179C6A0` | call with `(rtt, enabled ? 1 : 0)`; sets `isEnabled` anyway in our code |
| Virtual-camera submit (vtable slot 48) | RVA `0x16D58B0` | sends the camera view for its name; called only when enabling a previously-off virtual camera |
| Virtual-camera disable (vtable slot 50) | via vtable | call after setting `isEnabled=false` |
| `ent::Entity::Assemble` | RED4ext address hash `2182550867` | hook target; resolved with `RED4ext::UniversalRelocBase::Resolve` |
| `ent::IPlacedComponent::SetTransform` | RED4ext address hash `1828854026` | optional, for moving a component |

### `exEntitySpawner` from CET

```lua
local wt = LivePanel.MakeWorldTransform(x, y, z, qi, qj, qk, qr)  -- redscript helper
exEntitySpawner.Spawn("base\\livepanel\\panels\\lp_a_169.ent", wt, CName.new("default"))
```

- `CName.new("default")` selects the template's default appearance; passing it is optional if the template has no alternative appearances.
- `wt` is a `WorldTransform` (position Vector4 + orientation Quaternion `i,j,k,r`). Lua can't build it directly, hence the redscript helper.
- Spawn is async: the entity assembles roughly a second later, which is when `Entity::Assemble` (and our hook) runs.

---

## 11. Going further

Once your own panel works, the same machinery scales:

- **The full mod (two levels up: `..\..\`)** — matches camera names by pattern (`liveview_cam_<slot>_<aspect>` → slots 0..3), keeps four independent panel rigs across 4 aspect presets (16 rigs) plus four screen-only probe entities that read a slot's `.dtex`. It adds: runtime replace/resize (`Respawn`), pose/size/FOV/projection/area setters, **hidden display** (`Display(slot, 0)` — recorder keeps running while the panel is invisible), **separate screen-only renderers** (`SpawnScreen`/`SpawnScreenFor`, `FollowScreen`, `SetScreenPose`/`ScreenInfo` — recorder and renderer can be in different places, one recorder can feed many screens, screens can follow the player), and diagnostics. Its `..\..\tools\build_assets.py` is the multi-panel version of `code\tools\make_panel_assets.py`; the native source is `..\..\src\native\LiveViewCore\LiveViewCore.cpp`; API proposal: `..\API_DESIGN.md` (use-case scenarios in §12).
- **Panel size at runtime** — in the RTT/mesh components: `mesh->visualScale = (width, 1, height)` and `widget->sceneWidgetProperties.projectionPlaneSize = (1, height/width)`.
- **Field of view** — write the same `fov` to both the RTT and the virtual camera.
- **Pose** — move the entity root (e.g. with the entity's transform component), don't move the camera child separately; it is bound to the entity transform.
- **Projection experiments (deferred)** — `projectionPlaneSize` is the knob for oblique-angle stretching: default `(1, height/width)`; the shipped template used `(1,1)` (2:1 mesh) and some TV widgets use `(1,0.45)`. The oblique-angle stretch investigation was **parked on 2026-12-26** (later stage).
- **The shipped holocall camera** — the game's video-call system uses the same RTT machinery via `gameuiHolocallCameraComponent` (a subclass of `entRenderToTextureCameraComponent` that only adds phone-manager bookkeeping); its `virtualCameraName` is `Virtual_Camera` and it renders from the active main camera. Not needed for panels, but good to know the pattern is the same.

### Status of the follow-up topics (updated 2026-12-26)

The 2026-12-25 exploration list has since been tested in-game:

| Topic | Status |
|---|---|
| Separate recorder and renderer locations (security-camera / drone feed) | **Verified** — a screen-only entity anywhere reading a slot's `.dtex` shows its feed |
| One recorder → multiple renderers | **Verified** — several screen-only panels at once |
| Screen attached to a moving object (player) | **Verified** — `FollowScreen(index, on, dist, heightDelta)` |
| Invisible recorder (pinhole camera) | **Verified** — hide the display (`Display`) while vcam + RTT keep recording |
| Aspect presets / `Respawn` at runtime | **Verified** (accidental z-fighting tearing fixed 2026-12-26) |
| Multiple independent recorder+renderer pairs | Multi-slot panels verified; per-slot screens built, retest pending |
| External video files (`.mp4`) and live network streams | Not solved — no engine path known yet (deferred) |
| Oblique-angle stretch / projection tuning | Deferred to a later stage (2026-12-26) |

Details: `..\DEVLOG.md` ("Exploration backlog"), `..\API_DESIGN.md` §12, and `docs\ENGINE_NOTES.md` at the workspace root.

### Suggested order for your first session

1. Build the plugin, copy the three files, restart.
2. `GetMod("LivePanelDev").Spawn()` → confirm the 8 × 4 m shipped panel shows the street; check `LivePanelCore.log` for `HOOK_OK` / `CAPTURE` / `ACTIVATE`.
3. Run the extract command + `make_panel_assets.py`, check for `verify OK ... 82 color fields intact`.
4. Deploy the archive, set `kCameraName = "livepanel_cam_a_169"`, rebuild plugin, restart.
5. `GetMod("LivePanelDev").Spawn("base\\livepanel\\panels\\lp_a_169.ent")` → 3.2 × 1.8 m live panel.
6. Optional: generate `--slot b --aspect 21` and experiment with multiple panels (extend the plugin capture to accept a pattern and keep per-slot state, as in `mods\LiveView`).

*End of guide.*
