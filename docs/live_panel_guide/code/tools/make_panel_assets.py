#!/usr/bin/env python3
r"""Clone the shipped CP2077 live-panel rig into your own independent panel asset.

Standalone generator for the LivePanel beginner guide (Cyberpunk 2077 2.51).

Input: the 4 shipped files, extracted with their normal folder layout, e.g.:

    originals\base\gameplay\devices\portals\appearences\portal_4x8m.ent
    originals\base\gameplay\gui\world\portals\portal_1x2_ui.inkwidget
    originals\base\gameplay\gui\world\portals\portal_textures_1x2.inkatlas
    originals\base\gameplay\gui\world\portals\portal_stream_texture_1x2.dtex

Requires: WolvenKit CLI 10.x (WolvenKit.CLI.exe) and Python 3.9+.

Output (staged by game path):
    base\livepanel\panels\lp_<slot>_<aspect>.ent
    base\livepanel\gui\lp_widget_<slot>_<aspect>.inkwidget
    base\livepanel\gui\lp_atlas_<slot>_<aspect>.inkatlas
    base\livepanel\streams\lp_stream_<slot>_<aspect>.dtex
and a packed archive  <out-archive-dir>\LivePanel_Panels.archive

Put the archive into the game at  archive\pc\mod\LivePanel_Panels.archive.
The entity's virtual camera name becomes  livepanel_cam_<slot>_<aspect>,
which you must match in LivePanelCore.cpp (kCameraName).
"""
from __future__ import annotations

import argparse
import copy
import json
import shutil
import subprocess
import sys
from pathlib import Path

ORIGINALS = {
    "ent": "base/gameplay/devices/portals/appearences/portal_4x8m.ent",
    "widget": "base/gameplay/gui/world/portals/portal_1x2_ui.inkwidget",
    "atlas": "base/gameplay/gui/world/portals/portal_textures_1x2.inkatlas",
    "dtex": "base/gameplay/gui/world/portals/portal_stream_texture_1x2.dtex",
}

SOURCE_DTEX = "base\\gameplay\\gui\\world\\portals\\portal_stream_texture_1x2.dtex"
SOURCE_WIDGET = "base\\gameplay\\gui\\world\\portals\\portal_1x2_ui.inkwidget"
SOURCE_ATLAS = "base\\gameplay\\gui\\world\\portals\\portal_textures_1x2.inkatlas"
SOURCE_CAMERA = "virtual_camera_portal"

# key: (texture width, texture height, ink canvas width, ink canvas height, aspect ratio)
ASPECTS = {
    "169": (1920, 1080, 3840, 2160, 16.0 / 9.0),
    "21": (2048, 1024, 3840, 1920, 2.0),
    "11": (1024, 1024, 2160, 2160, 1.0),
    "43": (1440, 1080, 2880, 2160, 4.0 / 3.0),
}


def log(msg: str) -> None:
    print("[make_panel] " + msg, flush=True)


def run_wolvenkit(wk: Path, args: list[str]) -> None:
    proc = subprocess.run([str(wk), *args], text=True, capture_output=True)
    tail = " | ".join(line.strip() for line in proc.stdout.splitlines()[-2:] if line.strip())
    if proc.returncode != 0 or "Failed" in proc.stdout or "Error" in proc.stdout:
        print(proc.stdout)
        print(proc.stderr, file=sys.stderr)
        raise RuntimeError(f"WolvenKit failed: {' '.join(args)}")
    log("wk " + args[0] + " " + tail[:120])


def load_json(path: Path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def write_json(path: Path, doc) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    # Keep WolvenKit's header metadata pointing at the file this JSON compiles to.
    if isinstance(doc.get("Header"), dict):
        target = str(path.resolve())
        if target.lower().endswith(".json"):
            target = target[:-5]
        doc["Header"]["ArchiveFileName"] = target
    path.write_text(json.dumps(doc, indent=2), encoding="utf-8")


def walk_dicts(obj):
    if isinstance(obj, dict):
        yield obj
        for value in obj.values():
            yield from walk_dicts(value)
    elif isinstance(obj, list):
        for value in obj:
            yield from walk_dicts(value)


def replace_strings(obj, mapping: dict[str, str]) -> None:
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


def make_ent(template, camera_name: str, paths: dict[str, str], aspect_key: str, width_m: float, fov: float):
    doc = copy.deepcopy(template)
    tex_w, tex_h, _, _, aspect = ASPECTS[aspect_key]
    height_m = width_m / aspect

    replace_strings(doc, {SOURCE_DTEX: paths["dtex"], SOURCE_WIDGET: paths["widget"], SOURCE_CAMERA: camera_name})

    for d in walk_dicts(doc):
        t = d.get("$type")
        if t == "entRenderToTextureCameraComponent":
            d["resolutionWidth"] = tex_w
            d["resolutionHeight"] = tex_h
            d["fov"] = fov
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
            d["fov"] = fov
            d["isEnabled"] = 1
            d["drawBackground"] = 0
            d["zoom"] = 1
            d["motionBlurScale"] = 1
        elif t == "entMeshComponent":
            d["visualScale"] = {"$type": "Vector3", "X": round(width_m, 6), "Y": 1.0, "Z": round(height_m, 6)}
            d["autoHideDistance"] = 250.0
            d["LODMode"] = "AlwaysVisible"
            d["isEnabled"] = 1
        elif t == "WorldWidgetComponent":
            d["isEnabled"] = 1
            swp = d.get("sceneWidgetProperties")
            if isinstance(swp, dict):
                swp["faceVector"] = {"$type": "Vector3", "X": 0.0, "Y": 0.0, "Z": 0.0}
                swp["projectionPlaneSize"] = {"$type": "Vector2", "X": 1.0, "Y": round(1.0 / aspect, 6)}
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
            # Leftover cut-content trigger areas / collider: keep them inert.
            d["isEnabled"] = 0
    return doc


def make_widget(template, atlas_path: str, aspect_key: str):
    doc = copy.deepcopy(template)
    _, _, canvas_w, canvas_h, _ = ASPECTS[aspect_key]
    replace_strings(doc, {SOURCE_ATLAS: atlas_path})
    for d in walk_dicts(doc):
        if d.get("$type") == "inkCanvasWidget":
            name = d.get("name", {}).get("$value") if isinstance(d.get("name"), dict) else None
            if name == "Root":
                # Only resize the root canvas; do not touch layout anchors/properties.
                d["size"] = {"$type": "Vector2", "X": canvas_w, "Y": canvas_h}
    return doc


def make_atlas(template, dtex_path: str):
    doc = copy.deepcopy(template)
    replace_strings(doc, {SOURCE_DTEX: dtex_path})
    return doc


def make_dtex(template, aspect_key: str):
    doc = copy.deepcopy(template)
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


def main() -> int:
    ap = argparse.ArgumentParser(description="Build one standalone LivePanel asset set + archive.")
    ap.add_argument("--originals", required=True, type=Path,
                    help="folder that contains the extracted shipped files (base\\gameplay\\... layout)")
    ap.add_argument("--wk", required=True, type=Path, help="path to WolvenKit.CLI.exe (10.x)")
    ap.add_argument("--work", required=True, type=Path, help="working folder for JSON/CR2W staging")
    ap.add_argument("--out-archive-dir", required=True, type=Path, help="folder for the packed .archive")
    ap.add_argument("--slot", default="a", help="panel slot letter (a, b, c, ...)")
    ap.add_argument("--aspect", default="169", choices=sorted(ASPECTS), help="aspect preset")
    ap.add_argument("--width", type=float, default=3.2, help="panel width in metres")
    ap.add_argument("--fov", type=float, default=90.0, help="camera field of view in degrees")
    args = ap.parse_args()

    slot = args.slot.lower()
    aspect = args.aspect
    stem = f"lp_{slot}_{aspect}"
    camera_name = f"livepanel_cam_{slot}_{aspect}"
    paths = {
        "ent": f"base\\livepanel\\panels\\{stem}.ent",
        "widget": f"base\\livepanel\\gui\\lp_widget_{slot}_{aspect}.inkwidget",
        "atlas": f"base\\livepanel\\gui\\lp_atlas_{slot}_{aspect}.inkatlas",
        "dtex": f"base\\livepanel\\streams\\lp_stream_{slot}_{aspect}.dtex",
    }

    work: Path = args.work
    if work.exists():
        shutil.rmtree(work)
    src_dir = work / "originals"
    stage = work / "LivePanel_Panels"

    # 1) Copy the extracted shipped files into the work folder, then convert them to JSON with
    #    the CURRENT WolvenKit. (Old WK 9.1.1 exports zeroed every Color field -> blank panels.)
    jsons = {}
    for key, rel in ORIGINALS.items():
        src = args.originals / Path(rel)
        if not src.is_file():
            raise FileNotFoundError(f"missing original asset: {src}")
        dst = src_dir / Path(rel)
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src, dst)
        run_wolvenkit(args.wk, ["convert", "serialize", str(dst)])
        jsons[key] = dst.with_name(dst.name + ".json")
        if not jsons[key].is_file():
            raise RuntimeError(f"serialize produced no JSON for {src}")

    templates = {key: load_json(path) for key, path in jsons.items()}
    original_colors = colors_in_order(templates["ent"])

    # 2) Build our own copies of the four assets.
    docs = {
        "ent": make_ent(templates["ent"], camera_name, paths, aspect, args.width, args.fov),
        "widget": make_widget(templates["widget"], paths["atlas"], aspect),
        "atlas": make_atlas(templates["atlas"], paths["dtex"]),
        "dtex": make_dtex(templates["dtex"], aspect),
    }
    stage_json = {}
    for key, game_path in paths.items():
        out_json = stage.joinpath(*game_path.split("\\")).with_name(Path(game_path).name + ".json")
        write_json(out_json, docs[key])
        stage_json[key] = out_json

    # 3) JSON -> CR2W binary; delete the JSON sources.
    for key, json_path in stage_json.items():
        run_wolvenkit(args.wk, ["convert", "deserialize", str(json_path)])
        json_path.unlink()

    # 4) VERIFY the compiled entity survived the round trip: serialise a copy and check colors.
    verify_dir = work / "verify"
    verify_dir.mkdir(parents=True, exist_ok=True)
    ent_out = stage.joinpath(*paths["ent"].split("\\"))
    verify_copy = verify_dir / ent_out.name
    shutil.copy2(ent_out, verify_copy)
    run_wolvenkit(args.wk, ["convert", "serialize", str(verify_copy)])
    verify_doc = load_json(verify_copy.with_name(verify_copy.name + ".json"))
    compiled_colors = colors_in_order(verify_doc)
    if compiled_colors != original_colors:
        bad_tint = []
        for d in walk_dicts(verify_doc):
            if "tintColor" in d and isinstance(d["tintColor"], dict):
                c = d["tintColor"]
                if (c.get("Red"), c.get("Green"), c.get("Blue"), c.get("Alpha")) != (255, 255, 255, 255):
                    bad_tint.append(c)
        raise SystemExit(
            "VERIFY FAILED: Color fields changed during the JSON round trip "
            f"(tintColor bad={bad_tint[:1]}). Re-export the originals with current WolvenKit and retry.")
    log(f"verify OK: {len(compiled_colors)} color fields intact; WorldWidget tintColor = 255,255,255,255")

    # 5) Pack the staging folder into an archive.
    args.out_archive_dir.mkdir(parents=True, exist_ok=True)
    run_wolvenkit(args.wk, ["pack", str(stage), "-o", str(args.out_archive_dir)])
    archive = args.out_archive_dir / f"{stage.name}.archive"
    if not archive.is_file():
        raise RuntimeError(f"pack produced no archive at {archive}")

    log(f"entity       : {paths['ent']}")
    log(f"camera name  : {camera_name}")
    log(f"texture      : {paths['dtex']}")
    log(f"archive      : {archive}")
    log("deploy  ->  E:\\Games\\Cyberpunk2077\\archive\\pc\\mod\\LivePanel_Panels.archive")
    log("set kCameraName in LivePanelCore.cpp to: " + camera_name)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
