"""Export recovered official Tsukuyomi VRChat Yachiyo assets into a clean
HitagiEngine-native binary pack + PNG textures.

Usage:
    F:/data-analysis/sharedassets/venv/Scripts/python.exe export_yachiyo_assets.py \
        --src F:/data-analysis/sharedassets/tsukuyomi \
        --dst F:/data-analysis/sharedassets/tsukuyomi/hitagi_yachiyo
"""

from __future__ import annotations

import argparse
import json
import math
import struct
import zlib
from pathlib import Path

import numpy as np
import UnityPy


# ---------------------------------------------------------------------------
# Coordinate conversion: Unity LH Y-up -> HitagiEngine RH Y-up via X -> -X
# ---------------------------------------------------------------------------
# Reflection S = diag(-1, 1, 1, 1):
#   pos'  = (-x, y, z)
#   nrm'  = (-nx, ny, nz)
#   tan'  = (-tx, ty, tz)
#   quat' = (qx, -qy, -qz, qw)
#   mat'  = S * mat * S   (row-major column-vector convention, same as HitagiEngine)
#   uv'   = (u, 1.0 - v)  (PNG top-left origin)
#   tri   = (i0, i1, i2)  (checked against vertex normal; reversed if needed)
# ---------------------------------------------------------------------------

def conv_vec3(v):
    return (-float(v[0]), float(v[1]), float(v[2]))


def conv_quat_xyzw(q):
    x, y, z, w = float(q[0]), -float(q[1]), -float(q[2]), float(q[3])
    n = math.sqrt(x * x + y * y + z * z + w * w)
    if n < 1e-8:
        return (0.0, 0.0, 0.0, 1.0)
    return (x / n, y / n, z / n, w / n)


def quat_to_mat4(q):
    x, y, z, w = q
    xx, yy, zz = x * x, y * y, z * z
    xy, xz, xw = x * y, x * z, x * w
    yz, yw, zw = y * z, y * w, z * w
    return np.array([
        [1 - 2 * (yy + zz), 2 * (xy - zw),     2 * (xz + yw),     0.0],
        [2 * (xy + zw),     1 - 2 * (xx + zz), 2 * (yz - xw),     0.0],
        [2 * (xz - yw),     2 * (yz + xw),     1 - 2 * (xx + yy), 0.0],
        [0.0,               0.0,               0.0,               1.0],
    ], dtype=np.float64)


def trs_mat4(pos, rot, scl):
    m = quat_to_mat4(rot)
    m[:, 0] *= scl[0]
    m[:, 1] *= scl[1]
    m[:, 2] *= scl[2]
    m[0, 3] = pos[0]
    m[1, 3] = pos[1]
    m[2, 3] = pos[2]
    return m


def unity_mat4_to_hitagi(m):
    # Unity Matrix4x4 fields e00..e33 are row-major algebraic entries (e03 = tx, e13 = ty, e23 = tz)
    arr = np.array([
        [m.e00, m.e01, m.e02, m.e03],
        [m.e10, m.e11, m.e12, m.e13],
        [m.e20, m.e21, m.e22, m.e23],
        [m.e30, m.e31, m.e32, m.e33],
    ], dtype=np.float64)
    S = np.diag([-1.0, 1.0, 1.0, 1.0])
    return (S @ arr @ S).astype(np.float32)


def align16(n: int) -> int:
    return (n + 15) & ~15


def fmt_size(fmt: int) -> int:
    # Unity VertexAttributeFormat:
    # 0=Float32(4), 1=Float16(2), 2=UNorm8(1), 3=SNorm8(1), 4=UNorm16(2), 5=SNorm16(2),
    # 6=UInt8(1), 7=SInt8(1), 8=UInt16(2), 9=SInt16(2), 10=UInt32(4), 11=SInt32(4)
    return {0: 4, 1: 2, 2: 1, 3: 1, 4: 2, 5: 2, 6: 1, 7: 1, 8: 2, 9: 2, 10: 4, 11: 4}[fmt]


def extract_mesh_buffers(mesh_obj):
    m = mesh_obj.read()
    vcount = m.m_VertexData.m_VertexCount
    raw = bytes(m.m_VertexData.m_DataSize)
    channels = list(m.m_VertexData.m_Channels)

    # Compute per-stream stride and offset
    stream_strides = {}
    for ch in channels:
        if ch.dimension > 0:
            end = ch.offset + ch.dimension * fmt_size(ch.format)
            stream_strides[ch.stream] = max(stream_strides.get(ch.stream, 0), end)
    stream_offsets = {}
    cur = 0
    for s in sorted(stream_strides.keys()):
        stream_offsets[s] = cur
        cur = align16(cur + stream_strides[s] * vcount)
    assert cur == len(raw) or abs(cur - len(raw)) < 16, f"VertexData size mismatch: {cur} vs {len(raw)}"

    def read_channel(ch_idx: int, dtype_np):
        ch = channels[ch_idx]
        if ch.dimension == 0:
            return None
        stride = stream_strides[ch.stream]
        base = stream_offsets[ch.stream]
        stream_bytes = np.frombuffer(raw, dtype=np.uint8, count=stride * vcount, offset=base)
        stream_bytes = stream_bytes.reshape(vcount, stride)
        byte_len = ch.dimension * fmt_size(ch.format)
        slice_bytes = np.ascontiguousarray(stream_bytes[:, ch.offset:ch.offset + byte_len])
        return slice_bytes.view(dtype_np).reshape(vcount, ch.dimension)

    pos_u = read_channel(0, np.float32)
    nrm_u = read_channel(1, np.float32)
    tan_u = read_channel(2, np.float32)
    uv0_u = read_channel(4, np.float32)
    bw_u = read_channel(12, np.float32)
    bi_u = read_channel(13, np.uint32)

    # Convert to HitagiEngine RH
    pos = pos_u.copy()
    pos[:, 0] = -pos[:, 0]

    nrm = nrm_u.copy() if nrm_u is not None else np.zeros((vcount, 3), dtype=np.float32)
    nrm[:, 0] = -nrm[:, 0]
    nlen = np.linalg.norm(nrm, axis=1, keepdims=True)
    nrm = np.where(nlen > 1e-8, nrm / np.maximum(nlen, 1e-8), np.array([0.0, 1.0, 0.0], dtype=np.float32))

    tan = np.zeros((vcount, 3), dtype=np.float32)
    if tan_u is not None:
        tan[:, 0] = -tan_u[:, 0]
        tan[:, 1] = tan_u[:, 1]
        tan[:, 2] = tan_u[:, 2]

    uv0 = np.zeros((vcount, 2), dtype=np.float32)
    if uv0_u is not None:
        # HitagiEngine's PngDecoder flips PNG rows bottom-to-top (V=0 at bottom, matching Unity's UV origin).
        uv0[:, 0] = uv0_u[:, 0]
        uv0[:, 1] = uv0_u[:, 1]

    # Bone weights & indices (always 4 slots)
    weights = np.zeros((vcount, 4), dtype=np.float32)
    indices = np.zeros((vcount, 4), dtype=np.uint32)
    if bi_u is not None:
        dim = bi_u.shape[1]
        indices[:, :dim] = bi_u
        if bw_u is not None:
            wdim = bw_u.shape[1]
            weights[:, :wdim] = bw_u
        else:
            # 1-bone rigid skinning (e.g. face/eyeline/eyebrow)
            weights[:, 0] = 1.0
    else:
        weights[:, 0] = 1.0

    # Normalize weights
    wsum = weights.sum(axis=1, keepdims=True)
    weights = np.where(wsum > 1e-6, weights / np.maximum(wsum, 1e-6), np.array([1.0, 0.0, 0.0, 0.0], dtype=np.float32))

    # Index buffer
    ib_raw = bytes(m.m_IndexBuffer)
    if m.m_IndexFormat == 0:
        idx_arr = np.frombuffer(ib_raw, dtype=np.uint16).astype(np.uint32)
    else:
        idx_arr = np.frombuffer(ib_raw, dtype=np.uint32).copy()

    submeshes = []
    idx_elem_size = 2 if m.m_IndexFormat == 0 else 4
    for sm in m.m_SubMeshes:
        submeshes.append((sm.firstByte // idx_elem_size, sm.indexCount))

    # Check triangle winding against vertex normals
    tris = idx_arr.reshape(-1, 3)
    sample_n = min(len(tris), 1000)
    p0 = pos[tris[:sample_n, 0]]
    p1 = pos[tris[:sample_n, 1]]
    p2 = pos[tris[:sample_n, 2]]
    cr = np.cross(p1 - p0, p2 - p0)
    dots = np.einsum("ij,ij->i", cr, nrm[tris[:sample_n, 0]])
    pos_ratio = float(np.mean(dots > 0))
    if pos_ratio < 0.5:
        # Reverse triangle winding (swap i1 and i2)
        tris = tris[:, [0, 2, 1]].copy()
        idx_arr = tris.reshape(-1)
        cr = np.cross(pos[tris[:sample_n, 1]] - p0, pos[tris[:sample_n, 2]] - p0)
        dots = np.einsum("ij,ij->i", cr, nrm[tris[:sample_n, 0]])
        pos_ratio = float(np.mean(dots > 0))

    # Inverse bind matrices
    ibms = [unity_mat4_to_hitagi(bm) for bm in m.m_BindPose]

    # BlendShapes
    blendshapes = []
    if hasattr(m, "m_Shapes") and m.m_Shapes and m.m_Shapes.channels:
        all_verts = m.m_Shapes.vertices
        all_shapes = m.m_Shapes.shapes
        for ch in m.m_Shapes.channels:
            sh = all_shapes[ch.frameIndex]
            vi = []
            dp = []
            dn = []
            for k in range(sh.firstVertex, sh.firstVertex + sh.vertexCount):
                bv = all_verts[k]
                vi.append(int(bv.index))
                dp.append(conv_vec3((bv.vertex.x, bv.vertex.y, bv.vertex.z)))
                dn.append(conv_vec3((bv.normal.x, bv.normal.y, bv.normal.z)))
            blendshapes.append((ch.name, vi, dp, dn))

    return {
        "vcount": vcount,
        "pos": pos.astype(np.float32),
        "nrm": nrm.astype(np.float32),
        "tan": tan.astype(np.float32),
        "uv0": uv0.astype(np.float32),
        "indices_bone": indices.astype(np.uint32),
        "weights_bone": weights.astype(np.float32),
        "indices": idx_arr.astype(np.uint32),
        "submeshes": submeshes,
        "ibms": ibms,
        "blendshapes": blendshapes,
        "winding_pos_ratio": pos_ratio,
    }


# ---------------------------------------------------------------------------
# Unity StreamedClip + DenseClip + ConstantClip evaluator
# ---------------------------------------------------------------------------

def u32_to_f32(u: int) -> float:
    return struct.unpack("<f", struct.pack("<I", u & 0xFFFFFFFF))[0]


def parse_streamed_clip(sc):
    """Returns list of frames: (time, list of (curve_idx, c0, c1, c2, c3))."""
    data = sc.data
    n = len(data)
    frames = []
    pos = 0
    while pos + 2 <= n:
        t = u32_to_f32(data[pos])
        kcount = int(data[pos + 1])
        pos += 2
        keys = []
        for _ in range(kcount):
            if pos + 5 > n:
                break
            cidx = int(data[pos])
            c0 = u32_to_f32(data[pos + 1])
            c1 = u32_to_f32(data[pos + 2])
            c2 = u32_to_f32(data[pos + 3])
            c3 = u32_to_f32(data[pos + 4])
            pos += 5
            keys.append((cidx, c0, c1, c2, c3))
        frames.append((t, keys))
    return frames


def sample_clip_all_curves(clip_obj, sample_fps: float = 60.0):
    """Evaluate all scalar curves of an AnimationClip at uniform time steps."""
    c = clip_obj.read()
    mc = c.m_MuscleClip
    duration = float(mc.m_StopTime)
    cd = mc.m_Clip.data

    sc = cd.m_StreamedClip
    dc = cd.m_DenseClip
    cc = cd.m_ConstantClip

    n_stream = int(sc.curveCount)
    n_dense = int(dc.m_CurveCount)
    n_const = len(cc.data)
    total_curves = n_stream + n_dense + n_const

    # Determine sample timestamps
    if duration <= 1e-6:
        times = [0.0]
    else:
        n_frames = max(2, int(round(duration * sample_fps)) + 1)
        times = [min(duration, i * duration / (n_frames - 1)) for i in range(n_frames)]

    # Pre-parse streamed clip
    s_frames = parse_streamed_clip(sc) if n_stream > 0 else []

    # Build per-curve keyframe list for streamed clip: curve_idx -> [(t, c0, c1, c2, c3)]
    per_curve = [[] for _ in range(n_stream)]
    for t, keys in s_frames:
        for cidx, c0, c1, c2, c3 in keys:
            if cidx < n_stream:
                per_curve[cidx].append((t, c0, c1, c2, c3))

    values = np.zeros((len(times), total_curves), dtype=np.float32)

    # Evaluate streamed curves
    for ci in range(n_stream):
        klist = per_curve[ci]
        if not klist:
            continue
        ki = 0
        nk = len(klist)
        for ti, t in enumerate(times):
            while ki + 1 < nk and klist[ki + 1][0] <= t:
                ki += 1
            kt, c0, c1, c2, c3 = klist[ki]
            if kt < -1e30:
                values[ti, ci] = c3
            else:
                dt = t - kt
                values[ti, ci] = ((c0 * dt + c1) * dt + c2) * dt + c3

    # Evaluate dense curves
    if n_dense > 0 and dc.m_FrameCount > 0:
        d_begin = float(dc.m_BeginTime)
        d_rate = float(dc.m_SampleRate) if dc.m_SampleRate > 0 else 60.0
        d_arr = np.array(dc.m_SampleArray, dtype=np.float32).reshape(dc.m_FrameCount, n_dense)
        for ti, t in enumerate(times):
            fpos = (t - d_begin) * d_rate
            f0 = max(0, min(dc.m_FrameCount - 1, int(math.floor(fpos))))
            f1 = min(dc.m_FrameCount - 1, f0 + 1)
            alpha = max(0.0, min(1.0, fpos - f0))
            values[ti, n_stream:n_stream + n_dense] = d_arr[f0] * (1.0 - alpha) + d_arr[f1] * alpha

    # Evaluate constant curves
    if n_const > 0:
        values[:, n_stream + n_dense:] = np.array(cc.data, dtype=np.float32)[None, :]

    return c.m_Name, duration, times, values, list(c.m_ClipBindingConstant.genericBindings)


def mat3_to_quat_xyzw(R: np.ndarray) -> tuple[float, float, float, float]:
    tr = float(R[0, 0] + R[1, 1] + R[2, 2])
    if tr > 0.0:
        s = math.sqrt(tr + 1.0) * 2.0
        w = 0.25 * s
        x = (R[2, 1] - R[1, 2]) / s
        y = (R[0, 2] - R[2, 0]) / s
        z = (R[1, 0] - R[0, 1]) / s
    elif R[0, 0] > R[1, 1] and R[0, 0] > R[2, 2]:
        s = math.sqrt(1.0 + R[0, 0] - R[1, 1] - R[2, 2]) * 2.0
        w = (R[2, 1] - R[1, 2]) / s
        x = 0.25 * s
        y = (R[0, 1] + R[1, 0]) / s
        z = (R[0, 2] + R[2, 0]) / s
    elif R[1, 1] > R[2, 2]:
        s = math.sqrt(1.0 + R[1, 1] - R[0, 0] - R[2, 2]) * 2.0
        w = (R[0, 2] - R[2, 0]) / s
        x = (R[0, 1] + R[1, 0]) / s
        y = 0.25 * s
        z = (R[1, 2] + R[2, 1]) / s
    else:
        s = math.sqrt(1.0 + R[2, 2] - R[0, 0] - R[1, 1]) * 2.0
        w = (R[1, 0] - R[0, 1]) / s
        x = (R[0, 2] + R[2, 0]) / s
        y = (R[1, 2] + R[2, 1]) / s
        z = 0.25 * s
    n = math.sqrt(x * x + y * y + z * z + w * w)
    if n < 1e-8:
        return (0.0, 0.0, 0.0, 1.0)
    return (float(x / n), float(y / n), float(z / n), float(w / n))


def unity_euler_to_quat_rh(ex_deg: float, ey_deg: float, ez_deg: float) -> tuple[float, float, float, float]:
    """Convert Unity LH Z-X-Y Euler degrees to Hitagi RH quaternion (x,y,z,w)."""
    rx, ry, rz = math.radians(ex_deg), math.radians(ey_deg), math.radians(ez_deg)
    cx, sx = math.cos(rx), math.sin(rx)
    cy, sy = math.cos(ry), math.sin(ry)
    cz, sz = math.cos(rz), math.sin(rz)
    Rx = np.array([[1.0, 0.0, 0.0], [0.0, cx, -sx], [0.0, sx, cx]], dtype=np.float64)
    Ry = np.array([[cy, 0.0, sy], [0.0, 1.0, 0.0], [-sy, 0.0, cy]], dtype=np.float64)
    Rz = np.array([[cz, -sz, 0.0], [sz, cz, 0.0], [0.0, 0.0, 1.0]], dtype=np.float64)
    S = np.diag([-1.0, 1.0, 1.0])
    R_rh = S @ (Ry @ Rx @ Rz) @ S
    return mat3_to_quat_xyzw(R_rh)


def write_str(buf: bytearray, s: str):
    b = s.encode("utf-8")
    buf.extend(struct.pack("<I", len(b)))
    buf.extend(b)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--src", type=Path, default=Path(r"F:\data-analysis\sharedassets\tsukuyomi"))
    parser.add_argument("--dst", type=Path, default=Path(r"F:\data-analysis\sharedassets\tsukuyomi\hitagi_yachiyo"))
    args = parser.parse_args()

    rec = args.src / "recovered"
    sa_dir = args.src / "shader_analysis"
    dst = args.dst
    tex_dir = dst / "textures"
    tex_dir.mkdir(parents=True, exist_ok=True)

    print("Loading Unity assets...")
    env = UnityPy.load(str(rec / "BuildPlayer-Main.sharedAssets"), str(rec / "BuildPlayer-Main"))
    sa = {}
    main_objs = {}
    for obj in env.objects:
        if obj.assets_file.name == "BuildPlayer-Main.sharedAssets":
            sa[obj.path_id] = obj
        else:
            main_objs[obj.path_id] = obj

    # 1. Build Transform map for BuildPlayer-Main
    transforms = {}
    go_to_tf = {}
    for pid, obj in main_objs.items():
        if obj.type.name == "Transform":
            t = obj.read()
            go = t.m_GameObject.read()
            transforms[pid] = {
                "tf_pid": pid,
                "go_pid": t.m_GameObject.path_id,
                "name": go.m_Name,
                "parent": t.m_Father.path_id,
                "children": [c.path_id for c in t.m_Children],
                "pos": conv_vec3((t.m_LocalPosition.x, t.m_LocalPosition.y, t.m_LocalPosition.z)),
                "rot": conv_quat_xyzw((t.m_LocalRotation.x, t.m_LocalRotation.y, t.m_LocalRotation.z, t.m_LocalRotation.w)),
                "scale": (float(t.m_LocalScale.x), float(t.m_LocalScale.y), float(t.m_LocalScale.z)),
            }
            go_to_tf[t.m_GameObject.path_id] = pid

    # Pick Reference_Yachiyo instance #1 (go=521, tf=4337, under mdl_ycy tf=4353)
    ref_root_tf = go_to_tf[521]
    mdl_root_tf = transforms[ref_root_tf]["parent"]  # mdl_ycy (tf=4353)
    print(f"Using mdl_ycy tf={mdl_root_tf} with Reference_Yachiyo tf={ref_root_tf}")

    # Walk mdl_ycy subtree (includes mdl_Yachiyo meshes + Reference_Yachiyo bones!)
    nodes = []
    tf_to_node_idx = {}
    crc_to_node_idx = {}

    def walk_nodes(tf_pid: int, parent_idx: int, in_ref: bool, ref_rel_path: str):
        info = transforms[tf_pid]
        idx = len(nodes)
        tf_to_node_idx[tf_pid] = idx
        is_ref_root = (tf_pid == ref_root_tf)
        if is_ref_root:
            in_ref = True
            ref_rel_path = ""
        if in_ref:
            crc_to_node_idx[zlib.crc32(ref_rel_path.encode("utf-8")) & 0xFFFFFFFF] = idx
        # Root node (mdl_ycy) gets identity transform at origin so Yachiyo stands cleanly at (0,0,0)
        if parent_idx == -1:
            pos, rot, scl = (0.0, 0.0, 0.0), (0.0, 0.0, 0.0, 1.0), (1.0, 1.0, 1.0)
        else:
            pos, rot, scl = info["pos"], info["rot"], info["scale"]
        nodes.append({
            "idx": idx,
            "tf_pid": tf_pid,
            "go_pid": info["go_pid"],
            "name": info["name"],
            "path": ref_rel_path if in_ref else info["name"],
            "parent": parent_idx,
            "pos": pos,
            "rot": rot,
            "scale": scl,
        })
        for c_tf in info["children"]:
            cname = transforms[c_tf]["name"]
            # Skip PB_Collider/PB dummy containers if they have no bones/meshes? Keep all under mdl_Yachiyo & Reference_Yachiyo
            if parent_idx == -1 and cname not in ("mdl_Yachiyo", "Reference_Yachiyo"):
                continue
            next_ref_path = (f"{ref_rel_path}/{cname}" if ref_rel_path else cname) if in_ref else ""
            walk_nodes(c_tf, idx, in_ref, next_ref_path)

    walk_nodes(mdl_root_tf, -1, False, "")
    print(f"Exported bone/node hierarchy: {len(nodes)} nodes")

    # Compute rest world matrices for bindpose validation
    world_mats = [None] * len(nodes)
    for n in nodes:
        local = trs_mat4(n["pos"], n["rot"], n["scale"])
        world_mats[n["idx"]] = local if n["parent"] == -1 else (world_mats[n["parent"]] @ local)

    head_node_idx = next((n["idx"] for n in nodes if n["name"] == "Head"), -1)
    hips_node_idx = next((n["idx"] for n in nodes if n["name"] == "Hips"), -1)
    print(f"Key nodes: Hips={hips_node_idx}, Head={head_node_idx}")

    # 2. Collect the 9 SkinnedMeshRenderers belonging to this Reference_Yachiyo instance
    smrs = []
    for pid, obj in main_objs.items():
        if obj.type.name == "SkinnedMeshRenderer":
            d = obj.read()
            go_pid = d.m_GameObject.path_id
            tf_pid = go_to_tf.get(go_pid)
            if tf_pid in tf_to_node_idx:
                smrs.append((pid, tf_to_node_idx[tf_pid], d))
    smrs.sort(key=lambda x: x[1])
    print(f"Found {len(smrs)} SkinnedMeshRenderers under Reference_Yachiyo:")

    exported_meshes = []
    for smr_pid, node_idx, d in smrs:
        mesh_pid = d.m_Mesh.path_id
        mesh_data = extract_mesh_buffers(sa[mesh_pid])
        bone_node_indices = [tf_to_node_idx[b.path_id] for b in d.m_Bones]
        mat_ids = [m.path_id for m in d.m_Materials]

        # Build effective submesh list: Unity renders extra materials on last submesh!
        submeshes_with_mats = []
        raw_subs = mesh_data["submeshes"]
        for mi, mat_pid in enumerate(mat_ids):
            sm_idx = min(mi, len(raw_subs) - 1)
            first_idx, idx_cnt = raw_subs[sm_idx]
            submeshes_with_mats.append((first_idx, idx_cnt, mat_pid))

        # Validate bindpose * joint_world == mesh_world (should be ~identity since mesh_world is identity!)
        mesh_world = world_mats[node_idx]
        max_err = 0.0
        for bi, b_node in enumerate(bone_node_indices):
            prod = world_mats[b_node] @ mesh_data["ibms"][bi].astype(np.float64)
            err = float(np.max(np.abs(prod - mesh_world)))
            if err > max_err:
                max_err = err

        print(f"  {nodes[node_idx]['name']:12s} mesh={mesh_pid} verts={mesh_data['vcount']:5d} "
              f"tris={len(mesh_data['indices'])//3:5d} bones={len(bone_node_indices):3d} "
              f"shapes={len(mesh_data['blendshapes']):2d} mats={mat_ids} "
              f"winding={mesh_data['winding_pos_ratio']:.3f} bind_err={max_err:.5f}")

        exported_meshes.append({
            "name": nodes[node_idx]["name"],
            "node_idx": node_idx,
            "mesh_pid": mesh_pid,
            "data": mesh_data,
            "bones": bone_node_indices,
            "submeshes": submeshes_with_mats,
        })

    # 3. Export official VRCPhysBoneColliders, deduplicated VRCPhysBone trees, and Sleeve Constraints
    raw_colliders = {}
    for pid, obj in main_objs.items():
        if obj.type.name == "MonoBehaviour":
            try:
                tt = obj.read_typetree()
                if "shapeType" in tt and "radius" in tt and "height" in tt:
                    raw_colliders[pid] = tt
            except Exception:
                pass

    collider_pid_to_idx = {}
    colliders_out = []

    def register_collider(cpid: int) -> int:
        if cpid in collider_pid_to_idx:
            return collider_pid_to_idx[cpid]
        tt = raw_colliders.get(cpid)
        if not tt:
            return -1
        rt_pid = tt["rootTransform"]["m_PathID"]
        go_tf = go_to_tf.get(tt["m_GameObject"]["m_PathID"], 0)
        attach_tf = rt_pid if rt_pid in tf_to_node_idx else go_tf
        if attach_tf not in tf_to_node_idx:
            return -1
        idx = len(colliders_out)
        collider_pid_to_idx[cpid] = idx
        p = tt["position"]
        r = tt["rotation"]
        colliders_out.append({
            "node_idx": tf_to_node_idx[attach_tf],
            "shape_type": int(tt["shapeType"]),  # 0=Sphere, 1=Capsule, 2=Plane
            "radius": float(tt["radius"]),
            "height": float(tt["height"]),
            "pos": conv_vec3((p["x"], p["y"], p["z"])),
            "rot": conv_quat_xyzw((r["x"], r["y"], r["z"], r["w"])),
            "inside": 1 if tt.get("insideBounds", 0) else 0,
        })
        return idx

    physbones = []
    for pid, obj in main_objs.items():
        if obj.type.name == "MonoBehaviour":
            try:
                tt = obj.read_typetree()
                if "rootTransform" in tt and "pull" in tt and "spring" in tt:
                    rt_pid = tt["rootTransform"]["m_PathID"]
                    if rt_pid in tf_to_node_idx:
                        root_idx = tf_to_node_idx[rt_pid]
                        ignore_pids = {x["m_PathID"] for x in tt.get("ignoreTransforms", [])}
                        # Collect unique bone->child edges in strict top-down BFS/DFS order (no duplicate bone solves!)
                        edges = []
                        visited_bones = set()
                        def collect_tree(nidx):
                            ch_list = [c["idx"] for c in nodes if c["parent"] == nidx and c["tf_pid"] not in ignore_pids]
                            if not ch_list:
                                return
                            # Pick primary child for aim direction (first non-ignored child)
                            if nidx not in visited_bones:
                                visited_bones.add(nidx)
                                edges.append((nidx, ch_list[0]))
                            for cidx in ch_list:
                                collect_tree(cidx)
                        collect_tree(root_idx)
                        if not edges:
                            continue
                        col_indices = []
                        for c in tt.get("colliders", []):
                            cpid = c["m_PathID"]
                            if cpid:
                                ci = register_collider(cpid)
                                if ci >= 0 and ci not in col_indices:
                                    col_indices.append(ci)
                        lr = tt.get("limitRotation", {"x": 0.0, "y": 0.0, "z": 0.0})
                        physbones.append({
                            "root_idx": root_idx,
                            "edges": edges,
                            "colliders": col_indices,
                            "radius": float(tt.get("radius", 0.02)),
                            "pull": float(tt.get("pull", 0.2)),
                            "spring": float(tt.get("spring", 0.2)),
                            "stiffness": float(tt.get("stiffness", 0.2)),
                            "gravity": float(tt.get("gravity", 0.0)),
                            "gravity_falloff": float(tt.get("gravityFalloff", 0.0)),
                            "immobile": float(tt.get("immobile", 0.0)),
                            "limit_type": int(tt.get("limitType", 1)),
                            "max_angle_x": float(tt.get("maxAngleX", 45.0)),
                            "max_angle_z": float(tt.get("maxAngleZ", 45.0)),
                            "limit_rot": unity_euler_to_quat_rh(lr["x"], lr["y"], lr["z"]),
                        })
            except Exception:
                pass
    print(f"Exported {len(physbones)} deduplicated PhysBone trees & {len(colliders_out)} VRCPhysBoneColliders")

    # 3b. Export official Unity RotationConstraint & AimConstraint components on sleeves
    constraints_out = []
    for pid, obj in main_objs.items():
        if obj.type.name in ("RotationConstraint", "AimConstraint"):
            tt = obj.read_typetree()
            tf_pid = go_to_tf.get(tt["m_GameObject"]["m_PathID"], 0)
            if tf_pid not in tf_to_node_idx:
                continue
            srcs = tt.get("m_Sources", [])
            if not srcs:
                continue
            src_tf = srcs[0]["sourceTransform"]["m_PathID"]
            if src_tf not in tf_to_node_idx:
                continue
            ro = tt["m_RotationOffset"]
            off_q = unity_euler_to_quat_rh(ro["x"], ro["y"], ro["z"])
            if obj.type.name == "RotationConstraint":
                constraints_out.append({
                    "kind": 0,
                    "target_idx": tf_to_node_idx[tf_pid],
                    "source_idx": tf_to_node_idx[src_tf],
                    "up_idx": -1,
                    "weight": float(tt.get("m_Weight", 1.0)),
                    "aim_vec": (0.0, 0.0, 1.0),
                    "up_vec": (0.0, 1.0, 0.0),
                    "offset_rot": off_q,
                })
            else:
                up_tf = tt["m_WorldUpObject"]["m_PathID"]
                up_idx = tf_to_node_idx.get(up_tf, -1)
                av = tt["m_AimVector"]
                uv = tt["m_UpVector"]
                constraints_out.append({
                    "kind": 1,
                    "target_idx": tf_to_node_idx[tf_pid],
                    "source_idx": tf_to_node_idx[src_tf],
                    "up_idx": up_idx,
                    "weight": float(tt.get("m_Weight", 1.0)),
                    "aim_vec": conv_vec3((av["x"], av["y"], av["z"])),
                    "up_vec": conv_vec3((uv["x"], uv["y"], uv["z"])),
                    "offset_rot": off_q,
                })
    # Sort RotationConstraints before AimConstraints (so sleeve roots update before bridge aims if needed)
    constraints_out.sort(key=lambda c: (c["kind"], c["target_idx"]))
    print(f"Exported {len(constraints_out)} official rig constraints (Rotation/Aim)")

    # 4. Export textures referenced by the 8 character materials (89,90,91,93,94,95,96,97)
    mats_json = json.load(open(sa_dir / "materials.json", encoding="utf-8"))
    mat_by_id = {m["id"]: m for m in mats_json}
    char_mat_ids = [89, 90, 91, 93, 94, 95, 96, 97]
    exported_tex_files = {}

    def ensure_tex(tpid: int) -> str:
        if tpid == 0:
            return ""
        if tpid in exported_tex_files:
            return exported_tex_files[tpid]
        t = sa[tpid].read()
        fname = f"{t.m_Name}.png"
        out_p = tex_dir / fname
        img = t.image.convert("RGBA")
        img.save(out_p)
        exported_tex_files[tpid] = fname
        print(f"  Texture {tpid} -> {fname} ({img.width}x{img.height})")
        return fname

    materials_out = []
    for mid in char_mat_ids:
        m = mat_by_id[mid]
        props = m["m_SavedProperties"]
        sh_id = int(m["m_Shader"]["m_PathID"])
        texs = {k: v["m_Texture"]["m_PathID"] for k, v in props.get("m_TexEnvs", []) if v["m_Texture"]["m_PathID"] != 0}
        flts = dict(props.get("m_Floats", []))
        cols = {k: (v["r"], v["g"], v["b"], v["a"]) for k, v in props.get("m_Colors", [])}

        # Shader kind: 0=NPR(439), 1=NPR_Eye(443), 2=NPR_Eyebrow(419), 3=NPR_FakeShadow(399)
        sh_kind = {439: 0, 443: 1, 419: 2, 399: 3}[sh_id]
        mat_rec = {
            "id": mid,
            "shader_kind": sh_kind,
            "queue": int(m["m_CustomRenderQueue"]) if m["m_CustomRenderQueue"] >= 0 else 2505,
            "main_tex": ensure_tex(texs.get("_MainTex", 0)),
            "shade_tex": ensure_tex(texs.get("_1st_ShadeMap", 0)),
            "sdf_tex": ensure_tex(texs.get("_ShadowStrengthMask", 0)),
            "outline_mask_tex": ensure_tex(texs.get("_Outline_Sampler", 0)),
            "matcap_tex": ensure_tex(texs.get("_MatCap_Sampler", 0)),
            "matcap_mask_tex": ensure_tex(texs.get("_Set_MatcapMask", 0)),
            "shadow_border": float(flts.get("_ShadowBorder", 0.5)),
            "shadow_blur": float(flts.get("_ShadowBlur", 0.005)),
            "shadow_strength": float(flts.get("_ShadowStrength", 1.0)),
            "shadow_border_range": float(flts.get("_ShadowBorderRange", 0.0)),
            "outline_width": float(flts.get("_Outline_Width", 0.0)),
            "nearest_dist": float(flts.get("_Nearest_Distance", 0.5)),
            "farthest_dist": float(flts.get("_Farthest_Distance", 100.0)),
            "is_sdf": 1 if (texs.get("_ShadowStrengthMask", 0) != 0 and "_IS_SDF" in m["m_ValidKeywords"]) else 0,
            "use_matcap": 1 if (texs.get("_MatCap_Sampler", 0) != 0 and flts.get("_MatCap", 0.0) > 0.5) else 0,
            "matcap_rotate": float(flts.get("_Rotate_MatCapUV", 0.0)),
            "matcap_blur": float(flts.get("_BlurLevelMatcap", 0.0)),
            "use_rim": 1 if flts.get("_RimLight", 0.0) > 0.5 else 0,
            "rim_power": float(flts.get("_RimLight_Power", 0.1)),
            "rim_inside_mask": float(flts.get("_RimLight_InsideMask", 0.0001)),
            "rim_feather_off": float(flts.get("_RimLight_FeatherOff", 0.0)),
            "stencil_ref": int(flts.get("_StencilRef", 6.0)),
            "cull_mode": int(flts.get("_CullMode", 2.0)),
            "alpha_cutout": 1 if "_IS_CLIPPING_MODE" in m["m_ValidKeywords"] and flts.get("_Clipping_Level", 0.0) > 0.0 else 0,
            "clipping_level": float(flts.get("_Clipping_Level", 0.0)),
            "base_color": cols.get("_BaseColor", (1.0, 1.0, 1.0, 1.0)),
            "shade_color": cols.get("_1st_ShadeColor", (1.0, 1.0, 1.0, 1.0)),
            "shadow_border_color": cols.get("_ShadowBorderColor", (1.0, 1.0, 1.0, 1.0)),
            "outline_color": cols.get("_Outline_Color", (0.2, 0.1, 0.1, 1.0)),
            "matcap_color": cols.get("_MatCapColor", (1.0, 1.0, 1.0, 1.0)),
            "rim_color": cols.get("_RimLightColor", (1.0, 1.0, 1.0, 1.0)),
            "fake_shadow_color": cols.get("_FakeShadowColor", (1.0, 0.932, 0.9292, 1.0)),
            "fake_shadow_vec": cols.get("_FakeShadowVector", (-1.4, -3.0, 0.5, 0.005)),
        }
        materials_out.append(mat_rec)

    # 5. Export official AnimatorController (759 animator_ycy) body clips (deduplicated by pid, Idle first!)
    ctrl = sa[759].read()
    body_clip_pids = []
    seen_pids = set()
    for ptr in ctrl.m_AnimationClips:
        if ptr.path_id not in seen_pids:
            seen_pids.add(ptr.path_id)
            body_clip_pids.append(ptr.path_id)
    # Put anim_Idle_Looped (504) first
    body_clip_pids.sort(key=lambda p: (0 if p == 504 else 1, p))

    print(f"\nExporting {len(body_clip_pids)} official animator_ycy body clips...")
    body_clips_out = []
    for cpid in body_clip_pids:
        cname, duration, times, values, bindings = sample_clip_all_curves(sa[cpid], 60.0)
        # Group bindings by node_idx
        tracks_map = {}  # node_idx -> {"pos": arr, "rot": arr, "scl": arr}
        curve_cursor = 0
        for b in bindings:
            if b.typeID == 4:
                dim = {1: 3, 2: 4, 3: 3}.get(b.attribute, 1)
                h = b.path & 0xFFFFFFFF
                nidx = crc_to_node_idx.get(h, -1)
                if nidx >= 0 and nodes[nidx]["tf_pid"] != ref_root_tf:  # skip Reference_Yachiyo root transform (keep anchored)
                    tr = tracks_map.setdefault(nidx, {})
                    sl = values[:, curve_cursor:curve_cursor + dim]
                    if b.attribute == 1:
                        arr = sl.copy()
                        arr[:, 0] = -arr[:, 0]
                        tr["pos"] = arr
                    elif b.attribute == 2:
                        arr = sl.copy()
                        arr[:, 1] = -arr[:, 1]
                        arr[:, 2] = -arr[:, 2]
                        nrm = np.linalg.norm(arr, axis=1, keepdims=True)
                        arr = np.where(nrm > 1e-8, arr / np.maximum(nrm, 1e-8), np.array([0, 0, 0, 1], dtype=np.float32))
                        tr["rot"] = arr
                    elif b.attribute == 3:
                        tr["scl"] = sl.copy()
                curve_cursor += dim
            else:
                curve_cursor += 1
        body_clips_out.append({
            "pid": cpid,
            "name": cname,
            "duration": duration,
            "times": times,
            "tracks": tracks_map,
        })
        print(f"  BodyClip {cpid:4d} {cname:24s} dur={duration:5.2f}s frames={len(times):3d} bone_tracks={len(tracks_map):2d}")

    # 6. Export facial LipSync & Mendako BlendShape clips (select representative official Tutorial clips)
    # Unity 6 genericBindings hashes the bare shape name (or blendShape.<name>)
    bs_crc_global = {}  # attr_crc -> list of (mesh_idx, shape_idx)
    for mi, em in enumerate(exported_meshes):
        for si, (sname, _, _, _) in enumerate(em["data"]["blendshapes"]):
            for key in (sname, f"blendShape.{sname}"):
                h = zlib.crc32(key.encode("utf-8")) & 0xFFFFFFFF
                bs_crc_global.setdefault(h, []).append((mi, si))

    facial_pids = [660, 661, 662, 663, 664, 620, 622, 624, 655, 656]
    facial_clips_out = []
    for cpid in facial_pids:
        if cpid not in sa:
            continue
        cname, duration, times, values, bindings = sample_clip_all_curves(sa[cpid], 30.0)
        bs_tracks = []
        curve_cursor = 0
        for b in bindings:
            dim = {1: 3, 2: 4, 3: 3}.get(b.attribute, 1) if b.typeID == 4 else 1
            if b.typeID == 137:
                matches = bs_crc_global.get(b.attribute & 0xFFFFFFFF, [])
                if matches:
                    w_arr = np.clip(values[:, curve_cursor] * 0.01, 0.0, 1.0).astype(np.float32)
                    for mi, sidx in matches:
                        bs_tracks.append((mi, sidx, w_arr))
            curve_cursor += dim
        if bs_tracks:
            facial_clips_out.append({
                "pid": cpid,
                "name": cname,
                "duration": duration,
                "times": times,
                "tracks": bs_tracks,
            })
            print(f"  FacialClip {cpid:4d} {cname:32s} dur={duration:5.2f}s frames={len(times):3d} bs_tracks={len(bs_tracks)}")

    # 7. Serialize yachiyo_rig.bin (magic "YCY1", version 2 with colliders + constraints)
    buf = bytearray()
    buf.extend(b"YCY1")
    buf.extend(struct.pack("<IIIIIIiIII",
        2,  # version
        len(nodes),
        len(exported_meshes),
        len(materials_out),
        len(body_clips_out),
        len(facial_clips_out),
        head_node_idx,
        len(physbones),
        len(colliders_out),
        len(constraints_out),
    ))

    # Nodes
    for n in nodes:
        write_str(buf, n["name"])
        buf.extend(struct.pack("<i", n["parent"]))
        buf.extend(struct.pack("<3f4f3f", *n["pos"], *n["rot"], *n["scale"]))

    # Materials
    for m in materials_out:
        buf.extend(struct.pack("<III", m["id"], m["shader_kind"], m["queue"]))
        for k in ("main_tex", "shade_tex", "sdf_tex", "outline_mask_tex", "matcap_tex", "matcap_mask_tex"):
            write_str(buf, m[k])
        buf.extend(struct.pack("<7f",
            m["shadow_border"], m["shadow_blur"], m["shadow_strength"], m["shadow_border_range"],
            m["outline_width"], m["nearest_dist"], m["farthest_dist"]))
        buf.extend(struct.pack("<II2fI3fIIIff",
            m["is_sdf"], m["use_matcap"], m["matcap_rotate"], m["matcap_blur"],
            m["use_rim"], m["rim_power"], m["rim_inside_mask"], m["rim_feather_off"],
            m["stencil_ref"], m["cull_mode"], m["alpha_cutout"], m["clipping_level"], 0.0))
        for k in ("base_color", "shade_color", "shadow_border_color", "outline_color",
                  "matcap_color", "rim_color", "fake_shadow_color", "fake_shadow_vec"):
            buf.extend(struct.pack("<4f", *m[k]))

    # Meshes
    for em in exported_meshes:
        md = em["data"]
        write_str(buf, em["name"])
        buf.extend(struct.pack("<IIIIII",
            em["node_idx"],
            md["vcount"],
            len(md["indices"]),
            len(em["submeshes"]),
            len(em["bones"]),
            len(md["blendshapes"]),
        ))
        buf.extend(md["pos"].tobytes())
        buf.extend(md["nrm"].tobytes())
        buf.extend(md["tan"].tobytes())
        buf.extend(md["uv0"].tobytes())
        buf.extend(md["indices_bone"].tobytes())
        buf.extend(md["weights_bone"].tobytes())
        buf.extend(md["indices"].tobytes())
        for first_idx, idx_cnt, mat_pid in em["submeshes"]:
            buf.extend(struct.pack("<III", first_idx, idx_cnt, mat_pid))
        buf.extend(np.array(em["bones"], dtype=np.uint32).tobytes())
        for ibm in md["ibms"]:
            buf.extend(ibm.astype(np.float32).tobytes())
        for sname, vi, dp, dn in md["blendshapes"]:
            write_str(buf, sname)
            buf.extend(struct.pack("<I", len(vi)))
            if vi:
                buf.extend(np.array(vi, dtype=np.uint32).tobytes())
                buf.extend(np.array(dp, dtype=np.float32).tobytes())
                buf.extend(np.array(dn, dtype=np.float32).tobytes())

    # Body AnimationClips
    for bc in body_clips_out:
        write_str(buf, bc["name"])
        buf.extend(struct.pack("<dII", bc["duration"], len(bc["times"]), len(bc["tracks"])))
        buf.extend(np.array(bc["times"], dtype=np.float32).tobytes())
        for nidx, tr in sorted(bc["tracks"].items()):
            flags = (1 if "pos" in tr else 0) | (2 if "rot" in tr else 0) | (4 if "scl" in tr else 0)
            buf.extend(struct.pack("<II", nidx, flags))
            if "pos" in tr:
                buf.extend(tr["pos"].astype(np.float32).tobytes())
            if "rot" in tr:
                buf.extend(tr["rot"].astype(np.float32).tobytes())
            if "scl" in tr:
                buf.extend(tr["scl"].astype(np.float32).tobytes())

    # Facial BlendShape Clips
    for fc in facial_clips_out:
        write_str(buf, fc["name"])
        buf.extend(struct.pack("<dII", fc["duration"], len(fc["times"]), len(fc["tracks"])))
        buf.extend(np.array(fc["times"], dtype=np.float32).tobytes())
        for nidx, sidx, w_arr in fc["tracks"]:
            buf.extend(struct.pack("<II", nidx, sidx))
            buf.extend(w_arr.astype(np.float32).tobytes())

    # PhysBone Trees (v2)
    for pb in physbones:
        buf.extend(struct.pack("<IIII7fI2f4f",
            pb["root_idx"], len(pb["edges"]), len(pb["colliders"]), 0,
            pb["radius"], pb["pull"], pb["spring"], pb["stiffness"],
            pb["gravity"], pb["gravity_falloff"], pb["immobile"],
            pb["limit_type"], pb["max_angle_x"], pb["max_angle_z"],
            *pb["limit_rot"]))
        for bi, ci in pb["edges"]:
            buf.extend(struct.pack("<II", bi, ci))
        if pb["colliders"]:
            buf.extend(np.array(pb["colliders"], dtype=np.uint32).tobytes())

    # VRCPhysBoneColliders (v2)
    for col in colliders_out:
        buf.extend(struct.pack("<III2f3f4f",
            col["node_idx"], col["shape_type"], col["inside"],
            col["radius"], col["height"],
            *col["pos"], *col["rot"]))

    # Official Rig Constraints (v2)
    for con in constraints_out:
        buf.extend(struct.pack("<IIIif3f3f4f",
            con["kind"], con["target_idx"], con["source_idx"], con["up_idx"],
            con["weight"], *con["aim_vec"], *con["up_vec"], *con["offset_rot"]))

    out_bin = dst / "yachiyo_rig.bin"
    out_bin.write_bytes(buf)
    print(f"\nWrote {out_bin} ({len(buf):,} bytes) + {len(exported_tex_files)} textures to {tex_dir}")


if __name__ == "__main__":
    main()
