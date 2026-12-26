# LiveView — standalone in-world live camera panels

A portal-free Cyberpunk 2077 (2.51) mod that renders a live engine camera view onto an in-world panel. It reuses the engine's own `entVirtualCameraComponent` + `entRenderToTextureCameraComponent` -> dedicated `DynamicTexture` -> Ink dynamic atlas -> `WorldWidgetComponent` -> mesh pipeline, with **no Portal scripts or gameplay code**.

**Status:** working in-game on CP2077 2.51 (EXE 3.0.5832351), verified by the user through 2026-12-26 (single/multiple panels, aspect presets/resize, separated recorder/renderer locations, one recorder → many screens, screen attached to player, hidden display / invisible recorder).

Documents in this folder:

- **Beginner guide** (what the topic is about, the approaches that failed, step-by-step walkthrough): [`docs\live_panel_guide\README.md`](docs/live_panel_guide/README.md)
- **API proposal** (class/member functions, naming, pool/allocation design, use-case scenarios): [`docs\API_DESIGN.md`](docs/API_DESIGN.md)
- **Development log & verified history** (status history, engine contract, verified findings, pending retests, exploration backlog, where traces live): [`docs\DEVLOG.md`](docs/DEVLOG.md)

## What is in this mod

- `LiveViewCore` (RED4ext v1 native plugin, v0.3.1):
  - hooks `ent::Entity::Assemble` (hash `2182550867`) and captures panel rigs by `virtualCameraName` (`liveview_cam_<a-d>_<169|21|11|43|diag1|diag2>` → slots 0..3; `virtual_camera_portal` → slot 0, aspect `ship`), plus screen-only entities by camera-name prefix `liveview_cam_screen` (screen index = capture order, up to 8);
  - disables the leftover cut-portal trigger areas / collider inherited from the shipped template;
  - owns RTT / virtual-camera activation, pose, size, FOV, projection-plane, screen-area and display-visibility controls; native functions callable through redscript.
- `LiveView` — small redscript wrapper (`LiveView.reds`): native declarations, `MakeWorldTransform(...)` for `exEntitySpawner.Spawn`, screen pose/info and display calls.
- `LiveViewDev` — CET Lua console helper (`GetMod("LiveViewDev")`): spawn at player-relative poses, auto-activate ~0.85 s after spawn, follow modes, status/info, dev diagnostics.
- `LiveView_Panels.archive` — 4 slots (`a`–`d`) × 4 aspect presets (`16:9`, `2:1`, `1:1`, `4:3`) = 16 independent rigs; each has a unique `virtualCameraName`, `DynamicTexture`, ink atlas/widget and entity template; plus 3 diagnostic rigs (`lv_d_diag0/1/2.ent`). No Portal script or gameplay component.
- `LiveView_SepProbe.archive` — 4 screen-only entities (one per slot, 16:9) that display a slot's `.dtex` at another place (no active camera/RTT of their own).

## Requirements

- Cyberpunk 2077 2.51 (`3.0.5832351`) with RED4ext 1.32.3, redscript, ArchiveXL and CET (for the `LiveViewDev` console commands).
- No Portal mod files are used. `CyberPortalCore` / `CyberPortalDev` can be absent.

## Build and deploy

From `I:\CyberPortal`:

```powershell
# 1. Build native plugin -> mods\LiveView\build\Release\bin\LiveViewCore.dll
#    Needs RED4ext.SDK 1.1.0 headers. Default SDK path: ..\..\third_party\red4ext-sdk
#    (override with -SdkDir <path-to-red4ext-sdk>).
.\mods\LiveView\scripts\build.ps1 -Configuration Release

# 2. Check redscript (uses the game's scc.exe; -GameDir overrides E:\Games\Cyberpunk2077)
.\mods\LiveView\scripts\check-redscript.ps1

# 3. Check CET Lua syntax (optional; uses Cheat Engine's lua53-64.dll by default,
#    pass a DLL path as second argument to override)
python .\mods\LiveView\tools\lua_check.py .\mods\LiveView\src\cet\LiveViewDev\init.lua

# 4. Generate assets (only needed if assets/templates or the generator changed).
#    Requires WolvenKit CLI 10.x; default path E:\CyberpunkModding\WolvenKitConsole\WolvenKit.CLI.exe
#    (override with --wk <path-to-WolvenKit.CLI.exe>).
python .\mods\LiveView\tools\build_assets.py            # 16 panel rigs -> build\archive\LiveView_Panels.archive
python .\mods\LiveView\tools\build_sep_probe.py         # 4 screen-only probes -> build\archive_sep\LiveView_SepProbe.archive

# 5. Deploy DLL + redscript + CET dev + both archives (-GameDir overrides E:\Games\Cyberpunk2077)
.\mods\LiveView\scripts\deploy.ps1
```

### What lives in this folder / external inputs

**Runtime:** every deployed file comes from this folder (DLL, `.reds`, CET `init.lua`, `LiveView_Panels.archive`, `LiveView_SepProbe.archive`, both built archives are already in `build\`). The only runtime requirements are the game and the standard mod stack: CP2077 2.51, RED4ext, redscript, CET, ArchiveXL. No other workspace folders are needed.

**Build/regenerate only (external tools):** Visual Studio C++ x64 Build Tools; RED4ext.SDK 1.1.0 headers (`-SdkDir`); WolvenKit CLI 10.x (`--wk`); the game's `scc.exe` (`-GameDir`); Cheat Engine's `lua53-64.dll` (optional Lua check).

**Docs in this folder:** `docs\API_DESIGN.md` (API proposal), `docs\live_panel_guide\README.md` (standalone beginner guide + its `code\` samples).

Deployed paths:

| Source | Game destination |
|---|---|
| `mods\LiveView\build\Release\bin\LiveViewCore.dll` | `red4ext\plugins\LiveViewCore\LiveViewCore.dll` |
| `mods\LiveView\src\redscript\LiveView.reds` | `r6\scripts\LiveView\LiveView.reds` |
| `mods\LiveView\src\cet\LiveViewDev\init.lua` | `bin\x64\plugins\cyber_engine_tweaks\mods\LiveViewDev\init.lua` |
| `mods\LiveView\build\archive\LiveView_Panels.archive` | `archive\pc\mod\LiveView_Panels.archive` |
| `mods\LiveView\build\archive_sep\LiveView_SepProbe.archive` | `archive\pc\mod\LiveView_SepProbe.archive` |

Native, redscript and archive changes require a full game restart. Only a Lua change can be tested via CET **Reload Mods** (F12 by default).

## In-game test commands (CET console)

Always call through `GetMod("LiveViewDev")` — bare `LiveViewDev.X()` does not resolve in the CET console.

```lua
-- Panels: slots 0..3 (or "a".."d"), aspects "16:9" (default), "2:1", "1:1", "4:3"
GetMod("LiveViewDev").Spawn()                        -- slot a, 16:9, 3.2 x 1.8 m, 4 m ahead; auto-activates ~0.9 s
GetMod("LiveViewDev").Spawn(4.0, "2:1", 3.2, 90, 1)  -- slot b, 2:1 (3.2 x 1.6 m)
GetMod("LiveViewDev").SpawnAt(x,y,z, qi,qj,qk,qr, aspect, width, slot, fov)  -- explicit world pose
GetMod("LiveViewDev").Respawn(0, "2:1")              -- replace slot a at the same pose (resizes)
GetMod("LiveViewDev").Respawn(0, "16:9")

-- Panel controls (slot)
GetMod("LiveViewDev").SetSize(0, 4.0, 2.25)          -- width, height in metres
GetMod("LiveViewDev").SetFov(0, 80)                  -- 20..140 (RTT + virtual camera)
GetMod("LiveViewDev").SetProjection(0, 1.0, 0.5625)  -- projectionPlaneSize
GetMod("LiveViewDev").ProjectionPreset(0, "aspect")  -- "aspect" (default) | "square" | "tv"
GetMod("LiveViewDev").SetArea(0, 2.0)                -- screenAreaMultiplier
GetMod("LiveViewDev").SetPose(0, x,y,z, qi,qj,qk,qr) -- move the panel rig (recorder + display)
GetMod("LiveViewDev").Display(0, 0)                  -- hide slot a's own panel only; recorder keeps running (1 = show)
GetMod("LiveViewDev").Follow(0, 1, 4.0, 0.0)         -- panel rig floats in front of the player; Follow(0, 0) stops

-- Screens (display-only entities reading a slot's dtex; 16:9 probes exist for slots a..d)
GetMod("LiveViewDev").SpawnScreen(5.5, 2.4)          -- screen-only reading slot a's dtex (= SpawnScreenFor("a", ...))
GetMod("LiveViewDev").SpawnScreenFor("b", 6.0, -2.4) -- screen-only reading slot b's dtex
GetMod("LiveViewDev").FollowScreen(0, 1, 2.2, 0.3)   -- screen index 0 floats with the player; FollowScreen(0, 0) stops
GetMod("LiveViewDev").ScreenInfo(0)                  -- screens=N index=0 valid=1 entity=... pos=(...)
-- screen pose: LiveView.SetScreenPose(index, x,y,z, qi,qj,qk,qr)  (redscript class, callable from Lua)

-- Status / diagnostics
GetMod("LiveViewDev").Status()
GetMod("LiveViewDev").PanelInfo(0)

-- Shipped-template baselines / diagnostics (dev only)
GetMod("LiveViewDev").SpawnShippedProbe()   -- shipped portal_4x8m.ent asset (camera name virtual_camera_portal)
GetMod("LiveViewDev").Diag0()               -- in-archive clone of the shipped template
GetMod("LiveViewDev").Diag1()               -- unique camera, shipped widget/dtex (not retested after fixes)
GetMod("LiveViewDev").Diag2()               -- unique camera, shipped dtex, custom atlas/widget (not retested after fixes)

-- Stop
GetMod("LiveViewDev").Stop(0)
GetMod("LiveViewDev").StopAll()
```

`GetMod("LiveViewDev").Help()` prints all commands to the CET console.


## Redscript API (v0.3.1)

The public API is the static class `LiveView` (`r6\scripts\LiveView\LiveView.reds`) — callable from redscript and from the CET console as `LiveView.<Func>(...)`. Full design: `docs\API_DESIGN.md`. Spawning uses the native core (CET's `exEntitySpawner` RTTI type), and a captured panel is **auto-activated** (no polling helper needed).

```redscript
// panels: slot 0..3, aspect "16:9" | "2:1" | "1:1" | "4:3"
LiveView.SpawnPanel(4.0, "16:9", 3.2, 90.0, 0);        // 4 m ahead, eye height, faces player; auto-activates on capture
LiveView.SpawnPanelAt(x, y, z, qi, qj, qk, qr, "2:1", 3.2, 1, 90.0);
LiveView.ReplacePanel(0, "1:1", 3.2, 90.0);             // same pose, new aspect
LiveView.StopPanel(0);
LiveView.StopAllPanels();
LiveView.ActivatePanel(0, true);

// controls
LiveView.SetPanelPose(0, x, y, z, qi, qj, qk, qr);
LiveView.SetPanelSize(0, 4.0, 2.25);
LiveView.SetPanelFov(0, 80.0);
LiveView.SetPanelProjection(0, 1.0, 0.5625);
LiveView.SetPanelProjectionPreset(0, "aspect");         // "aspect" | "square" | "tv"
LiveView.SetPanelArea(0, 2.0);
LiveView.SetPanelDisplayVisible(0, false);              // hide display; recorder keeps writing its dtex (invisible recorder)

// screens (display-only renderers reading a slot's dtex; 16:9 probes for slots a..d)
LiveView.SpawnScreen(0, 5.5, 2.4);                      // slot, dist ahead, side
LiveView.SetScreenPose(0, x, y, z, qi, qj, qk, qr);

// attachment: follow the player or the object you are pointing at (per-frame, native)
LiveView.AttachRecorderToPlayer(0, 4.0, 0.0);   // recorder follows player; its display is hidden automatically
LiveView.AttachRendererToPlayer(0, 2.2, 0.3);   // screen index 0 follows the player
LiveView.AttachRecorderToTarget(0, 3.0, 0.0);   // recorder follows the "look at" NPC/object (point at it first)
LiveView.AttachRendererToTarget(0, 1.5, 0.2);   // screen follows the pointed-at target
LiveView.DetachRecorder(0); LiveView.DetachRenderer(0);
LiveView.DebugPlayerPose();                     // player pos / forward / quaternion (tuning aid)

// info / runtime
LiveView.Version(); LiveView.Ping(); LiveView.Status();
LiveView.SlotCount(); LiveView.ScreenCount();
LiveView.PanelInfo(0); LiveView.GetScreenInfo(0);
LiveView.ResetRuntime();                                // also called on session init
LiveView.MakeWorldTransform(x, y, z, qi, qj, qk, qr);   // helper for exEntitySpawner.Spawn from Lua

// legacy aliases still work: Activate, SetPose, SetSize, SetFov, SetProjection, SetAreaMultiplier, SetDisplay, ClearSlot, ClearAll, ScreenInfo
```

> **Attachment caveat (NPC/target anchors):** `Attach*ToTarget` anchors are stored as raw entity pointers to the current "look at" object. **Detach (`DetachRecorder` / `DetachRenderer`) before the target NPC/object despawns, is destroyed, or streams out** (e.g. you walk far away) — a dangling anchor pointer can crash the game. Save/session load clears all attachments (`ResetRuntime` runs on CET `onInit`). `Attach*ToPlayer` anchors to the player, which is stable for the session.

CET console form: e.g. `LiveView.SpawnPanel(4.0, "16:9", 3.2, 90, 0)` → after ~1 s `PanelInfo(0)` shows valid=1 active=1 (auto-activated). The `LiveViewDev` commands above remain the dev/diagnostic layer.

## Logs

- Native plugin: `E:\Games\Cyberpunk2077\red4ext\plugins\LiveViewCore\LiveViewCore.log`
- CET dev mod: `E:\Games\Cyberpunk2077\bin\x64\plugins\cyber_engine_tweaks\mods\LiveViewDev\liveview_dev.log`
- Script compile: `E:\Games\Cyberpunk2077\r6\logs\redscript_rCURRENT.log`

If `ACTIVATE_TIMEOUT` appears in the CET log:
- Check `LiveViewCore.log` for `INSTALL_OK` and `CAPTURE`.
- Confirm `LiveView_Panels.archive` is in `archive\pc\mod` and ArchiveXL started without archive errors.
- Confirm `r6\logs\redscript_rCURRENT.log` compiled `LiveView\LiveView.reds`.

## Notes / limits

- Panel pool: 4 slots (`a`–`d`) × 4 aspect presets = 16 pre-generated rigs; 4 screen-only entities (slots a–d, 16:9 `.dtex` targets). Adding slots/aspects requires regenerating assets + constant changes — see `docs\API_DESIGN.md` §7.
- Spawn/assemble is asynchronous (~0.9 s): the dev Lua helper auto-activates once the entity is captured; other code should wait until `PanelInfo(slot)` is `valid=1`.
- `Stop` / `Respawn` turn the RTT off, blank the widget and move the panel's mesh out of the world (no ghost mesh / no z-fighting). `Display(slot, 0)` hides only the display while the recorder keeps writing the `.dtex`, so screens reading it stay live.
- No despawn exists in this CET build: stopped panel entities remain inert until the cell unloads. Screen-only entities are not tracked by `Stop`; reload a save to clear them.
- On save/session load `LiveViewCore` clears all captured state (`ResetRuntime`, called from CET `onInit`); slot/screen handles from before the load are invalid — spawn again.
- Screen entities are indexed in capture (spawn) order, up to 8; `ScreenInfo(index)` shows state and position.
- Attachments (`AttachRecorder*/AttachRenderer*`): the player anchor is stable for the session; **target anchors (look-at NPC/object) are raw entity pointers — detach before the target despawns/streams out**, or the game may crash. Save/session load clears all attachments.
- Target version: CP2077 2.51 build `3.0.5832351`. Offsets, RVAs and the `Entity::Assemble` / `SetTransform` hashes are version-specific.
- `SpawnShippedProbe()` / `Diag0..2()` are development baselines only; they use the shipped single-instance `virtual_camera_portal` camera and `portal_stream_texture_1x2.dtex`.
