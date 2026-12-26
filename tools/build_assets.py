#!/usr/bin/env python3
"""Generate LiveView's standalone panel assets from the shipped cut-portal template.

The generated assets contain no Portal script or gameplay component.  They keep only
the engine-proven camera/RTT/WorldWidget/mesh asset structure and give every panel a
unique virtual-camera name, DynamicTexture, Ink atlas and Ink widget.
"""
from __future__ import annotations

import argparse
import copy
import json
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TEMPLATES = ROOT / "assets" / "templates"
BUILD = ROOT / "build"
RAW = BUILD / "LiveView_Panels"
WOLVENKIT = Path(r"E:\CyberpunkModding\WolvenKitConsole\WolvenKit.CLI.exe")
GAME_DIR = Path(r"E:\Games\Cyberpunk2077")

SLOTS = [("a", 0), ("b", 1), ("c", 2), ("d", 3)]

# key: (texture width, texture height, ink canvas width, ink canvas height, aspect ratio)
ASPECTS = {
    "169": (1920, 1080, 3840, 2160, 16.0 / 9.0),
    "21": (2048, 1024, 3840, 1920, 2.0),
    "11": (1024, 1024, 2160, 2160, 1.0),
    "43": (1440, 1080, 2880, 2160, 4.0 / 3.0),
}

DEFAULT_WIDTH_M = 3.2
DEFAULT_FOV = 90.0

SOURCE_DTEX = "base\\gameplay\\gui\\world\\portals\\portal_stream_texture_1x2.dtex"
SOURCE_WIDGET = "base\\gameplay\\gui\\world\\portals\\portal_1x2_ui.inkwidget"
SOURCE_ATLAS = "base\\gameplay\\gui\\world\\portals\\portal_textures_1x2.inkatlas"
SOURCE_CAMERA = "virtual_camera_portal"

ALLOWED_COMPONENT_TYPES = {
    "entEntity",
    "entRenderToTextureCameraComponent",
    "entVirtualCameraComponent",
    "entMeshComponent",
    "WorldWidgetComponent",
}


def load(name: str):
    return json.loads((TEMPLATES / name).read_text(encoding="utf-8"))


def replace_strings(obj, mapping: dict[str, str]):
    if isinstance(obj, dict):
        for k, v in list(obj.items()):
            if isinstance(v, str) and v in mapping:
                obj[k] = mapping[v]
            else:
                replace_strings(v, mapping)
    elif isinstance(obj, list):
        for i, v in enumerate(obj):
            if isinstance(v, str) and v in mapping:
                obj[i] = mapping[v]
            else:
                replace_strings(v, mapping)


def walk_dicts(obj):
    if isinstance(obj, dict):
        yield obj
        for v in obj.values():
            yield from walk_dicts(v)
    elif isinstance(obj, list):
        for v in obj:
            yield from walk_dicts(v)


def make_ent(slot: str, aspect_key: str, paths: dict[str, str]) -> dict:
    doc = load("portal_4x8m.ent.json")
    tex_w, tex_h, _, _, aspect = ASPECTS[aspect_key]
    camera_name = f"liveview_cam_{slot}_{aspect_key}"
    base_m = DEFAULT_WIDTH_M
    height_m = base_m / aspect

    replace_strings(
        doc,
        {
            SOURCE_DTEX: paths["dtex"],
            SOURCE_WIDGET: paths["widget"],
            SOURCE_CAMERA: camera_name,
        },
    )

    for d in walk_dicts(doc):
        t = d.get("$type")
        if t == "entRenderToTextureCameraComponent":
            d["resolutionWidth"] = tex_w
            d["resolutionHeight"] = tex_h
            d["fov"] = DEFAULT_FOV
            d["isEnabled"] = 0
            d["aspectRatio"] = 0
            d["renderingMode"] = "Shaded"
            d["renderFrequency"] = 1
            d["renderPhase"] = 0
            d["streamingDistance"] = 1
            d["zoom"] = 1
            d["motionBlurScale"] = 1
            d["features"] = {
                "$type": "entRenderToTextureFeatures",
                "antiAliasing": "RTFP_All",
                "contactShadows": 0,
                "depthOfField": "RTFP_All",
                "localShadows": 1,
                "motionBlur": "RTFP_All",
                "reflections": "RTFP_All",
                "renderDecals": 1,
                "renderForwardNoTXAA": 0,
                "renderParticles": 1,
                "SSAO": "RTFP_All",
                "stereo": 0,
            }
        elif t == "entVirtualCameraComponent":
            d["resolutionWidth"] = tex_w
            d["resolutionHeight"] = tex_h
            d["fov"] = DEFAULT_FOV
            d["isEnabled"] = 1
            d["drawBackground"] = 0
            d["zoom"] = 1
            d["motionBlurScale"] = 1
        elif t == "entMeshComponent":
            d["visualScale"] = {
                "$type": "Vector3",
                "X": round(base_m, 6),
                "Y": 1.0,
                "Z": round(height_m, 6),
            }
            d["autoHideDistance"] = 250.0
            d["LODMode"] = "AlwaysVisible"
            d["isEnabled"] = 1
        elif t == "WorldWidgetComponent":
            d["isEnabled"] = 1
            swp = d.get("sceneWidgetProperties")
            if isinstance(swp, dict):
                swp["faceVector"] = {"$type": "Vector3", "X": 0.0, "Y": 0.0, "Z": 0.0}
                # Keep the hit/projection plane aspect-locked to the physical panel.
                swp["projectionPlaneSize"] = {
                    "$type": "Vector2",
                    "X": 1.0,
                    "Y": round(1.0 / aspect, 6),
                }
                swp["maxInteractionDistance"] = 0.0
                swp["overrideMaxInteractionDistance"] = 0
                swp["renderingPlane"] = "RPl_Scene"
                swp["useCustomFaceVector"] = 0
                swp["isInteractable"] = 0
                swp["isInteractableFromBehind"] = 0
                swp["isAlwaysVisible"] = 1
            d["screenAreaMultiplier"] = 1.0
            d["itemNameToSpawn"] = {
                "$type": "CName",
                "$storage": "string",
                "$value": "None",
            }
            d["limitedSpawnDistanceFromVehicle"] = 0
            d["spawnDistanceOverride"] = 250.0
        elif t and t not in ALLOWED_COMPONENT_TYPES and "isEnabled" in d:
            # Leftover Portal device triggers/collider from the source template: inert and disabled.
            d["isEnabled"] = 0
    return doc


def make_widget(slot: str, aspect_key: str, paths: dict[str, str]) -> dict:
    doc = load("portal_1x2_ui.inkwidget.json")
    _, _, canvas_w, canvas_h, _ = ASPECTS[aspect_key]
    replace_strings(doc, {SOURCE_ATLAS: paths["atlas"]})
    for d in walk_dicts(doc):
        if d.get("$type") == "inkCanvasWidget":
            name = d.get("name", {}).get("$value") if isinstance(d.get("name"), dict) else None
            if name == "Root":
                # Keep the shipped TopLeft root layout untouched; only resize the canvas
                # to match the rig aspect. Changing the root anchor to Fill broke rendering.
                d["size"] = {"$type": "Vector2", "X": canvas_w, "Y": canvas_h}
    return doc


def make_atlas(aspect_key: str, paths: dict[str, str]) -> dict:
    doc = load("portal_textures_1x2.inkatlas.json")
    replace_strings(doc, {SOURCE_DTEX: paths["dtex"]})
    return doc


def make_dtex(aspect_key: str) -> dict:
    doc = load("portal_stream_texture_1x2.dtex.json")
    tex_w, tex_h, _, _, _ = ASPECTS[aspect_key]
    for d in walk_dicts(doc):
        if d.get("$type") == "DynamicTexture":
            d["width"] = tex_w
            d["height"] = tex_h
            d["dataFormat"] = "RGBA_Uint8_SRGB"
            d["mipChain"] = 0
            d["samplesCount"] = 1
            d["scaleToViewport"] = 0
    return doc


def make_diag0_ent() -> dict:
    """Diagnostic 0: byte-for-byte JSON clone path of shipped portal template, no field changes."""
    return load("portal_4x8m.ent.json")


def make_diag1_ent() -> dict:
    """Diagnostic 1: shipped template + shipped dtex/widget, only camera name changed."""
    doc = load("portal_4x8m.ent.json")
    replace_strings(doc, {SOURCE_CAMERA: "liveview_cam_d_diag1"})
    return doc


def make_diag2_ent() -> dict:
    """Diagnostic 2: shipped dtex + shipped template, custom atlas/widget + unique camera."""
    doc = load("portal_4x8m.ent.json")
    replace_strings(doc, {
        SOURCE_CAMERA: "liveview_cam_d_diag2",
        SOURCE_WIDGET: "base\\liveview\\gui\\lv_widget_d_diag2.inkwidget",
    })
    return doc


def make_diag2_widget() -> dict:
    doc = load("portal_1x2_ui.inkwidget.json")
    replace_strings(doc, {SOURCE_ATLAS: "base\\liveview\\gui\\lv_atlas_d_diag2.inkatlas"})
    return doc


def make_diag2_atlas() -> dict:
    # Keep the shipped dtex target; only the atlas resource path is custom.
    return load("portal_textures_1x2.inkatlas.json")


def rel_game_to_path(game_path: str) -> Path:
    return RAW.joinpath(*game_path.split("\\"))


def write_json(path: Path, doc: dict):
    path.parent.mkdir(parents=True, exist_ok=True)
    # Keep WolvenKit's header metadata pointing at the file this JSON compiles to.
    if isinstance(doc.get("Header"), dict):
        target = str(path.resolve())
        if target.lower().endswith(".json"):
            target = target[:-5]
        doc["Header"]["ArchiveFileName"] = target
    path.write_text(json.dumps(doc, indent=2), encoding="utf-8")


def run_wolvenkit(args: list[str]):
    cmd = [str(WOLVENKIT), *args]
    proc = subprocess.run(cmd, cwd=str(ROOT), text=True, capture_output=True)
    if proc.returncode != 0 or "Failed" in proc.stdout or "Error" in proc.stdout:
        print(proc.stdout)
        print(proc.stderr, file=sys.stderr)
        raise RuntimeError(f"WolvenKit failed: {' '.join(args)}")


def main() -> int:
    global WOLVENKIT
    ap = argparse.ArgumentParser()
    ap.add_argument("--wk", default=str(WOLVENKIT), help="path to WolvenKit.CLI.exe (10.x)")
    ap.add_argument("--skip-deserialize", action="store_true")
    ap.add_argument("--skip-pack", action="store_true")
    ap.add_argument("--one", action="store_true", help="generate only slot a / 16:9 for smoke testing")
    args = ap.parse_args()
    WOLVENKIT = Path(args.wk)

    if RAW.exists():
        shutil.rmtree(RAW)
    RAW.mkdir(parents=True, exist_ok=True)

    slots = SLOTS[:1] if args.one else SLOTS
    aspects = list(ASPECTS.keys())[:1] if args.one else list(ASPECTS.keys())

    manifest = {
        "slots": [s for s, _ in slots],
        "aspects": {
            k: {
                "textureWidth": ASPECTS[k][0],
                "textureHeight": ASPECTS[k][1],
                "canvasWidth": ASPECTS[k][2],
                "canvasHeight": ASPECTS[k][3],
                "aspect": ASPECTS[k][4],
            }
            for k in aspects
        },
        "defaultWidthMeters": DEFAULT_WIDTH_M,
        "defaultFov": DEFAULT_FOV,
        "panels": [],
    }

    json_files: list[Path] = []
    for slot, slot_id in slots:
        for aspect_key in aspects:
            stem = f"lv_{slot}_{aspect_key}"
            paths = {
                "ent": f"base\\liveview\\panels\\{stem}.ent",
                "dtex": f"base\\liveview\\streams\\lv_stream_{slot}_{aspect_key}.dtex",
                "atlas": f"base\\liveview\\gui\\lv_atlas_{slot}_{aspect_key}.inkatlas",
                "widget": f"base\\liveview\\gui\\lv_widget_{slot}_{aspect_key}.inkwidget",
            }
            camera_name = f"liveview_cam_{slot}_{aspect_key}"
            raw_files = {
                "ent": rel_game_to_path(paths["ent"]).with_suffix(".ent.json"),
                "dtex": rel_game_to_path(paths["dtex"]).with_suffix(".dtex.json"),
                "atlas": rel_game_to_path(paths["atlas"]).with_suffix(".inkatlas.json"),
                "widget": rel_game_to_path(paths["widget"]).with_suffix(".inkwidget.json"),
            }
            write_json(raw_files["ent"], make_ent(slot, aspect_key, paths))
            write_json(raw_files["widget"], make_widget(slot, aspect_key, paths))
            write_json(raw_files["atlas"], make_atlas(aspect_key, paths))
            write_json(raw_files["dtex"], make_dtex(aspect_key))
            json_files.extend(raw_files.values())
            manifest["panels"].append(
                {
                    "slot": slot,
                    "slotId": slot_id,
                    "aspect": aspect_key,
                    "entityPath": paths["ent"],
                    "cameraName": camera_name,
                    "dtexPath": paths["dtex"],
                    "atlasPath": paths["atlas"],
                    "widgetPath": paths["widget"],
                }
            )

    # Diagnostic rigs (slot d):
    #   diag1 = unique camera name, everything else shipped UI/dtex
    #   diag2 = unique camera name + shipped dtex, custom atlas/widget
    diag_files = {
        "ent0": rel_game_to_path("base\\liveview\\panels\\lv_d_diag0.ent").with_suffix(".ent.json"),
        "ent1": rel_game_to_path("base\\liveview\\panels\\lv_d_diag1.ent").with_suffix(".ent.json"),
        "ent2": rel_game_to_path("base\\liveview\\panels\\lv_d_diag2.ent").with_suffix(".ent.json"),
        "atlas2": rel_game_to_path("base\\liveview\\gui\\lv_atlas_d_diag2.inkatlas").with_suffix(".inkatlas.json"),
        "widget2": rel_game_to_path("base\\liveview\\gui\\lv_widget_d_diag2.inkwidget").with_suffix(".inkwidget.json"),
    }
    write_json(diag_files["ent0"], make_diag0_ent())
    write_json(diag_files["ent1"], make_diag1_ent())
    write_json(diag_files["ent2"], make_diag2_ent())
    write_json(diag_files["atlas2"], make_diag2_atlas())
    write_json(diag_files["widget2"], make_diag2_widget())
    json_files.extend(diag_files.values())
    manifest["diagnostics"] = {
        "diag0": {"entityPath": "base\\liveview\\panels\\lv_d_diag0.ent", "cameraName": "virtual_camera_portal"},
        "diag1": {"entityPath": "base\\liveview\\panels\\lv_d_diag1.ent", "cameraName": "liveview_cam_d_diag1"},
        "diag2": {
            "entityPath": "base\\liveview\\panels\\lv_d_diag2.ent",
            "cameraName": "liveview_cam_d_diag2",
            "atlasPath": "base\\liveview\\gui\\lv_atlas_d_diag2.inkatlas",
            "widgetPath": "base\\liveview\\gui\\lv_widget_d_diag2.inkwidget",
        },
    }

    write_json(BUILD / "assets_manifest.json", manifest)
    print(f"[assets] wrote {len(json_files)} JSON sources under {RAW}")

    if not args.skip_deserialize:
        for i, f in enumerate(json_files, 1):
            run_wolvenkit(["convert", "deserialize", str(f)])
            if i % 8 == 0 or i == len(json_files):
                print(f"[assets] deserialized {i}/{len(json_files)}")
        # JSON files were generation inputs only; keep the final archive CR2W-only.
        for f in json_files:
            f.unlink(missing_ok=True)

    if not args.skip_pack:
        out_dir = BUILD / "archive"
        if out_dir.exists():
            shutil.rmtree(out_dir)
        out_dir.mkdir(parents=True, exist_ok=True)
        run_wolvenkit(["pack", str(RAW), "-o", str(out_dir)])
        print(f"[assets] packed {out_dir}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

