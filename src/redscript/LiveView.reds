// LiveView — public API + native bridge (LiveViewCore.dll).
// Design: mods\LiveView\docs\API_DESIGN.md
//
// All functions are static on class LiveView. Old names (SetPose, SetSize, Activate, ClearSlot,
// MakeWorldTransform, ...) stay available as aliases at the bottom of the class.

// ======================= native functions (LiveViewCore.dll) =======================

public static native func LiveView_Version() -> String
public static native func LiveView_Ping() -> String
public static native func LiveView_Status() -> String
public static native func LiveView_SlotCount() -> Int32
public static native func LiveView_ScreenCount() -> Int32
public static native func LiveView_PanelInfo(slot: Int32) -> String
public static native func LiveView_Activate(slot: Int32, enabled: Int32) -> String
public static native func LiveView_SetPose(slot: Int32, x: Float, y: Float, z: Float, qi: Float, qj: Float, qk: Float, qr: Float) -> String
public static native func LiveView_SetScreenPose(index: Int32, x: Float, y: Float, z: Float, qi: Float, qj: Float, qk: Float, qr: Float) -> String
public static native func LiveView_ScreenInfo(index: Int32) -> String
public static native func LiveView_SetSize(slot: Int32, width: Float, height: Float) -> String
public static native func LiveView_SetFov(slot: Int32, fov: Float) -> String
public static native func LiveView_SetProjection(slot: Int32, x: Float, y: Float) -> String
public static native func LiveView_SetProjectionPreset(slot: Int32, mode: String) -> String
public static native func LiveView_SetAreaMultiplier(slot: Int32, value: Float) -> String
public static native func LiveView_SetDisplay(slot: Int32, enabled: Int32) -> String
public static native func LiveView_ClearSlot(slot: Int32) -> String
public static native func LiveView_ClearAll() -> String
public static native func LiveView_ResetRuntime() -> String
public static native func LiveView_SpawnEntity(path: String, transform: WorldTransform, appearance: String) -> String
public static native func LiveView_QueueSpawnProps(slot: Int32, width: Float, height: Float, fov: Float) -> String
public static native func LiveView_RespawnSlot(slot: Int32, aspectKey: String) -> String
public static native func LiveView_AttachPanel(slot: Int32, target: ref<GameObject>, dist: Float, heightDelta: Float, hideDisplay: Int32) -> String
public static native func LiveView_DetachPanel(slot: Int32) -> String
public static native func LiveView_AttachScreen(index: Int32, target: ref<GameObject>, dist: Float, heightDelta: Float) -> String
public static native func LiveView_DetachScreen(index: Int32) -> String

// ======================= public API =======================

public class LiveView {
    // ---- helpers ----

    // "16:9" / "169" -> "169"; "2:1" -> "21"; "1:1" -> "11"; "4:3" -> "43"; else "".
    private static func AspectKey(aspect: String) -> String {
        if (StrCmp(aspect, "16:9") == 0 || StrCmp(aspect, "169") == 0) { return "169"; }
        if (StrCmp(aspect, "2:1") == 0 || StrCmp(aspect, "21") == 0) { return "21"; }
        if (StrCmp(aspect, "1:1") == 0 || StrCmp(aspect, "11") == 0) { return "11"; }
        if (StrCmp(aspect, "4:3") == 0 || StrCmp(aspect, "43") == 0) { return "43"; }
        return "";
    }

    // Width / height for an aspect string (0 when unknown).
    private static func AspectRatio(aspect: String) -> Float {
        if (StrCmp(aspect, "16:9") == 0 || StrCmp(aspect, "169") == 0) { return 1.7777778; }
        if (StrCmp(aspect, "2:1") == 0 || StrCmp(aspect, "21") == 0) { return 2.0; }
        if (StrCmp(aspect, "1:1") == 0 || StrCmp(aspect, "11") == 0) { return 1.0; }
        if (StrCmp(aspect, "4:3") == 0 || StrCmp(aspect, "43") == 0) { return 1.3333334; }
        return 0.0;
    }

    // Slot index 0..3 -> "a".."d"; else "".
    private static func SlotLetter(slot: Int32) -> String {
        if (slot == 0) { return "a"; }
        if (slot == 1) { return "b"; }
        if (slot == 2) { return "c"; }
        if (slot == 3) { return "d"; }
        return "";
    }

    // ---- 1. runtime & discovery ----

    public static func Version() -> String {
        return LiveView_Version();
    }

    public static func Ping() -> String {
        return LiveView_Ping();
    }

    public static func Status() -> String {
        return LiveView_Status();
    }

    public static func SlotCount() -> Int32 {
        return LiveView_SlotCount();
    }

    public static func ScreenCount() -> Int32 {
        return LiveView_ScreenCount();
    }

    public static func PanelInfo(slot: Int32) -> String {
        return LiveView_PanelInfo(slot);
    }

    public static func GetScreenInfo(index: Int32) -> String {
        return LiveView_ScreenInfo(index);
    }

    public static func ScreenInfo(index: Int32) -> String {
        return LiveView_ScreenInfo(index);
    }

    // ---- 2. panel lifecycle ----

    // Spawn a panel rig: slot 0..3, aspect "16:9"|"2:1"|"1:1"|"4:3", width in metres, fov in degrees.
    // Places the rig `dist` metres ahead of the player at eye height, facing the player.
    // The native core captures it in Entity::Assemble and activates it automatically (~1 s).
    public static func SpawnPanel(dist: Float, aspect: String, width: Float, fov: Float, slot: Int32) -> String {
        let key: String = LiveView.AspectKey(aspect);
        if (StrLen(key) == 0) { return "BAD_ASPECT"; }
        if (StrLen(LiveView.SlotLetter(slot)) == 0) { return "BAD_SLOT"; }
        let gi: GameInstance = GetGameInstance();
        let player: ref<PlayerPuppet> = GetPlayer(gi);
        if (player == null) { return "NO_PLAYER"; }
        let pos: Vector4 = player.GetWorldPosition();
        let fwd: Vector4 = player.GetWorldForward();
        let ori: Quaternion = player.GetWorldOrientation();
        let fx: Float = fwd.X;
        let fy: Float = fwd.Y;
        let fl: Float = SqrtF(fx * fx + fy * fy);
        if (fl < 0.0001) { fx = 1.0; fy = 0.0; fl = 1.0; }
        fx = fx / fl;
        fy = fy / fl;
        let d: Float = dist;
        if (d <= 0.0) { d = 4.0; }
        let x: Float = pos.X + fx * d;
        let y: Float = pos.Y + fy * d;
        let z: Float = pos.Z + 1.58 - 1.6;
        // Rotate the player's yaw 180 degrees so the panel's front faces the player and its
        // 180-rotated virtual camera looks forward into the scene: (-qj, qi, qr, -qk).
        return LiveView.SpawnPanelAt(x, y, z, -ori.j, ori.i, ori.r, -ori.k, aspect, width, slot, fov);
    }

    // Spawn a panel rig at an explicit world pose (root position + quaternion).
    public static func SpawnPanelAt(x: Float, y: Float, z: Float, qi: Float, qj: Float, qk: Float, qr: Float, aspect: String, width: Float, slot: Int32, fov: Float) -> String {
        let key: String = LiveView.AspectKey(aspect);
        if (StrLen(key) == 0) { return "BAD_ASPECT"; }
        let letter: String = LiveView.SlotLetter(slot);
        if (StrLen(letter) == 0) { return "BAD_SLOT"; }
        let ratio: Float = LiveView.AspectRatio(aspect);
        let lvWidth: Float = width;
        if (lvWidth <= 0.0) { lvWidth = 3.2; }
        let lvHeight: Float = lvWidth / ratio;
        let lvFov: Float = fov;
        if (lvFov <= 0.0) { lvFov = 90.0; }
        // clear the old rig first (also resets any stale pending props), then queue ours
        LiveView_ClearSlot(slot);
        LiveView_QueueSpawnProps(slot, lvWidth, lvHeight, lvFov);
        let wt: WorldTransform;
        let pos: Vector4;
        pos.X = x; pos.Y = y; pos.Z = z; pos.W = 1.0;
        WorldTransform.SetPosition(wt, pos);
        let q: Quaternion;
        q.i = qi; q.j = qj; q.k = qk; q.r = qr;
        WorldTransform.SetOrientation(wt, q);
        let path: String = "base\\liveview\\panels\\lv_" + letter + "_" + key + ".ent";
        return LiveView_SpawnEntity(path, wt, "default");
    }

    // Replace the slot's rig with another aspect preset at the same pose.
    public static func ReplacePanel(slot: Int32, aspect: String, width: Float, fov: Float) -> String {
        let key: String = LiveView.AspectKey(aspect);
        if (StrLen(key) == 0) { return "BAD_ASPECT"; }
        if (StrLen(LiveView.SlotLetter(slot)) == 0) { return "BAD_SLOT"; }
        let ratio: Float = LiveView.AspectRatio(aspect);
        let lvWidth: Float = width;
        if (lvWidth <= 0.0) { lvWidth = 3.2; }
        let lvHeight: Float = lvWidth / ratio;
        let lvFov: Float = fov;
        if (lvFov <= 0.0) { lvFov = 90.0; }
        LiveView_QueueSpawnProps(slot, lvWidth, lvHeight, lvFov);
        return LiveView_RespawnSlot(slot, key);
    }

    // Stop + hide the slot's rig. The slot can then host a new rig.
    public static func StopPanel(slot: Int32) -> String {
        return LiveView_ClearSlot(slot);
    }

    // Stop + hide every slot panel.
    public static func StopAllPanels() -> String {
        return LiveView_ClearAll();
    }

    // Turn the panel's RTT/virtual camera (and visible display) on/off.
    public static func ActivatePanel(slot: Int32, enabled: Bool) -> String {
        if (enabled) { return LiveView_Activate(slot, 1); }
        return LiveView_Activate(slot, 0);
    }

    // ---- 3. panel controls ----

    public static func SetPanelPose(slot: Int32, x: Float, y: Float, z: Float, qi: Float, qj: Float, qk: Float, qr: Float) -> String {
        return LiveView_SetPose(slot, x, y, z, qi, qj, qk, qr);
    }

    public static func SetPanelSize(slot: Int32, width: Float, height: Float) -> String {
        return LiveView_SetSize(slot, width, height);
    }

    public static func SetPanelFov(slot: Int32, fov: Float) -> String {
        return LiveView_SetFov(slot, fov);
    }

    public static func SetPanelProjection(slot: Int32, x: Float, y: Float) -> String {
        return LiveView_SetProjection(slot, x, y);
    }

    public static func SetPanelProjectionPreset(slot: Int32, preset: String) -> String {
        return LiveView_SetProjectionPreset(slot, preset);
    }

    public static func SetPanelArea(slot: Int32, multiplier: Float) -> String {
        return LiveView_SetAreaMultiplier(slot, multiplier);
    }

    // Hide/show the panel's own display only (mesh + WorldWidget). Recorder keeps running:
    // screens reading the slot's dtex keep showing the live feed.
    public static func SetPanelDisplayVisible(slot: Int32, visible: Bool) -> String {
        if (visible) { return LiveView_SetDisplay(slot, 1); }
        return LiveView_SetDisplay(slot, 0);
    }

    // ---- 4. screens (display-only renderers reading a slot's dtex) ----

    // Spawn the screen-only entity for `slot` dist metres ahead + side metres sideways.
    // Returns the native result line (the entity id is in the dtex logger; screen index is capture order).
    public static func SpawnScreen(slot: Int32, dist: Float, side: Float) -> String {
        let letter: String = LiveView.SlotLetter(slot);
        if (StrLen(letter) == 0) { return "BAD_SLOT"; }
        let gi: GameInstance = GetGameInstance();
        let player: ref<PlayerPuppet> = GetPlayer(gi);
        if (player == null) { return "NO_PLAYER"; }
        let pos: Vector4 = player.GetWorldPosition();
        let fwd: Vector4 = player.GetWorldForward();
        let ori: Quaternion = player.GetWorldOrientation();
        let fx: Float = fwd.X;
        let fy: Float = fwd.Y;
        let fl: Float = SqrtF(fx * fx + fy * fy);
        if (fl < 0.0001) { fx = 1.0; fy = 0.0; fl = 1.0; }
        fx = fx / fl;
        fy = fy / fl;
        let rx: Float = fy;
        let ry: Float = -fx;
        let d: Float = dist;
        if (d <= 0.0) { d = 5.5; }
        let s: Float = side;
        let x: Float = pos.X + fx * d + rx * s;
        let y: Float = pos.Y + fy * d + ry * s;
        let z: Float = pos.Z + 1.58 - 1.6;
        let wt: WorldTransform;
        let p4: Vector4;
        p4.X = x; p4.Y = y; p4.Z = z; p4.W = 1.0;
        WorldTransform.SetPosition(wt, p4);
        let q: Quaternion;
        q.i = -ori.j; q.j = ori.i; q.k = ori.r; q.r = -ori.k;
        WorldTransform.SetOrientation(wt, q);
        let stem: String;
        if (slot == 0) { stem = "lv_screen_x"; } else { stem = "lv_screen_" + letter; }
        let path: String = "base\\liveview\\probe\\" + stem + ".ent";
        return LiveView_SpawnEntity(path, wt, "default");
    }

    public static func SetScreenPose(index: Int32, x: Float, y: Float, z: Float, qi: Float, qj: Float, qk: Float, qr: Float) -> String {
        return LiveView_SetScreenPose(index, x, y, z, qi, qj, qk, qr);
    }

    // ---- 4b. attachment: follow the player or the pointed-at object (per-frame, native) ----
    // The recorder variants hide the panel's own display (mesh + WorldWidget), so the recorder is
    // invisible while its virtual camera + RTT keep feeding the slot's dtex.
    // The renderer variants attach a screen-only entity (see SpawnScreen) to the target.
    // Target selection = the game's "look at" object (GetLookAtObject): point at an NPC and call.

    private static func LookAtTarget() -> ref<GameObject> {
        let gi: GameInstance = GetGameInstance();
        let player: ref<PlayerPuppet> = GetPlayer(gi);
        if (player == null) { return null; }
        return GameInstance.GetTargetingSystem(gi).GetLookAtObject(player, true, true);
    }

    public static func AttachRecorderToPlayer(slot: Int32, dist: Float, heightDelta: Float) -> String {
        let gi: GameInstance = GetGameInstance();
        let player: ref<PlayerPuppet> = GetPlayer(gi);
        if (player == null) { return "NO_PLAYER"; }
        return LiveView_AttachPanel(slot, player, dist, heightDelta, 1);
    }

    public static func AttachRecorderToTarget(slot: Int32, dist: Float, heightDelta: Float) -> String {
        let target: ref<GameObject> = LiveView.LookAtTarget();
        if (target == null) { return "NO_TARGET"; }
        return LiveView_AttachPanel(slot, target, dist, heightDelta, 1);
    }

    public static func AttachRendererToPlayer(index: Int32, dist: Float, heightDelta: Float) -> String {
        let gi: GameInstance = GetGameInstance();
        let player: ref<PlayerPuppet> = GetPlayer(gi);
        if (player == null) { return "NO_PLAYER"; }
        return LiveView_AttachScreen(index, player, dist, heightDelta);
    }

    public static func AttachRendererToTarget(index: Int32, dist: Float, heightDelta: Float) -> String {
        let target: ref<GameObject> = LiveView.LookAtTarget();
        if (target == null) { return "NO_TARGET"; }
        return LiveView_AttachScreen(index, target, dist, heightDelta);
    }

    public static func DetachRecorder(slot: Int32) -> String {
        return LiveView_DetachPanel(slot);
    }

    public static func DetachRenderer(index: Int32) -> String {
        return LiveView_DetachScreen(index);
    }

    // Debug helper: player position / forward / orientation (for tuning attachment offsets).
    public static func DebugPlayerPose() -> String {
        let gi: GameInstance = GetGameInstance();
        let player: ref<PlayerPuppet> = GetPlayer(gi);
        if (player == null) { return "NO_PLAYER"; }
        let p: Vector4 = player.GetWorldPosition();
        let f: Vector4 = player.GetWorldForward();
        let q: Quaternion = player.GetWorldOrientation();
        return "pos=" + FloatToString(p.X) + "," + FloatToString(p.Y) + "," + FloatToString(p.Z) + " fwd=" + FloatToString(f.X) + "," + FloatToString(f.Y) + "," + FloatToString(f.Z) + " q=" + FloatToString(q.i) + "," + FloatToString(q.j) + "," + FloatToString(q.k) + "," + FloatToString(q.r);
    }

    // ---- 5. utility ----

    // Builds a WorldTransform from position + quaternion (i, j, k, r); used for spawning from Lua.
    public static func MakeWorldTransform(x: Float, y: Float, z: Float, qi: Float, qj: Float, qk: Float, qr: Float) -> WorldTransform {
        let wt: WorldTransform;
        let pos: Vector4;
        pos.X = x;
        pos.Y = y;
        pos.Z = z;
        pos.W = 1.0;
        WorldTransform.SetPosition(wt, pos);
        let q: Quaternion;
        q.i = qi;
        q.j = qj;
        q.k = qk;
        q.r = qr;
        WorldTransform.SetOrientation(wt, q);
        return wt;
    }

    // Queues spawn-time width/height/fov overrides applied when the entity is captured.
    // (Used by the CET dev helper; SpawnPanel/SpawnPanelAt/ReplacePanel call the native directly.)
    public static func QueueSpawnProps(slot: Int32, width: Float, height: Float, fov: Float) -> String {
        return LiveView_QueueSpawnProps(slot, width, height, fov);
    }

    // Clears all captured state (called on session init); also usable to reset after a failed test.
    public static func ResetRuntime() -> String {
        return LiveView_ResetRuntime();
    }

    // ---- 6. legacy aliases (kept for backward compatibility) ----

    public static func Activate(slot: Int32, enabled: Int32) -> String {
        return LiveView_Activate(slot, enabled);
    }

    public static func SetPose(slot: Int32, x: Float, y: Float, z: Float, qi: Float, qj: Float, qk: Float, qr: Float) -> String {
        return LiveView_SetPose(slot, x, y, z, qi, qj, qk, qr);
    }

    public static func SetSize(slot: Int32, width: Float, height: Float) -> String {
        return LiveView_SetSize(slot, width, height);
    }

    public static func SetFov(slot: Int32, fov: Float) -> String {
        return LiveView_SetFov(slot, fov);
    }

    public static func SetProjection(slot: Int32, x: Float, y: Float) -> String {
        return LiveView_SetProjection(slot, x, y);
    }

    public static func SetAreaMultiplier(slot: Int32, value: Float) -> String {
        return LiveView_SetAreaMultiplier(slot, value);
    }

    public static func SetDisplay(slot: Int32, enabled: Int32) -> String {
        return LiveView_SetDisplay(slot, enabled);
    }

    public static func ClearSlot(slot: Int32) -> String {
        return LiveView_ClearSlot(slot);
    }

    public static func ClearAll() -> String {
        return LiveView_ClearAll();
    }
}
