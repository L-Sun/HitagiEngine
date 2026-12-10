#!/usr/bin/env python3
"""Offline PMX -> USD exporter for MMD Miku facial expressions, visemes, and Jolt hair physics.

Supports standard MMD PMX models (defaults to Tda式初音ミクV4X_Ver1.00.pmx; pass --pmx=<path> for others)
and writes temp/miku-expression/miku_expression.usda plus an audit manifest JSON.

Key details handled:
- Converts PMX left-handed (+X left, +Y up, -Z forward) to right-handed Y-up (+Z forward) by
  negating Z and flipping triangle winding (i0, i2, i1).
- Flips UV.y -> 1 - UV.y to align with HitagiEngine's bottom-up PngDecoder.
- Converts non-PNG textures (.tga, .bmp) to lossless RGBA PNGs via ffmpeg into temp/miku-expression/tex/.
- Expands PMX Group Morphs recursively and bakes any mouth Bone Morphs (e.g. '歯舌') into vertex offsets.
- Computes smooth per-vertex normalOffsets from deformed triangles for clean Toon shading.
- Preserves Jolt secondary physics metadata (hitagi:rig:*) for hair/skirt/tie sway.
- Automatically solves 1-link W-IK sibling bones (首W/左腕W/右腕W) when present in the PMX rig.
"""

from __future__ import annotations

import json
import math
import os
import re
import shutil
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
DEFAULT_PMX = ROOT / "temp" / "miku-official" / "rem_pjsk" / "REM's SEKAI Style Hatsune Miku VS - ver.1.3" / "REM式プロセカ風初音ミクVS.pmx"
OUT_DIR = ROOT / "temp" / "miku-expression"

SEMANTIC_BONES = {
    "上半身": "UpperBody",
    "上半身2": "UpperBody2",
    "首": "Neck",
    "首W": "NeckW",
    "首軸D": "NeckW",
    "頭": "Head",
    "左目": "LeftEye",
    "右目": "RightEye",
    "左目戻": "LeftEyeBack",
    "右目戻": "RightEyeBack",
    "両目": "BothEyes",
    "左肩": "LeftShoulder",
    "右肩": "RightShoulder",
    "左腕": "LeftArm",
    "右腕": "RightArm",
    "左ひじ": "LeftElbow",
    "右ひじ": "RightElbow",
    "左手首": "LeftWrist",
    "右手首": "RightWrist",
    "舌親": "TongueRoot",
    "歯上": "UpperTeeth",
    "歯下": "LowerTeeth",
}

# Curated canonical ASCII name -> (candidate PMX Japanese morph names in priority order, required).
CURATED_MORPHS: list[tuple[str, tuple[str, ...], bool]] = [
    # Eyes
    ("blink", ("まばたき", "瞬き"), True),
    ("smile_eyes", ("笑い", "にっこり目"), False),
    ("wink_left", ("ウィンク", "ウィンク左", "ｳｨﾝｸ"), False),
    ("wink_right", ("ウィンク右", "ｳｨﾝｸ右"), False),
    ("wink2_left", ("ウィンク２", "ｳｨﾝｸ2"), False),
    ("wink2_right", ("ｳｨﾝｸ２右", "ウィンク２右"), False),
    ("relaxed_eyes", ("なごみ", "たれ目"), False),
    ("surprised_eyes", ("びっくり", "驚き"), False),
    ("stare_eyes", ("じと目", "ジト目"), False),
    ("serious_eyes", ("ｷﾘｯ", "キリッ", "じと目２"), False),
    ("sad_eyes", ("悲しい目", "困り目", "たれ目", "じと目"), False),
    ("heart_eyes", ("はぁと", "ハート目"), False),
    ("star_eyes", ("星目", "星", "ハイライト星"), False),
    ("cat_eyes", ("ねこ目",), False),
    ("pupil_small", ("瞳小", "瞳孔小"), False),
    # Mouth / Visemes
    ("mouth_a", ("あ", "あ２"), True),
    ("mouth_i", ("い",), False),
    ("mouth_u", ("う",), False),
    ("mouth_e", ("え",), False),
    ("mouth_o", ("お",), False),
    ("mouth_smile", ("にっこり", "にやり", "笑顔"), False),
    ("mouth_smirk", ("にやり", "ニヤリ"), False),
    ("mouth_wa", ("ワ", "わ"), False),
    ("mouth_cat", ("ω",), False),
    ("mouth_n", ("ん",), False),
    ("mouth_frown", ("∧", "▲"), False),
    ("mouth_corners_up", ("口角上げ",), False),
    ("mouth_corners_down", ("口角下げ",), False),
    # Eyebrows
    ("brow_happy", ("にこり", "微笑み"), False),
    ("brow_sad", ("困る", "困り"), False),
    ("brow_angry", ("怒り", "怒る"), False),
    ("brow_serious", ("真面目",), False),
    ("brow_up", ("上", "眉上"), False),
    ("brow_down", ("下", "眉下"), False),
    # Face overlays
    ("blush", ("照れ", "頬染め", "赤面"), False),
    ("blush2", ("照れ２",), False),
    ("tears", ("涙",), False),
    ("excited", ("Excited!",), False),
]


def classify_material_name(index: int, jp: str, en: str, diff_a: float) -> str:
    """Assign a pure-ASCII semantic material name usable by MakeMikuToonMaterial across any MMD PMX."""
    jl = jp.strip().lower()
    el = en.strip().lower()
    if el in ("en", "material", "mat", "none"):
        el = ""
    both = f"{jl} {el}"

    # Preserve already-clean Tda/Sour ASCII names if recognized directly.
    if jp.strip().isascii() and any(
        k in jl for k in ("face00", "face01", "eye_hi", "hair00", "hair01", "hairshadow", "cheek", "body_skin", "body_decal", "lens", "megane", "body_led")
    ):
        clean = re.sub(r"[^A-Za-z0-9_]+", "_", jp.strip()).strip("_")
        return f"Mat{index:02d}_{clean}"

    # Semantic classification covering Japanese & English PMX naming conventions.
    jl_clean = jl.replace("◆", "").strip()
    if any(k in both for k in ("hairshadow", "hair_shadow", "fhshadow", "髪影", "目影")):
        return f"Mat{index:02d}_hairshadow"
    if any(k in both for k in ("cheek", "blush", "照れ", "頬染")):
        return f"Mat{index:02d}_blush"
    if any(k in both for k in ("tear", "涙")):
        return f"Mat{index:02d}_tears"
    if any(k in both for k in ("lens", "レンズ")):
        return f"Mat{index:02d}_lens"
    if any(k in both for k in ("eye_hi", "ハイライト", "eyehighlight")) or jl_clean in ("hl", "hl2"):
        return f"Mat{index:02d}_eye_hi"
    if any(k in both for k in ("hair_transparent", "前髪裏", "fhair+", "bhair+", "fhair2+", "fhair3+", "fhair4+", "bhairex+")):
        return f"Mat{index:02d}_hair_trans"
    if any(k in both for k in ("decal", "01", "vocaloid", "expression", "透過", "青ざめ", "腹黒", "ハート", "星")):
        return f"Mat{index:02d}_decal_alpha"
    if any(k in both for k in ("outline",)):
        return f"Mat{index:02d}_outline_mesh"
    if any(k in both for k in ("瞳", "白目", "白眼", "黒目", "口", "oral", "歯", "舌", "眉", "まゆ", "まつげ", "睫毛", "eyes", "eyeball", "eyelash", "eyesocket", "brow", "mouth", "tongue", "teeth", "nose", "crease", "まぶた", "エッジ無", "せん無", "はぅ")) or jl_clean in ("目", "eye", "lip"):
        return f"Mat{index:02d}_face_detail"
    if any(k in both for k in ("face", "顔", "頭")):
        return f"Mat{index:02d}_face00"
    if any(k in both for k in ("skin", "肌", "首", "爪", "hands", "nails")) or jl_clean in ("体", "体2", "body", "neck", "jaw"):
        return f"Mat{index:02d}_body_skin"
    if any(k in both for k in ("hair", "髪", "ツインテ", "前髪", "後髪", "横髪", "tail_1", "tail_2", "tail_s")):
        return f"Mat{index:02d}_hair00"
    if any(k in both for k in ("led", "glow", "発光", "_al")) or jl_clean.endswith("al"):
        return f"Mat{index:02d}_led"
    if any(k in both for k in ("megane", "眼鏡", "メガネ")):
        return f"Mat{index:02d}_megane"
    if diff_a < 0.95:
        return f"Mat{index:02d}_trans"
    return f"Mat{index:02d}_cloth"


class PmxReader:
    def __init__(self, data: bytes):
        self.data = data
        self.pos = 0

    def read_bytes(self, n: int) -> bytes:
        out = self.data[self.pos : self.pos + n]
        self.pos += n
        return out

    def read_fmt(self, fmt: str):
        sz = struct.calcsize(fmt)
        vals = struct.unpack_from(fmt, self.data, self.pos)
        self.pos += sz
        return vals[0] if len(vals) == 1 else vals

    def read_int(self, sz: int, signed: bool = True) -> int:
        fmt = {1: "b" if signed else "B", 2: "h" if signed else "H", 4: "i" if signed else "I"}[sz]
        return self.read_fmt("<" + fmt)

    def read_str(self, enc: str) -> str:
        n = self.read_fmt("<i")
        raw = self.read_bytes(n)
        return raw.decode(enc, errors="replace")


def parse_pmx(path: Path) -> dict:
    r = PmxReader(path.read_bytes())
    magic = r.read_bytes(4)
    assert magic == b"PMX ", f"Unexpected PMX magic: {magic!r}"
    version = r.read_fmt("<f")
    gcount = r.read_fmt("<B")
    g = list(r.read_bytes(gcount))
    enc = "utf-16-le" if g[0] == 0 else "utf-8"
    add_uv, v_sz, t_sz, m_sz, b_sz, mo_sz, r_sz = g[1:8]

    model_info = [r.read_str(enc) for _ in range(4)]

    vcount = r.read_fmt("<i")
    positions = []
    normals = []
    uvs = []
    skin_indices = []
    skin_weights = []
    for _ in range(vcount):
        px, py, pz, nx, ny, nz, u, v = r.read_fmt("<8f")
        if add_uv:
            r.pos += 16 * add_uv
        wt = r.read_fmt("<B")
        if wt == 0:
            b0 = r.read_int(b_sz)
            bi = [max(0, b0), 0, 0, 0]
            bw = [1.0, 0.0, 0.0, 0.0]
        elif wt == 1:
            b0 = r.read_int(b_sz)
            b1 = r.read_int(b_sz)
            w0 = r.read_fmt("<f")
            bi = [max(0, b0), max(0, b1), 0, 0]
            bw = [w0, 1.0 - w0, 0.0, 0.0]
        elif wt == 2:
            b0, b1, b2, b3 = [r.read_int(b_sz) for _ in range(4)]
            w0, w1, w2, w3 = r.read_fmt("<4f")
            bi = [max(0, b0), max(0, b1), max(0, b2), max(0, b3)]
            bw = [w0, w1, w2, w3]
        elif wt == 3:
            b0 = r.read_int(b_sz)
            b1 = r.read_int(b_sz)
            w0 = r.read_fmt("<f")
            r.pos += 36  # SDEF C, R0, R1
            bi = [max(0, b0), max(0, b1), 0, 0]
            bw = [w0, 1.0 - w0, 0.0, 0.0]
        else:
            raise ValueError(f"Unsupported PMX weight type {wt}")
        r.pos += 4  # edge scale

        # Clamp/renormalize weights safely.
        bw = [max(0.0, w) if math.isfinite(w) else 0.0 for w in bw]
        total = sum(bw)
        if total <= 1e-8:
            bw = [1.0, 0.0, 0.0, 0.0]
            bi = [0, 0, 0, 0]
        else:
            bw = [w / total for w in bw]

        # Negate Z to convert PMX LH -> USD RH Y-up (+Z forward).
        positions.append((px, py, -pz))
        nlen = math.sqrt(nx * nx + ny * ny + nz * nz)
        if nlen > 1e-8:
            normals.append((nx / nlen, ny / nlen, -nz / nlen))
        else:
            normals.append((0.0, 0.0, 1.0))
        uvs.append((u, 1.0 - v))
        skin_indices.append(bi)
        skin_weights.append(bw)

    icount = r.read_fmt("<i")
    idx_fmt = {1: "B", 2: "H", 4: "I"}[v_sz]
    indices = list(r.read_fmt(f"<{icount}{idx_fmt}"))

    tcount = r.read_fmt("<i")
    textures = [r.read_str(enc).replace("\\", "/") for _ in range(tcount)]

    mcount = r.read_fmt("<i")
    materials = []
    idx_cursor = 0
    for i in range(mcount):
        jp = r.read_str(enc)
        en = r.read_str(enc)
        diff = r.read_fmt("<4f")
        r.pos += 12 + 4 + 12  # spec, amb
        draw_flags = r.read_fmt("<B")
        r.pos += 16 + 4  # edge
        ti = r.read_int(t_sz)
        r.read_int(t_sz)  # sphere tex
        r.pos += 1  # sphere mode
        sf = r.read_fmt("<B")
        if sf:
            r.pos += 1
        else:
            r.read_int(t_sz)
        r.read_str(enc)  # memo
        fcnt = r.read_fmt("<i")
        materials.append(
            {
                "index": i,
                "jp": jp,
                "name": classify_material_name(i, jp, en, diff[3]),
                "diffuse": diff,
                "double_sided": bool(draw_flags & 1),
                "texture": textures[ti] if 0 <= ti < len(textures) else "",
                "index_start": idx_cursor,
                "index_count": fcnt,
            }
        )
        idx_cursor += fcnt

    bcount = r.read_fmt("<i")
    bones = []
    for i in range(bcount):
        jp = r.read_str(enc)
        en = r.read_str(enc)
        bx, by, bz = r.read_fmt("<3f")
        parent = r.read_int(b_sz)
        r.pos += 4  # deform layer
        fl = r.read_fmt("<H")
        if fl & 1:
            r.read_int(b_sz)
        else:
            r.pos += 12
        if fl & 0x100 or fl & 0x200:
            r.read_int(b_sz)
            r.pos += 4
        if fl & 0x400:
            r.pos += 12
        if fl & 0x800:
            r.pos += 24
        if fl & 0x2000:
            r.pos += 4
        if fl & 0x20:
            r.read_int(b_sz)
            r.pos += 8
            lc = r.read_fmt("<i")
            for _ in range(lc):
                r.read_int(b_sz)
                lim = r.read_fmt("<B")
                if lim:
                    r.pos += 24
        bones.append({"index": i, "jp": jp, "en": en, "pos": (bx, by, -bz), "parent": parent})

    mocount = r.read_fmt("<i")
    morphs = []
    for i in range(mocount):
        jp = r.read_str(enc)
        en = r.read_str(enc)
        panel, mtype = r.read_fmt("<2B")
        cnt = r.read_fmt("<i")
        entries = []
        if mtype == 0:  # Group
            for _ in range(cnt):
                midx = r.read_int(mo_sz)
                mw = r.read_fmt("<f")
                entries.append((midx, mw))
        elif mtype == 1:  # Vertex
            for _ in range(cnt):
                vi = r.read_int(v_sz, signed=False)
                dx, dy, dz = r.read_fmt("<3f")
                entries.append((vi, (dx, dy, -dz)))
        elif mtype == 2:  # Bone
            for _ in range(cnt):
                bi = r.read_int(b_sz)
                tx, ty, tz = r.read_fmt("<3f")
                qx, qy, qz, qw = r.read_fmt("<4f")
                # Reflect Z: translation (tx, ty, -tz), quaternion (-qx, -qy, qz, qw)
                entries.append((bi, (tx, ty, -tz), (-qx, -qy, qz, qw)))
        elif mtype in (3, 4, 5, 6, 7):
            r.pos += cnt * (v_sz + 16)
        elif mtype == 8:
            r.pos += cnt * (m_sz + 113)
        else:
            raise ValueError(f"Unknown morph type {mtype}")
        morphs.append({"index": i, "jp": jp, "en": en, "panel": panel, "type": mtype, "entries": entries})

    # Skip display frames
    dfcount = r.read_fmt("<i")
    for _ in range(dfcount):
        r.read_str(enc)
        r.read_str(enc)
        r.pos += 1
        ec = r.read_fmt("<i")
        for _ in range(ec):
            et = r.read_fmt("<B")
            r.read_int(b_sz if et == 0 else mo_sz)

    # Rigid bodies
    rbcount = r.read_fmt("<i")
    rigid_bodies = []
    for i in range(rbcount):
        jp = r.read_str(enc)
        en = r.read_str(enc)
        bi = r.read_int(b_sz)
        grp = r.read_fmt("<B")
        mask = r.read_fmt("<H")
        shape = r.read_fmt("<B")
        sx, sy, sz = r.read_fmt("<3f")
        px, py, pz = r.read_fmt("<3f")
        rx, ry, rz = r.read_fmt("<3f")
        mass, ldamp, adamp, rest, fric = r.read_fmt("<5f")
        mode = r.read_fmt("<B")
        rigid_bodies.append(
            {
                "index": i,
                "jp": jp,
                "bone": bi,
                "group": grp,
                "mask": mask,
                "shape": shape,
                "size": (sx, sy, sz),
                "pos": (px, py, -pz),
                # Reflect Z on XYZ Euler rotation: (-rx, -ry, rz) matches three.js MMDLoader.
                "rot": (-rx, -ry, rz),
                "mass": mass,
                "ldamp": ldamp,
                "adamp": adamp,
                "rest": rest,
                "fric": fric,
                "mode": mode,
            }
        )

    # Joints (6-DOF springs)
    jcount = r.read_fmt("<i")
    joints = []
    for i in range(jcount):
        jp = r.read_str(enc)
        en = r.read_str(enc)
        jtype = r.read_fmt("<B")
        ra = r.read_int(r_sz)
        rb = r.read_int(r_sz)
        px, py, pz = r.read_fmt("<3f")
        rx, ry, rz = r.read_fmt("<3f")
        lmin = r.read_fmt("<3f")
        lmax = r.read_fmt("<3f")
        amin = r.read_fmt("<3f")
        amax = r.read_fmt("<3f")
        lspr = r.read_fmt("<3f")
        aspr = r.read_fmt("<3f")
        joints.append(
            {
                "a": ra,
                "b": rb,
                "pos": (px, py, -pz),
                "rot": (-rx, -ry, rz),
                "lmin": (lmin[0], lmin[1], -lmax[2]),
                "lmax": (lmax[0], lmax[1], -lmin[2]),
                "amin": (-amax[0], -amax[1], amin[2]),
                "amax": (-amin[0], -amin[1], amax[2]),
                "lspr": lspr,
                "aspr": aspr,
            }
        )

    return {
        "version": version,
        "info": model_info,
        "positions": positions,
        "normals": normals,
        "uvs": uvs,
        "skin_indices": skin_indices,
        "skin_weights": skin_weights,
        "indices": indices,
        "materials": materials,
        "bones": bones,
        "morphs": morphs,
        "rigid_bodies": rigid_bodies,
        "joints": joints,
    }


def quat_rotate(q: tuple[float, float, float, float], v: tuple[float, float, float]) -> tuple[float, float, float]:
    qx, qy, qz, qw = q
    vx, vy, vz = v
    tx = 2.0 * (qy * vz - qz * vy)
    ty = 2.0 * (qz * vx - qx * vz)
    tz = 2.0 * (qx * vy - qy * vx)
    return (
        vx + qw * tx + (qy * tz - qz * ty),
        vy + qw * ty + (qz * tx - qx * tz),
        vz + qw * tz + (qx * ty - qy * tx),
    )


def quat_slerp_from_identity(q: tuple[float, float, float, float], w: float) -> tuple[float, float, float, float]:
    qx, qy, qz, qw = q
    if qw < 0.0:
        qx, qy, qz, qw = -qx, -qy, -qz, -qw
    sin_half = math.sqrt(qx * qx + qy * qy + qz * qz)
    if sin_half < 1e-7:
        return (0.0, 0.0, 0.0, 1.0)
    half_angle = math.atan2(sin_half, max(-1.0, min(1.0, qw))) * w
    s = math.sin(half_angle) / sin_half
    return (qx * s, qy * s, qz * s, math.cos(half_angle))


def euler_yxz_to_mat4_row_vec(pos: tuple[float, float, float], rot: tuple[float, float, float]) -> list[list[float]]:
    """Build USD row-vector 4x4 matrix (translation in row 3) matching PMX/MMD YXZ Euler (R = Ry * Rx * Rz)."""
    rx, ry, rz = rot
    cx, sx = math.cos(rx), math.sin(rx)
    cy, sy = math.cos(ry), math.sin(ry)
    cz, sz = math.cos(rz), math.sin(rz)
    # Column-vector rotation R = Ry(ry) * Rx(rx) * Rz(rz) (DirectX YawPitchRoll / MMD PMX convention)
    r00 = cy * cz + sy * sx * sz
    r01 = -cy * sz + sy * sx * cz
    r02 = sy * cx
    r10 = cx * sz
    r11 = cx * cz
    r12 = -sx
    r20 = -sy * cz + cy * sx * sz
    r21 = sy * sz + cy * sx * cz
    r22 = cy * cx
    # Transpose to USD row-vector layout (translation on row 3).
    return [
        [r00, r10, r20, 0.0],
        [r01, r11, r21, 0.0],
        [r02, r12, r22, 0.0],
        [pos[0], pos[1], pos[2], 1.0],
    ]


def mat4_mul_row_vec(a: list[list[float]], b: list[list[float]]) -> list[list[float]]:
    """Row-vector multiplication: v * (a * b) == (v * a) * b."""
    out = [[0.0] * 4 for _ in range(4)]
    for i in range(4):
        for j in range(4):
            out[i][j] = sum(a[i][k] * b[k][j] for k in range(4))
    return out


def translation_mat4_row_vec(pos: tuple[float, float, float]) -> list[list[float]]:
    return [
        [1.0, 0.0, 0.0, 0.0],
        [0.0, 1.0, 0.0, 0.0],
        [0.0, 0.0, 1.0, 0.0],
        [pos[0], pos[1], pos[2], 1.0],
    ]


def expand_morph_to_deltas(pmx: dict, morph_idx: int, scale: float, v_deltas: dict[int, list[float]], b_deltas: dict[int, tuple[list[float], list[tuple[tuple[float, float, float, float], float]]]]):
    m = pmx["morphs"][morph_idx]
    if m["type"] == 0:  # Group
        for child_idx, child_w in m["entries"]:
            if 0 <= child_idx < len(pmx["morphs"]):
                expand_morph_to_deltas(pmx, child_idx, scale * child_w, v_deltas, b_deltas)
    elif m["type"] == 1:  # Vertex
        for vi, (dx, dy, dz) in m["entries"]:
            acc = v_deltas.get(vi)
            if acc is None:
                v_deltas[vi] = [dx * scale, dy * scale, dz * scale]
            else:
                acc[0] += dx * scale
                acc[1] += dy * scale
                acc[2] += dz * scale
    elif m["type"] == 2:  # Bone
        for bi, (tx, ty, tz), q in m["entries"]:
            entry = b_deltas.get(bi)
            if entry is None:
                b_deltas[bi] = ([tx * scale, ty * scale, tz * scale], [(q, scale)])
            else:
                entry[0][0] += tx * scale
                entry[0][1] += ty * scale
                entry[0][2] += tz * scale
                entry[1].append((q, scale))


def compute_vertex_normals(pts: list[tuple[float, float, float]], tris: list[tuple[int, int, int]]) -> list[tuple[float, float, float]]:
    acc = [[0.0, 0.0, 0.0] for _ in range(len(pts))]
    for a, b, c in tris:
        pa, pb, pc = pts[a], pts[b], pts[c]
        e1 = (pb[0] - pa[0], pb[1] - pa[1], pb[2] - pa[2])
        e2 = (pc[0] - pa[0], pc[1] - pa[1], pc[2] - pa[2])
        nx = e1[1] * e2[2] - e1[2] * e2[1]
        ny = e1[2] * e2[0] - e1[0] * e2[2]
        nz = e1[0] * e2[1] - e1[1] * e2[0]
        for idx in (a, b, c):
            acc[idx][0] += nx
            acc[idx][1] += ny
            acc[idx][2] += nz
    out = []
    for nx, ny, nz in acc:
        l = math.sqrt(nx * nx + ny * ny + nz * nz)
        if l > 1e-8:
            out.append((nx / l, ny / l, nz / l))
        else:
            out.append((0.0, 0.0, 1.0))
    return out


def fmt_num(x: float) -> str:
    if not math.isfinite(x):
        raise ValueError(f"Non-finite value: {x}")
    if abs(x) < 1e-7:
        return "0"
    return f"{x:.6f}".rstrip("0").rstrip(".")


def fmt_vec3(v: tuple[float, float, float]) -> str:
    return f"({fmt_num(v[0])},{fmt_num(v[1])},{fmt_num(v[2])})"


def fmt_vec2(v: tuple[float, float]) -> str:
    return f"({fmt_num(v[0])},{fmt_num(v[1])})"


def fmt_mat4(m: list[list[float]]) -> str:
    rows = [f"({','.join(fmt_num(x) for x in row)})" for row in m]
    return f"({','.join(rows)})"


def parse_pmd(path: Path) -> dict:
    """Parse legacy MMD PMD v1.0 files (e.g. official bundled Animasa Miku_Hatsune_Ver2.pmd) into the same schema as parse_pmx."""
    data = path.read_bytes()
    assert data[:3] == b"Pmd", f"Unexpected PMD magic: {data[:3]!r}"
    version = struct.unpack_from("<f", data, 3)[0]
    model_name = data[7:27].split(b"\x00", 1)[0].decode("cp932", errors="replace")
    model_comment = data[27:283].split(b"\x00", 1)[0].decode("cp932", errors="replace")
    pos = 283

    vcount = struct.unpack_from("<I", data, pos)[0]
    pos += 4
    positions: list[tuple[float, float, float]] = []
    normals: list[tuple[float, float, float]] = []
    uvs: list[tuple[float, float]] = []
    skin_indices: list[list[int]] = []
    skin_weights: list[list[float]] = []
    for _ in range(vcount):
        px, py, pz, nx, ny, nz, u, v, b0, b1, bw0, _edge = struct.unpack_from("<8fHHBB", data, pos)
        pos += 38
        w0 = max(0.0, min(1.0, bw0 / 100.0))
        positions.append((px, py, -pz))
        nlen = math.sqrt(nx * nx + ny * ny + nz * nz)
        normals.append((nx / nlen, ny / nlen, -nz / nlen) if nlen > 1e-8 else (0.0, 0.0, 1.0))
        uvs.append((u, 1.0 - v))
        skin_indices.append([b0, b1, 0, 0])
        skin_weights.append([w0, 1.0 - w0, 0.0, 0.0])

    icount = struct.unpack_from("<I", data, pos)[0]
    pos += 4
    indices = list(struct.unpack_from(f"<{icount}H", data, pos))
    pos += icount * 2

    mcount = struct.unpack_from("<I", data, pos)[0]
    pos += 4
    materials = []
    idx_cursor = 0
    for i in range(mcount):
        dr, dg, db, da = struct.unpack_from("<4f", data, pos)
        pos += 16
        _spec_p = struct.unpack_from("<f", data, pos)[0]
        pos += 4 + 12  # spec_p, spec
        ar, ag, ab = struct.unpack_from("<3f", data, pos)
        pos += 12 + 2  # amb, toon, edge
        fcnt = struct.unpack_from("<I", data, pos)[0]
        pos += 4
        tex_raw = data[pos : pos + 20].split(b"\x00", 1)[0].decode("cp932", errors="replace")
        pos += 20
        # PMD combines texture*sphere in one string; keep only the base texture (not .sph/.spa).
        tex = tex_raw.split("*", 1)[0].replace("\\", "/")
        if tex.lower().endswith((".sph", ".spa")):
            tex = ""
        # Classify classic PMD materials semantically (eye texture, skin tone, hair teal, cloth).
        if "eye" in tex.lower():
            mname = f"Mat{i:02d}_face_detail"
        elif dr > 0.72 and 0.60 < dg < 0.78 and 0.50 < db < 0.70 and not tex:
            mname = f"Mat{i:02d}_face00"
        elif dg > 0.45 and db > 0.45 and dr < 0.25 and not tex:
            mname = f"Mat{i:02d}_hair00"
        else:
            mname = f"Mat{i:02d}_cloth"
        # MMD adds material ambient to diffuse on flat-shaded PMD materials; fold ambient in so skin/cloth match MMD brightness.
        out_diff = (dr, dg, db, da) if tex else (min(1.0, dr + 0.55 * ar), min(1.0, dg + 0.55 * ag), min(1.0, db + 0.55 * ab), da)
        materials.append(
            {
                "index": i,
                "jp": f"pmd_mat_{i}",
                "name": mname,
                "diffuse": out_diff,
                "double_sided": True,
                "texture": tex,
                "index_start": idx_cursor,
                "index_count": fcnt,
            }
        )
        idx_cursor += fcnt

    bcount = struct.unpack_from("<H", data, pos)[0]
    pos += 2
    bones = []
    for i in range(bcount):
        bname = data[pos : pos + 20].split(b"\x00", 1)[0].decode("cp932", errors="replace")
        parent, _tail, _btype, _ik = struct.unpack_from("<HHBH", data, pos + 20)
        bx, by, bz = struct.unpack_from("<3f", data, pos + 27)
        pos += 39
        bones.append({"index": i, "jp": bname, "en": "", "pos": (bx, by, -bz), "parent": -1 if parent == 0xFFFF else parent})

    ikcount = struct.unpack_from("<H", data, pos)[0]
    pos += 2
    for _ in range(ikcount):
        clen = data[pos + 4]
        pos += 11 + clen * 2

    skcount = struct.unpack_from("<H", data, pos)[0]
    pos += 2
    base_indices: list[int] = []
    morphs = []
    for i in range(skcount):
        sname = data[pos : pos + 20].split(b"\x00", 1)[0].decode("cp932", errors="replace")
        scnt, stype = struct.unpack_from("<IB", data, pos + 20)
        pos += 25
        raw_entries = []
        for _ in range(scnt):
            vi, dx, dy, dz = struct.unpack_from("<I3f", data, pos)
            pos += 16
            raw_entries.append((vi, (dx, dy, -dz)))
        if i == 0 and stype == 0:
            base_indices = [vi for vi, _ in raw_entries]
            morphs.append({"index": i, "jp": sname, "en": "", "panel": 0, "type": 1, "entries": []})
        else:
            mapped = [(base_indices[vi], d) for vi, d in raw_entries if 0 <= vi < len(base_indices)]
            morphs.append({"index": i, "jp": sname, "en": "", "panel": stype, "type": 1, "entries": mapped})

    # Skip display lists, English names, and toon texture table to reach optional physics section.
    rigid_bodies = []
    joints = []
    if pos < len(data):
        sdc = data[pos]
        pos += 1 + sdc * 2
        bdnc = data[pos]
        pos += 1 + bdnc * 50
        bdc = struct.unpack_from("<I", data, pos)[0]
        pos += 4 + bdc * 3
        if pos < len(data):
            ef = data[pos]
            pos += 1
            if ef:
                pos += 20 + 256 + bcount * 20 + max(0, skcount - 1) * 20 + bdnc * 50
        if pos + 1000 <= len(data):
            pos += 1000
        if pos + 4 <= len(data):
            rbcount = struct.unpack_from("<I", data, pos)[0]
            pos += 4
            for i in range(rbcount):
                rname = data[pos : pos + 20].split(b"\x00", 1)[0].decode("cp932", errors="replace")
                bi, grp, mask, shape = struct.unpack_from("<HBHB", data, pos + 20)
                sx, sy, sz, rx_off, ry_off, rz_off, rot_x, rot_y, rot_z = struct.unpack_from("<9f", data, pos + 26)
                mass, ldamp, adamp, rest, fric, mode = struct.unpack_from("<5fB", data, pos + 62)
                pos += 83
                bone_idx = -1 if bi == 0xFFFF else bi
                bp = bones[bone_idx]["pos"] if 0 <= bone_idx < len(bones) else (0.0, 0.0, 0.0)
                rigid_bodies.append(
                    {
                        "index": i,
                        "jp": rname,
                        "bone": bone_idx,
                        "group": grp,
                        "mask": mask,
                        "shape": shape,
                        "size": (sx, sy, sz),
                        "pos": (bp[0] + rx_off, bp[1] + ry_off, bp[2] - rz_off),
                        "rot": (-rot_x, -rot_y, rot_z),
                        "mass": mass,
                        "ldamp": ldamp,
                        "adamp": adamp,
                        "rest": rest,
                        "fric": fric,
                        "mode": mode,
                    }
                )
        if pos + 4 <= len(data):
            jcount = struct.unpack_from("<I", data, pos)[0]
            pos += 4
            for _ in range(jcount):
                ra, rb = struct.unpack_from("<II", data, pos + 20)
                px, py, pz, rx, ry, rz = struct.unpack_from("<6f", data, pos + 28)
                lmin = struct.unpack_from("<3f", data, pos + 52)
                lmax = struct.unpack_from("<3f", data, pos + 64)
                amin = struct.unpack_from("<3f", data, pos + 76)
                amax = struct.unpack_from("<3f", data, pos + 88)
                lspr = struct.unpack_from("<3f", data, pos + 100)
                aspr = struct.unpack_from("<3f", data, pos + 112)
                pos += 124
                joints.append(
                    {
                        "a": ra,
                        "b": rb,
                        "pos": (px, py, -pz),
                        "rot": (-rx, -ry, rz),
                        "lmin": (lmin[0], lmin[1], -lmax[2]),
                        "lmax": (lmax[0], lmax[1], -lmin[2]),
                        "amin": (-amax[0], -amax[1], amin[2]),
                        "amax": (-amin[0], -amin[1], amax[2]),
                        "lspr": lspr,
                        "aspr": aspr,
                    }
                )

    return {
        "version": version,
        "info": [model_name, "", model_comment, ""],
        "positions": positions,
        "normals": normals,
        "uvs": uvs,
        "skin_indices": skin_indices,
        "skin_weights": skin_weights,
        "indices": indices,
        "materials": materials,
        "bones": bones,
        "morphs": morphs,
        "rigid_bodies": rigid_bodies,
        "joints": joints,
    }


def main() -> int:
    pmx_path = DEFAULT_PMX
    out_dir = OUT_DIR
    for arg in sys.argv[1:]:
        if arg.startswith("--pmx="):
            pmx_path = Path(arg[6:])
        elif arg.startswith("--out="):
            out_dir = Path(arg[6:])
    if not pmx_path.is_file():
        print(f"ERROR: PMX/PMD not found: {pmx_path}", file=sys.stderr)
        return 1
    source_dir = pmx_path.parent

    pmx = parse_pmd(pmx_path) if pmx_path.suffix.lower() == ".pmd" else parse_pmx(pmx_path)
    bones = pmx["bones"]

    # Topological sort of bones.
    sorted_bones: list[int] = []
    seen: set[int] = set()

    def visit(i: int):
        if i in seen:
            return
        p = bones[i]["parent"]
        if 0 <= p < len(bones):
            visit(p)
        seen.add(i)
        sorted_bones.append(i)

    for i in range(len(bones)):
        visit(i)

    remap = {old: new for new, old in enumerate(sorted_bones)}
    used_leaf_names: set[str] = set()
    leaf_names: dict[int, str] = {}
    for old in sorted_bones:
        base_name = SEMANTIC_BONES.get(bones[old]["jp"], f"b{old}")
        if base_name in used_leaf_names:
            base_name = f"{base_name}_{old}"
        used_leaf_names.add(base_name)
        leaf_names[old] = base_name

    joint_paths: list[str] = []
    path_by_old: dict[int, str] = {}
    for old in sorted_bones:
        p = bones[old]["parent"]
        if 0 <= p < len(bones):
            jp = f"{path_by_old[p]}/{leaf_names[old]}"
        else:
            jp = leaf_names[old]
        path_by_old[old] = jp
        joint_paths.append(jp)

    # Compute rest (local) and bind (world) matrices.
    rest_mats = []
    bind_mats = []
    for old in sorted_bones:
        pos = bones[old]["pos"]
        p = bones[old]["parent"]
        if 0 <= p < len(bones):
            pp = bones[p]["pos"]
            local = (pos[0] - pp[0], pos[1] - pp[1], pos[2] - pp[2])
        else:
            local = pos
        rest_mats.append(translation_mat4_row_vec(local))
        bind_mats.append(translation_mat4_row_vec(pos))

    # Build lookup from Japanese morph name -> index.
    morph_by_jp = {m["jp"]: m["index"] for m in pmx["morphs"]}

    # Expand curated morphs into per-global-vertex position deltas (including any baked BoneMorph).
    expanded_morphs: dict[str, dict[int, tuple[float, float, float]]] = {}
    manifest_morphs = []
    for canonical, candidates, required in CURATED_MORPHS:
        jp_name = next((c for c in candidates if c in morph_by_jp), None)
        if jp_name is None:
            if required:
                raise RuntimeError(f"Required PMX morph missing: {canonical} ({candidates})")
            continue
        v_deltas: dict[int, list[float]] = {}
        b_deltas: dict[int, tuple[list[float], list[tuple[tuple[float, float, float, float], float]]]] = {}
        expand_morph_to_deltas(pmx, morph_by_jp[jp_name], 1.0, v_deltas, b_deltas)

        # Bake bone morphs (e.g. 歯舌 -> TongueRoot / UpperTeeth / LowerTeeth) onto affected vertices.
        baked_bone_verts = 0
        if b_deltas:
            # Propagate bone morphs to descendant bones of affected bones (e.g. 舌1..3 under 舌親).
            affected_descendants: dict[int, int] = {}
            for b_idx in range(len(bones)):
                cur = b_idx
                while 0 <= cur < len(bones):
                    if cur in b_deltas:
                        affected_descendants[b_idx] = cur
                        break
                    cur = bones[cur]["parent"]

            for vi in range(len(pmx["positions"])):
                bi_list = pmx["skin_indices"][vi]
                bw_list = pmx["skin_weights"][vi]
                p0 = pmx["positions"][vi]
                total_dx = total_dy = total_dz = 0.0
                hit = False
                for bi, bw in zip(bi_list, bw_list):
                    if bw <= 0.0 or bi not in affected_descendants:
                        continue
                    src_b = affected_descendants[bi]
                    pivot = bones[src_b]["pos"]
                    t_off, q_list = b_deltas[src_b]
                    rel = (p0[0] - pivot[0], p0[1] - pivot[1], p0[2] - pivot[2])
                    rot_rel = rel
                    for q, qw in q_list:
                        qs = quat_slerp_from_identity(q, qw)
                        rot_rel = quat_rotate(qs, rot_rel)
                    dx = (pivot[0] + rot_rel[0] + t_off[0]) - p0[0]
                    dy = (pivot[1] + rot_rel[1] + t_off[1]) - p0[1]
                    dz = (pivot[2] + rot_rel[2] + t_off[2]) - p0[2]
                    total_dx += dx * bw
                    total_dy += dy * bw
                    total_dz += dz * bw
                    hit = True
                if hit and (abs(total_dx) > 1e-6 or abs(total_dy) > 1e-6 or abs(total_dz) > 1e-6):
                    baked_bone_verts += 1
                    acc = v_deltas.get(vi)
                    if acc is None:
                        v_deltas[vi] = [total_dx, total_dy, total_dz]
                    else:
                        acc[0] += total_dx
                        acc[1] += total_dy
                        acc[2] += total_dz

        cleaned: dict[int, tuple[float, float, float]] = {}
        max_disp = 0.0
        for vi, d in v_deltas.items():
            mag = math.sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2])
            if mag > 1e-6:
                cleaned[vi] = (d[0], d[1], d[2])
                if mag > max_disp:
                    max_disp = mag
        if not cleaned:
            if required:
                raise RuntimeError(f"Curated morph '{canonical}' ({jp_name}) produced 0 displaced vertices!")
            continue
        if max_disp > 10.0:
            continue
        expanded_morphs[canonical] = cleaned
        manifest_morphs.append(
            {
                "name": canonical,
                "pmx_name": jp_name,
                "pmx_type": pmx["morphs"][morph_by_jp[jp_name]]["type"],
                "affected_global_vertices": len(cleaned),
                "baked_bone_vertices": baked_bone_verts,
                "max_displacement_pmx": round(max_disp, 5),
                "affected_parts": [],
            }
        )
    manifest_by_name = {entry["name"]: entry for entry in manifest_morphs}

    # Build a gentle 4-second looping idle breathing SkelAnimation (60 fps).
    # Automatically solves 1-link W-IK helper bones (首W, 左腕W, 右腕W) if present in the rig.
    fps = 60
    frame_count = 240
    bone_by_jp = {b["jp"]: b["index"] for b in bones}

    def bone_new_idx(jp_name: str) -> int | None:
        old = bone_by_jp.get(jp_name)
        return None if old is None else remap[old]

    def bone_rest_dir(from_jp: str, to_jp: str) -> tuple[float, float, float] | None:
        if from_jp not in bone_by_jp or to_jp not in bone_by_jp:
            return None
        p0 = bones[bone_by_jp[from_jp]]["pos"]
        p1 = bones[bone_by_jp[to_jp]]["pos"]
        dx, dy, dz = p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2]
        n = math.sqrt(dx * dx + dy * dy + dz * dz)
        return (dx / n, dy / n, dz / n) if n > 1e-6 else None

    idx_upper2 = bone_new_idx("上半身2")
    idx_neck = bone_new_idx("首")
    idx_neck_w = bone_new_idx("首W")
    if idx_neck_w is None:
        idx_neck_w = bone_new_idx("首軸D")
    idx_head = bone_new_idx("頭")
    idx_larm = bone_new_idx("左腕")
    idx_larm_w = bone_new_idx("左腕W")
    idx_larm_s = bone_new_idx("左腕S")
    idx_larm_d = bone_new_idx("左腕軸D")
    idx_rarm = bone_new_idx("右腕")
    idx_rarm_w = bone_new_idx("右腕W")
    idx_rarm_s = bone_new_idx("右腕S")
    idx_rarm_d = bone_new_idx("右腕軸D")

    dir_neck = bone_rest_dir("首W", "首W先")
    dir_larm = bone_rest_dir("左腕W", "左腕W先")
    dir_rarm = bone_rest_dir("右腕W", "右腕W先")
    dir_larm_s = bone_rest_dir("左腕S", "左腕S先")
    dir_rarm_s = bone_rest_dir("右腕S", "右腕S先")

    # Compute relaxed arm drop angle from actual rest pose so arms sit naturally ~62 deg below horizontal.
    arm_drop = 0.34
    if "左腕" in bone_by_jp and "左ひじ" in bone_by_jp:
        p0 = bones[bone_by_jp["左腕"]]["pos"]
        p1 = bones[bone_by_jp["左ひじ"]]["pos"]
        rest_elev = math.atan2(p1[1] - p0[1], max(1e-5, abs(p1[0] - p0[0])))  # negative radians below horizontal
        target_elev = -math.radians(62.0)
        arm_drop = max(0.0, rest_elev - target_elev)

    def axis_quat(ax: float, ay: float, az: float, rad: float) -> tuple[float, float, float, float]:
        # USD quatf is (w, x, y, z)
        h = 0.5 * rad
        s = math.sin(h)
        return (math.cos(h), ax * s, ay * s, az * s)

    def swing_w_ik(q_wxyz: tuple[float, float, float, float], rest_u: tuple[float, float, float]) -> tuple[float, float, float, float]:
        """Exact 1-link W-IK solution: shortest-arc quaternion mapping rest_u -> rotate(q_wxyz, rest_u)."""
        w, x, y, z = q_wxyz
        v = quat_rotate((x, y, z, w), rest_u)
        dot = max(-1.0, min(1.0, rest_u[0] * v[0] + rest_u[1] * v[1] + rest_u[2] * v[2]))
        cx = rest_u[1] * v[2] - rest_u[2] * v[1]
        cy = rest_u[2] * v[0] - rest_u[0] * v[2]
        cz = rest_u[0] * v[1] - rest_u[1] * v[0]
        qw = 1.0 + dot
        norm = math.sqrt(qw * qw + cx * cx + cy * cy + cz * cz)
        if norm < 1e-8:
            return (1.0, 0.0, 0.0, 0.0)
        return (qw / norm, cx / norm, cy / norm, cz / norm)

    # Rest local translations for each sorted joint.
    rest_trans = [(m[3][0], m[3][1], m[3][2]) for m in rest_mats]
    anim_rot_samples = []
    for f in range(frame_count + 1):
        phase = 2.0 * math.pi * (f / frame_count)
        breath = math.sin(phase)
        sway = math.sin(phase * 0.5)
        rots = [(1.0, 0.0, 0.0, 0.0)] * len(sorted_bones)
        if idx_upper2 is not None:
            rots[idx_upper2] = axis_quat(1, 0, 0, -0.015 * breath)
        q_neck = axis_quat(1, 0, 0, 0.012 * breath)
        if idx_neck is not None:
            rots[idx_neck] = q_neck
        if idx_neck_w is not None:
            rots[idx_neck_w] = swing_w_ik(q_neck, dir_neck) if dir_neck is not None else q_neck
        if idx_head is not None:
            rots[idx_head] = axis_quat(0, 0, 1, 0.014 * sway)
        q_larm = axis_quat(0, 0, 1, -arm_drop + 0.01 * breath)
        q_rarm = axis_quat(0, 0, 1, arm_drop - 0.01 * breath)
        if idx_larm is not None:
            rots[idx_larm] = q_larm
        if idx_larm_w is not None and dir_larm is not None:
            rots[idx_larm_w] = swing_w_ik(q_larm, dir_larm)
        if idx_larm_s is not None:
            rots[idx_larm_s] = swing_w_ik(q_larm, dir_larm_s) if dir_larm_s is not None else q_larm
        if idx_larm_d is not None:
            rots[idx_larm_d] = q_larm
        if idx_rarm is not None:
            rots[idx_rarm] = q_rarm
        if idx_rarm_w is not None and dir_rarm is not None:
            rots[idx_rarm_w] = swing_w_ik(q_rarm, dir_rarm)
        if idx_rarm_s is not None:
            rots[idx_rarm_s] = swing_w_ik(q_rarm, dir_rarm_s) if dir_rarm_s is not None else q_rarm
        if idx_rarm_d is not None:
            rots[idx_rarm_d] = q_rarm
        anim_rot_samples.append(rots)

    # Build rigid body physics config (same contract as export-miku-runtime.mjs / hitagi/editor/usd.cppm).
    body_ids_flat: list[int] = []
    body_props_flat: list[float] = []
    body_binds: list[list[list[float]]] = []
    body_offsets: list[list[list[float]]] = []
    used_dyn_joints: set[int] = set()
    for rb in pmx["rigid_bodies"]:
        old_b = rb["bone"]
        new_b = -1 if old_b < 0 or old_b >= len(bones) else remap[old_b]
        mode = rb["mode"]
        if mode != 0 and new_b >= 0:
            if new_b in used_dyn_joints:
                mode = 0  # Avoid multiple dynamic bodies driving the same joint
            else:
                used_dyn_joints.add(new_b)
        grp = max(0, min(15, rb["group"]))
        mask = max(0, min(65535, rb["mask"]))
        ldamp = max(0.0, min(1.0, rb["ldamp"]))
        adamp = max(0.0, min(1.0, rb["adamp"]))
        fric = max(0.0, rb["fric"])
        rest = max(0.0, rb["rest"])
        sx = max(1e-3, rb["size"][0])
        sy = max(1e-3, rb["size"][1]) if rb["shape"] != 0 else rb["size"][1]
        sz = max(1e-3, rb["size"][2]) if rb["shape"] == 1 else rb["size"][2]
        body_ids_flat.extend([new_b, mode, rb["shape"], 1 << grp, mask])
        body_props_flat.extend([sx, sy, sz, max(0.0, rb["mass"]), ldamp, adamp, fric, rest])
        bind_m = euler_yxz_to_mat4_row_vec(rb["pos"], rb["rot"])
        if old_b >= 0 and old_b < len(bones):
            bp = bones[old_b]["pos"]
            rel_pos = (rb["pos"][0] - bp[0], rb["pos"][1] - bp[1], rb["pos"][2] - bp[2])
            off_m = euler_yxz_to_mat4_row_vec(rel_pos, rb["rot"])
        else:
            off_m = bind_m
        body_binds.append(bind_m)
        body_offsets.append(off_m)

    joint_ids_flat: list[int] = []
    joint_frames: list[list[list[float]]] = []
    joint_limits_flat: list[float] = []
    rb_count = len(pmx["rigid_bodies"])
    for j in pmx["joints"]:
        if j["a"] < 0 or j["b"] < 0 or j["a"] >= rb_count or j["b"] >= rb_count or j["a"] == j["b"]:
            continue
        lmin = list(j["lmin"])
        lmax = list(j["lmax"])
        amin = list(j["amin"])
        amax = list(j["amax"])
        # RigWorld rejects exact nonzero locked limits (lo == hi != 0); widen by 1e-4 to preserve the authored angle via SetLimitedAxis.
        for k in range(3):
            if lmin[k] == lmax[k] and lmin[k] != 0.0:
                lmin[k] -= 1e-4
                lmax[k] += 1e-4
            if amin[k] == amax[k] and amin[k] != 0.0:
                amin[k] -= 1e-4
                amax[k] += 1e-4
        joint_ids_flat.extend([j["a"], j["b"]])
        joint_frames.append(euler_yxz_to_mat4_row_vec(j["pos"], j["rot"]))
        joint_limits_flat.extend([*lmin, *lmax, *amin, *amax, *j["lspr"], *j["aspr"]])

    out_dir.mkdir(parents=True, exist_ok=True)
    tex_out = out_dir / "tex"
    if tex_out.exists():
        shutil.rmtree(tex_out)
    tex_out.mkdir(parents=True, exist_ok=True)

    # Copy or convert every texture referenced by visible materials to pure-ASCII PNG filenames so OpenUSD / PngDecoder never choke on Japanese paths.
    converted_tex: dict[str, str] = {}
    visible_materials = [
        m for m in pmx["materials"]
        if m["index_count"] >= 3 and m["diffuse"][3] > 0.001 and "_outline_mesh" not in m["name"]
    ]
    for mat in visible_materials:
        rel = mat["texture"]
        if not rel or rel in converted_tex:
            continue
        src_tex = source_dir / rel
        if not src_tex.is_file():
            # Case-insensitive fallback lookup inside source_dir (plus Shift-JIS 5C mangled prefix fallback like 表情.png -> \情.png).
            rel_lower = rel.replace("\\", "/").lower()
            found = next((p for p in source_dir.rglob("*") if p.is_file() and str(p.relative_to(source_dir)).replace("\\", "/").lower() == rel_lower), None)
            if found is None and len(Path(rel).stem) >= 2:
                tail = Path(rel).name[1:].lower()
                cands = [p for p in source_dir.rglob("*") if p.is_file() and p.name.lower().endswith(tail)]
                if len(cands) == 1:
                    found = cands[0]
            if found is None:
                print(f"WARN: Missing texture {rel}, using diffuse color fallback", file=sys.stderr)
                converted_tex[rel] = ""
                continue
            src_tex = found
        dst_name = f"t{len(converted_tex):02d}.png"
        dst_tex = tex_out / dst_name
        if src_tex.suffix.lower() == ".png":
            shutil.copy2(src_tex, dst_tex)
        else:
            subprocess.run(
                ["ffmpeg", "-y", "-loglevel", "error", "-i", str(src_tex), str(dst_tex)],
                check=True,
            )
        converted_tex[rel] = f"tex/{dst_name}"
    for mat in visible_materials:
        if mat["texture"]:
            mat["texture"] = converted_tex.get(mat["texture"], "")

    # Auto-detect opaque-classified materials whose sampled UV regions contain transparent pixels (alpha < 128)
    # and tag them with `_cutout` so HitagiEngine enables alpha-cutout (eliminating black decal boxes on cheek/chest).
    transparent_tags = ("hairshadow", "cheek", "blush", "tear", "lens", "eye_hi", "eyehighlight", "decal", "mark01", "hair01", "hair_trans", "_trans", "face01", "face_detail")
    rgba_cache: dict[str, tuple[int, int, bytes] | None] = {}
    for mat in visible_materials:
        tex_rel = mat["texture"]
        if not tex_rel or any(t in mat["name"].lower() for t in transparent_tags):
            continue
        if tex_rel not in rgba_cache:
            tp = out_dir / tex_rel
            try:
                info = subprocess.check_output(
                    ["ffprobe", "-v", "error", "-select_streams", "v:0", "-show_entries", "stream=width,height,pix_fmt", "-of", "csv=p=0", str(tp)],
                    text=True,
                ).strip().split(",")
                if len(info) == 3 and "a" in info[2]:
                    w, h = int(info[0]), int(info[1])
                    raw = subprocess.check_output(["ffmpeg", "-v", "error", "-i", str(tp), "-f", "rawvideo", "-pix_fmt", "rgba", "-"])
                    rgba_cache[tex_rel] = (w, h, raw)
                else:
                    rgba_cache[tex_rel] = None
            except Exception:
                rgba_cache[tex_rel] = None
        tex_data = rgba_cache[tex_rel]
        if tex_data is None:
            continue
        w, h, raw = tex_data
        raw_idx = pmx["indices"][mat["index_start"] : mat["index_start"] + mat["index_count"]]
        has_alpha_hole = False
        for vi in set(raw_idx):
            u, v = pmx["uvs"][vi]
            px = int((u % 1.0) * (w - 1))
            py = int(((1.0 - v) % 1.0) * (h - 1))
            if raw[(py * w + px) * 4 + 3] < 128:
                has_alpha_hole = True
                break
        if has_alpha_hole:
            mat["name"] += "_cutout"

    lines: list[str] = []
    lines.append(
        f'#usda 1.0\n(\n    defaultPrim = "Miku"\n    startTimeCode = 0\n    endTimeCode = {frame_count}\n'
        f'    timeCodesPerSecond = {fps}\n    framesPerSecond = {fps}\n    upAxis = "Y"\n    metersPerUnit = 1\n)\n'
    )
    lines.append(
        'def SkelRoot "Miku" (prepend apiSchemas = ["SkelBindingAPI"]) {\n'
        '    rel skel:skeleton = </Miku/Skeleton>\n'
        '    rel skel:animationSource = </Miku/IdleBreath>\n'
        '    double3 xformOp:scale = (0.1, 0.1, 0.1)\n'
        '    uniform token[] xformOpOrder = ["xformOp:scale"]\n'
    )

    # Skeleton + Jolt rig metadata
    joints_literal = "[" + ",".join(json.dumps(p) for p in joint_paths) + "]"
    lines.append('    def Skeleton "Skeleton" {\n')
    lines.append(f'        custom int[] hitagi:rig:bodies = [{",".join(str(x) for x in body_ids_flat)}]\n')
    lines.append(f'        custom float[] hitagi:rig:properties = [{",".join(fmt_num(x) for x in body_props_flat)}]\n')
    lines.append(f'        custom matrix4d[] hitagi:rig:bind = [{",".join(fmt_mat4(m) for m in body_binds)}]\n')
    lines.append(f'        custom matrix4d[] hitagi:rig:offsets = [{",".join(fmt_mat4(m) for m in body_offsets)}]\n')
    lines.append(f'        custom int[] hitagi:rig:joints = [{",".join(str(x) for x in joint_ids_flat)}]\n')
    lines.append(f'        custom matrix4d[] hitagi:rig:frames = [{",".join(fmt_mat4(m) for m in joint_frames)}]\n')
    lines.append(f'        custom float[] hitagi:rig:limits = [{",".join(fmt_num(x) for x in joint_limits_flat)}]\n')
    lines.append(f"        uniform token[] joints = {joints_literal}\n")
    lines.append(f'        uniform matrix4d[] restTransforms = [{",".join(fmt_mat4(m) for m in rest_mats)}]\n')
    lines.append(f'        uniform matrix4d[] bindTransforms = [{",".join(fmt_mat4(m) for m in bind_mats)}]\n')
    lines.append("    }\n")

    # IdleBreath SkelAnimation
    lines.append('    def SkelAnimation "IdleBreath" {\n')
    lines.append(f"        uniform token[] joints = {joints_literal}\n")
    lines.append(f'        half3[] scales = [{",".join("(1,1,1)" for _ in sorted_bones)}]\n')
    lines.append(f'        float3[] translations = [{",".join(fmt_vec3(t) for t in rest_trans)}]\n')
    lines.append("        quatf[] rotations.timeSamples = {\n")
    for f, rots in enumerate(anim_rot_samples):
        q_str = ",".join(f"({fmt_num(q[0])},{fmt_num(q[1])},{fmt_num(q[2])},{fmt_num(q[3])})" for q in rots)
        lines.append(f"            {f}: [{q_str}],\n")
    lines.append("        }\n    }\n")

    # Materials
    lines.append('    def Scope "Materials" {\n')
    for mat in visible_materials:
        name = mat["name"]
        tex = mat["texture"]
        diff = mat["diffuse"]
        lines.append(f'        def Material "{name}" {{\n')
        lines.append(f'            token outputs:surface.connect = </Miku/Materials/{name}/Surface.outputs:surface>\n')
        lines.append('            def Shader "Surface" {\n')
        lines.append('                uniform token info:id = "UsdPreviewSurface"\n')
        lines.append("                float inputs:metallic = 0\n")
        lines.append("                float inputs:roughness = 0.8\n")
        lines.append(f"                float inputs:opacity = {fmt_num(diff[3])}\n")
        lines.append("                float inputs:opacityThreshold = 0.5\n")
        if tex:
            lines.append(f'                color3f inputs:diffuseColor.connect = </Miku/Materials/{name}/Texture.outputs:rgb>\n')
            lines.append(f'                float inputs:opacity.connect = </Miku/Materials/{name}/Texture.outputs:a>\n')
        else:
            lines.append(f"                color3f inputs:diffuseColor = {fmt_vec3((diff[0], diff[1], diff[2]))}\n")
        lines.append("                token outputs:surface\n            }\n")
        if tex:
            lines.append('            def Shader "Texture" {\n')
            lines.append('                uniform token info:id = "UsdUVTexture"\n')
            lines.append(f"                asset inputs:file = @{tex}@\n")
            lines.append('                token inputs:sourceColorSpace = "sRGB"\n')
            lines.append(f'                float2 inputs:st.connect = </Miku/Materials/{name}/UV.outputs:result>\n')
            lines.append("                float3 outputs:rgb\n                float outputs:a\n            }\n")
            lines.append('            def Shader "UV" {\n')
            lines.append('                uniform token info:id = "UsdPrimvarReader_float2"\n')
            lines.append('                token inputs:varname = "st"\n')
            lines.append("                float2 outputs:result\n            }\n")
        lines.append("        }\n")
    lines.append("    }\n")

    # Meshes per material + BlendShapes
    part_summary = []
    for mat in visible_materials:
        mi = mat["index"]
        part_name = f"Part{mi:02d}_{mat['name'].split('_', 1)[1]}"
        raw_idx = pmx["indices"][mat["index_start"] : mat["index_start"] + mat["index_count"]]
        # Flip triangle winding (i0, i1, i2) -> (i0, i2, i1) after Z reflection.
        flipped_idx: list[int] = []
        for t in range(0, len(raw_idx), 3):
            flipped_idx.extend((raw_idx[t], raw_idx[t + 2], raw_idx[t + 1]))

        # Single-sided inverted-hull eye domes (e.g. Tsumi Home 黒目/瞳1) rely on back-face culling so the
        # outer -Z-facing shell does not occlude the inner +Z-facing iris under CullMode::None Toon shading.
        if not mat.get("double_sided", True) and any(k in mat["jp"] for k in ("黒目", "瞳")):
            front_only: list[int] = []
            back_count = 0
            for t in range(0, len(flipped_idx), 3):
                a, b, c = flipped_idx[t], flipped_idx[t + 1], flipped_idx[t + 2]
                pa, pb, pc = pmx["positions"][a], pmx["positions"][b], pmx["positions"][c]
                nz = (pb[0] - pa[0]) * (pc[1] - pa[1]) - (pb[1] - pa[1]) * (pc[0] - pa[0])
                if nz >= -1e-7:
                    front_only.extend((a, b, c))
                else:
                    back_count += 1
            if front_only and back_count > 0:
                flipped_idx = front_only

        unique_verts = sorted(set(flipped_idx))
        local_of = {gv: lv for lv, gv in enumerate(unique_verts)}
        local_indices = [local_of[gv] for gv in flipped_idx]
        local_tris = [(local_indices[t], local_indices[t + 1], local_indices[t + 2]) for t in range(0, len(local_indices), 3)]

        pts = [pmx["positions"][gv] for gv in unique_verts]
        nrms = [pmx["normals"][gv] for gv in unique_verts]
        uvs_local = [pmx["uvs"][gv] for gv in unique_verts]
        base_smooth_nrms = compute_vertex_normals(pts, local_tris)

        j_idx_flat = [remap[b] for gv in unique_verts for b in pmx["skin_indices"][gv]]
        j_wgt_flat = [w for gv in unique_verts for w in pmx["skin_weights"][gv]]

        # Collect BlendShapes that actually affect this part.
        part_bs: list[tuple[str, list[int], list[tuple[float, float, float]], list[tuple[float, float, float]]]] = []
        for canonical, deltas in expanded_morphs.items():
            p_indices = []
            p_offsets = []
            for lv, gv in enumerate(unique_verts):
                d = deltas.get(gv)
                if d is not None:
                    p_indices.append(lv)
                    p_offsets.append(d)
            if not p_indices:
                continue
            # Compute normal deltas from deformed triangle mesh.
            deformed_pts = list(pts)
            for lv, d in zip(p_indices, p_offsets):
                p0 = pts[lv]
                deformed_pts[lv] = (p0[0] + d[0], p0[1] + d[1], p0[2] + d[2])
            deformed_nrms = compute_vertex_normals(deformed_pts, local_tris)
            n_offsets = []
            for lv in p_indices:
                n0 = base_smooth_nrms[lv]
                n1 = deformed_nrms[lv]
                n_offsets.append((n1[0] - n0[0], n1[1] - n0[1], n1[2] - n0[2]))
            part_bs.append((canonical, p_indices, p_offsets, n_offsets))
            manifest_by_name[canonical]["affected_parts"].append({"part": part_name, "vertices": len(p_indices)})

        lines.append(f'    def Mesh "{part_name}" (prepend apiSchemas = ["SkelBindingAPI", "MaterialBindingAPI"]) {{\n')
        lines.append('        uniform token subdivisionScheme = "none"\n')
        lines.append("        bool doubleSided = true\n")
        lines.append(f'        point3f[] points = [{",".join(fmt_vec3(p) for p in pts)}]\n')
        lines.append(f'        normal3f[] normals = [{",".join(fmt_vec3(n) for n in nrms)}] (interpolation = "vertex")\n')
        lines.append(f'        texCoord2f[] primvars:st = [{",".join(fmt_vec2(uv) for uv in uvs_local)}] (interpolation = "vertex")\n')
        lines.append(f'        int[] faceVertexCounts = [{",".join("3" for _ in range(len(local_indices) // 3))}]\n')
        lines.append(f'        int[] faceVertexIndices = [{",".join(str(i) for i in local_indices)}]\n')
        lines.append(f'        int[] primvars:skel:jointIndices = [{",".join(str(i) for i in j_idx_flat)}] (interpolation = "vertex"; elementSize = 4)\n')
        lines.append(f'        float[] primvars:skel:jointWeights = [{",".join(fmt_num(w) for w in j_wgt_flat)}] (interpolation = "vertex"; elementSize = 4)\n')
        lines.append("        matrix4d primvars:skel:geomBindTransform = ((1,0,0,0),(0,1,0,0),(0,0,1,0),(0,0,0,1))\n")
        lines.append(f'        rel material:binding = </Miku/Materials/{mat["name"]}>\n')
        if part_bs:
            bs_tokens = ",".join(json.dumps(name) for name, _, _, _ in part_bs)
            bs_rels = ",".join(f"</Miku/{part_name}/{name}>" for name, _, _, _ in part_bs)
            lines.append(f"        uniform token[] skel:blendShapes = [{bs_tokens}]\n")
            lines.append(f"        rel skel:blendShapeTargets = [{bs_rels}]\n")
            for name, p_indices, p_offsets, n_offsets in part_bs:
                lines.append(f'        def BlendShape "{name}" {{\n')
                lines.append(f'            uniform int[] pointIndices = [{",".join(str(i) for i in p_indices)}]\n')
                lines.append(f'            uniform vector3f[] offsets = [{",".join(fmt_vec3(d) for d in p_offsets)}]\n')
                lines.append(f'            uniform vector3f[] normalOffsets = [{",".join(fmt_vec3(d) for d in n_offsets)}]\n')
                lines.append("        }\n")
        lines.append("    }\n")
        part_summary.append({"part": part_name, "vertices": len(unique_verts), "triangles": len(local_tris), "blend_shapes": len(part_bs)})

    lines.append("}\n")
    usda_path = out_dir / "miku_expression.usda"
    usda_path.write_text("".join(lines), encoding="utf-8")

    manifest = {
        "source_pmx": str(pmx_path),
        "output_usda": str(usda_path),
        "joints": len(sorted_bones),
        "rigid_bodies": len(pmx["rigid_bodies"]),
        "constraints": len(pmx["joints"]),
        "parts": part_summary,
        "curated_morphs": manifest_morphs,
    }
    manifest_path = out_dir / "morph-export-manifest.json"
    manifest_path.write_text(json.dumps(manifest, indent=2, ensure_ascii=False), encoding="utf-8")

    print(f"Exported {usda_path} ({usda_path.stat().st_size / (1024*1024):.2f} MB)")
    print(f"  Joints: {len(sorted_bones)}, RigidBodies: {len(pmx['rigid_bodies'])}, Constraints: {len(pmx['joints'])}")
    print(f"  Curated morphs exported: {len(manifest_morphs)}")
    for m in manifest_morphs:
        parts_str = ", ".join(f"{p['part']}({p['vertices']})" for p in m["affected_parts"])
        print(f"    {m['name']:18s} <- {m['pmx_name']:6s} max={m['max_displacement_pmx']:.3f} baked_bone={m['baked_bone_vertices']:3d} -> {parts_str}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
