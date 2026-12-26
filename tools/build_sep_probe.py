#!/usr/bin/env python3
"""Build the LiveView separation probes: screen-only entities that show a slot's live .dtex.

One screen per panel slot (all 16:9, 3.2 x 1.8 m):
    slot a -> base\\liveview\\probe\\lv_screen_x.ent   camera liveview_cam_screen_x -> lv_stream_a_169.dtex
    slot b -> base\\liveview\\probe\\lv_screen_b.ent   camera liveview_cam_screen_b -> lv_stream_b_169.dtex
    slot c -> base\\liveview\\probe\\lv_screen_c.ent   camera liveview_cam_screen_c -> lv_stream_c_169.dtex
    slot d -> base\\liveview\\probe\\lv_screen_d.ent   camera liveview_cam_screen_d -> lv_stream_d_169.dtex

Each screen entity carries only the display half (mesh + WorldWidget + inkwidget -> inkatlas -> the
slot's dtex). Its own virtual camera and RTT stay isEnabled=0 (no active recorder on it).

Output: build\\LiveView_SepProbe staging + build\\archive_sep\\LiveView_SepProbe.archive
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
STAGE_NAME = "LiveView_SepProbe"
STAGE = BUILD / STAGE_NAME
OUT_ARCHIVE_DIR = BUILD / "archive_sep"
WOLVENKIT = Path(r"E:\CyberpunkModding\WolvenKitConsole\WolvenKit.CLI.exe")

SOURCE_DTEX = "base\\gameplay\\gui\\world\\portals\\portal_stream_texture_1x2.dtex"
SOURCE_WIDGET = "base\\gameplay\\gui\\world\\portals\\portal_1x2_ui.inkwidget"
SOURCE_ATLAS = "base\\gameplay\\gui\\world\\portals\\portal_textures_1x2.inkatlas"
SOURCE_CAMERA = "virtual_camera_portal"

# (slot letter, asset stem, slot dtex path)
SCREENS = [
    ("a", "lv_screen_x", "base\\liveview\\streams\\lv_stream_a_169.dtex"),
    ("b", "lv_screen_b", "base\\liveview\\streams\\lv_stream_b_169.dtex"),
    ("c", "lv_screen_c", "base\\liveview\\streams\\lv_stream_c_169.dtex"),
    ("d", "lv_screen_d", "base\\liveview\\streams\\lv_stream_d_169.dtex"),
]

WIDTH_M = 3.2
HEIGHT_M = 1.8
ASPECT = 16.0 / 9.0
TEX_W, TEX_H = 1920, 1080
CANVAS_W, CANVAS_H = 3840, 2160
FOV = 90.0


def load(name: str):
    return json.loads((TEMPLATES / name).read_text(encoding="utf-8"))


def walk_dicts(obj):
    if isinstance(obj, dict):
        yield obj
        for value in obj.values():
            yield from walk_dicts(value)
    elif isinstance(obj, list):
        for value in obj:
            yield from walk_dicts(value)


def replace_strings(obj, mapping: dict[str, str]):
    if isinstance(obj, dict):
        for key, value in list(obj.items()):
            if isinstance(value, str) and value in mapping:
                obj[key] = mapping[value]
            else:
                replace_strings(value, mapping)
    elif isinstance(obj, list):
        for i, value in enumerate(obj):
            if isinstance(value, str) and value in mapping:
                obj[i] = mapping[value]
            else:
                replace_strings(value, mapping)


def colors_in_order(doc):
    out = []

    def walk(node):
        if isinstance(node, dict):
            if node.get("$type") == "Color":
                out.append((node.get("Red"), node.get("Green"), node.get("Blue"), node.get("Alpha")))
            for value in node.values():
                walk(value)
        elif isinstance(node, list):
            for value in node:
                walk(value)

    walk(doc)
    return out


def make_screen_ent(camera_name: str, widget_path: str, dtex_path: str) -> dict:
    doc = load("portal_4x8m.ent.json")
    replace_strings(doc, {SOURCE_DTEX: dtex_path, SOURCE_WIDGET: widget_path, SOURCE_CAMERA: camera_name})
    for d in walk_dicts(doc):
        t = d.get("$type")
        if t == "entRenderToTextureCameraComponent":
            d["resolutionWidth"] = TEX_W
            d["resolutionHeight"] = TEX_H
            d["fov"] = FOV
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
            d["resolutionWidth"] = TEX_W
            d["resolutionHeight"] = TEX_H
            d["fov"] = FOV
            d["isEnabled"] = 0  # screen-only: no active recorder here
            d["drawBackground"] = 0
            d["zoom"] = 1
            d["motionBlurScale"] = 1
        elif t == "entMeshComponent":
            d["visualScale"] = {"$type": "Vector3", "X": WIDTH_M, "Y": 1.0, "Z": HEIGHT_M}
            d["autoHideDistance"] = 250.0
            d["LODMode"] = "AlwaysVisible"
            d["isEnabled"] = 1
        elif t == "WorldWidgetComponent":
            d["isEnabled"] = 1
            swp = d.get("sceneWidgetProperties")
            if isinstance(swp, dict):
                swp["faceVector"] = {"$type": "Vector3", "X": 0.0, "Y": 0.0, "Z": 0.0}
                swp["projectionPlaneSize"] = {"$type": "Vector2", "X": 1.0, "Y": round(1.0 / ASPECT, 6)}
                swp["maxInteractionDistance"] = 0.0
                swp["overrideMaxInteractionDistance"] = 0
                swp["renderingPlane"] = "RPl_Scene"
                swp["useCustomFaceVector"] = 0
                swp["isInteractable"] = 0
                swp["isInteractableFromBehind"] = 0
                swp["isAlwaysVisible"] = 1
            d["screenAreaMultiplier"] = 1.0
            d["itemNameToSpawn"] = {"$type": "CName", "$storage": "string", "$value": "None"}
            d["limitedSpawnDistanceFromVehicle"] = 0
            d["spawnDistanceOverride"] = 250.0
        elif t and t not in ("entEntity", "entRenderToTextureCameraComponent", "entVirtualCameraComponent",
                             "entMeshComponent", "WorldWidgetComponent") and "isEnabled" in d:
            # Leftover cut-content trigger areas / collider: keep inert.
            d["isEnabled"] = 0
    return doc


def make_screen_widget(atlas_path: str) -> dict:
    doc = load("portal_1x2_ui.inkwidget.json")
    replace_strings(doc, {SOURCE_ATLAS: atlas_path})
    for d in walk_dicts(doc):
        if d.get("$type") == "inkCanvasWidget":
            name = d.get("name", {}).get("$value") if isinstance(d.get("name"), dict) else None
            if name == "Root":
                d["size"] = {"$type": "Vector2", "X": CANVAS_W, "Y": CANVAS_H}
    return doc


def make_screen_atlas(dtex_path: str) -> dict:
    doc = load("portal_textures_1x2.inkatlas.json")
    replace_strings(doc, {SOURCE_DTEX: dtex_path})
    return doc


def write_json(path: Path, doc) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    # Keep WolvenKit's header metadata pointing at the file this JSON compiles to.
    if isinstance(doc.get("Header"), dict):
        target = str(path.resolve())
        if target.lower().endswith(".json"):
            target = target[:-5]
        doc["Header"]["ArchiveFileName"] = target
    path.write_text(json.dumps(doc, indent=2), encoding="utf-8")


def run_wolvenkit(args: list[str]) -> None:
    proc = subprocess.run([str(WOLVENKIT), *args], text=True, capture_output=True)
    tail = " | ".join(line.strip() for line in proc.stdout.splitlines()[-2:] if line.strip())
    if proc.returncode != 0 or "Failed" in proc.stdout or "Error" in proc.stdout:
        print(proc.stdout)
        print(proc.stderr, file=sys.stderr)
        raise RuntimeError(f"WolvenKit failed: {' '.join(args)}")
    print(f"[sep-probe] wk {args[0]} {tail[:120]}", flush=True)


def main() -> int:
    global WOLVENKIT
    ap = argparse.ArgumentParser()
    ap.add_argument("--wk", default=str(WOLVENKIT), help="path to WolvenKit.CLI.exe (10.x)")
    args = ap.parse_args()
    WOLVENKIT = Path(args.wk)

    if STAGE.exists():
        shutil.rmtree(STAGE)
    if OUT_ARCHIVE_DIR.exists():
        shutil.rmtree(OUT_ARCHIVE_DIR)

    original_colors = colors_in_order(load("portal_4x8m.ent.json"))
    manifest = []
    for slot, stem, dtex_path in SCREENS:
        camera = f"liveview_cam_screen_{slot}"
        short = "screen_x" if stem == "lv_screen_x" else f"screen_{slot}"
        ent_path = f"base\\liveview\\probe\\{stem}.ent"
        widget_path = f"base\\liveview\\gui\\lv_widget_{short}.inkwidget"
        atlas_path = f"base\\liveview\\gui\\lv_atlas_{short}.inkatlas"

        # JSON sources are named after the FINAL resource paths so convert deserialize writes the
        # exact file names the .ent references (mismatch -> blank screen).
        ent_json = STAGE.joinpath(*ent_path.split("\\")).with_name(Path(ent_path).name + ".json")
        widget_json = STAGE.joinpath(*widget_path.split("\\")).with_name(Path(widget_path).name + ".json")
        atlas_json = STAGE.joinpath(*atlas_path.split("\\")).with_name(Path(atlas_path).name + ".json")

        write_json(ent_json, make_screen_ent(camera, widget_path, dtex_path))
        write_json(widget_json, make_screen_widget(atlas_path))
        write_json(atlas_json, make_screen_atlas(dtex_path))

        for json_path in (ent_json, widget_json, atlas_json):
            run_wolvenkit(["convert", "deserialize", str(json_path)])
            json_path.unlink()

        # Verify the ent round trip kept every Color field (tintColor must be white).
        verify_dir = BUILD / "verify_sep" / slot
        verify_dir.mkdir(parents=True, exist_ok=True)
        verify = verify_dir / f"{stem}.ent"
        shutil.copy2(STAGE.joinpath(*ent_path.split("\\")), verify)
        run_wolvenkit(["convert", "serialize", str(verify)])
        verify_doc = json.loads(verify.with_name(verify.name + ".json").read_text(encoding="utf-8-sig"))
        if colors_in_order(verify_doc) != original_colors:
            raise SystemExit(f"VERIFY FAILED: colors changed for {stem}")
        for d in walk_dicts(verify_doc):
            if isinstance(d.get("tintColor"), dict):
                c = d["tintColor"]
                if (c.get("Red"), c.get("Green"), c.get("Blue"), c.get("Alpha")) != (255, 255, 255, 255):
                    raise SystemExit(f"VERIFY FAILED: tintColor not white for {stem}")
        manifest.append({"slot": slot, "camera": camera, "ent": ent_path, "dtex": dtex_path})
        print(f"[sep-probe] verify OK: {stem} ({len(original_colors)} colors intact)")

    OUT_ARCHIVE_DIR.mkdir(parents=True, exist_ok=True)
    run_wolvenkit(["pack", str(STAGE), "-o", str(OUT_ARCHIVE_DIR)])
    archive = OUT_ARCHIVE_DIR / f"{STAGE_NAME}.archive"
    if not archive.is_file():
        raise SystemExit(f"pack produced no archive at {archive}")
    print(f"[sep-probe] archive: {archive}")
    for m in manifest:
        print(f"[sep-probe] screen {m['slot']}: {m['ent']}  camera={m['camera']}  -> {m['dtex']}")
    print("[sep-probe] deploy -> E:\\Games\\Cyberpunk2077\\archive\\pc\\mod\\LiveView_SepProbe.archive")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
