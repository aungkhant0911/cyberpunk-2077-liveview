// LivePanel.reds — redscript bridge for the minimal LivePanel example.
// Declares the native functions registered by LivePanelCore.cpp and adds a
// helper that builds the WorldTransform passed to exEntitySpawner.Spawn.

public static native func LivePanel_Ping() -> String
public static native func LivePanel_Info() -> String
public static native func LivePanel_Activate(enabled: Int32) -> String
public static native func LivePanel_Reset() -> String

public class LivePanel {
    public static func Ping() -> String {
        return LivePanel_Ping();
    }

    public static func Info() -> String {
        return LivePanel_Info();
    }

    public static func Activate(enabled: Int32) -> String {
        return LivePanel_Activate(enabled);
    }

    public static func Reset() -> String {
        return LivePanel_Reset();
    }

    // Builds a WorldTransform from a position and a quaternion (i,j,k,r) so Lua can spawn entities.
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
}
