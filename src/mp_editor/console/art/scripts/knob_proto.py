"""First look of The composite organ window's drawknob: porcelain face, enamel ring, oak jamb.

Run without a window:

  blender -b -P knob_proto.py -- --textures <folder> --out <png> [--ring R,G,B]
          [--name Montre --foot 8] [--size 768] [--samples 96] [--seed 1]

<folder> holds CC0 texture sets, one folder each with diff/nor/rough files
(Poly Haven's oak_veneer_01 is the jamb). Sizes are real: metres.
"""
import math
import os
import sys

import bmesh
import bpy

argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []


def arg(name, default):
    return argv[argv.index(name) + 1] if name in argv else default


TEXTURES = arg("--textures", "")
OUT = arg("--out", "knob.png")
RING = tuple(float(x) for x in arg("--ring", "0.0,0.22,0.15").split(","))
NAME = arg("--name", "Montre")
FOOT = arg("--foot", "8")
SIZE = int(arg("--size", "768"))
SAMPLES = int(arg("--samples", "96"))
SEED = float(arg("--seed", "1"))
INK = tuple(float(x) for x in arg("--ink", "0.02,0.02,0.02").split(","))

bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene


def set_in(node, name, value):
    if name in node.inputs:
        node.inputs[name].default_value = value


def principled(mat):
    mat.use_nodes = True
    return mat.node_tree.nodes["Principled BSDF"]


def image_node(tree, path, colour):
    node = tree.nodes.new("ShaderNodeTexImage")
    node.image = bpy.data.images.load(path)
    if not colour:
        node.image.colorspace_settings.name = "Non-Color"
    return node


def texture_file(folder, short):
    for ext in ("jpg", "png", "exr"):
        p = os.path.join(TEXTURES, folder, short + "." + ext)
        if os.path.exists(p):
            return p
    return None


# ---- the jamb: oak, varnished, a little dull where hands do not reach ------
def jamb_material():
    mat = bpy.data.materials.new("Jamb")
    bsdf = principled(mat)
    tree = mat.node_tree
    coords = tree.nodes.new("ShaderNodeTexCoord")
    mapping = tree.nodes.new("ShaderNodeMapping")
    # Object coordinates are metres and the sheet is about 0.4 m wide: 2.5
    # turns of the image per metre.
    mapping.inputs["Scale"].default_value = (2.5, 2.5, 2.5)
    mapping.inputs["Location"].default_value = (0.31 * SEED, 0.17 * SEED, 0.0)
    tree.links.new(coords.outputs["Object"], mapping.inputs["Vector"])
    diff = texture_file("oak_veneer_01", "diff")
    if diff:
        d = image_node(tree, diff, True)
        tree.links.new(mapping.outputs["Vector"], d.inputs["Vector"])
        # Warmer and deeper, as old shellac turns oak.
        hue = tree.nodes.new("ShaderNodeHueSaturation")
        hue.inputs["Saturation"].default_value = 1.25
        hue.inputs["Value"].default_value = 0.45
        tint = tree.nodes.new("ShaderNodeMixRGB")
        tint.blend_type = "MULTIPLY"
        tint.inputs["Fac"].default_value = 0.75
        tint.inputs["Color2"].default_value = (1.0, 0.55, 0.26, 1.0)
        tree.links.new(d.outputs["Color"], hue.inputs["Color"])
        tree.links.new(hue.outputs["Color"], tint.inputs["Color1"])
        tree.links.new(tint.outputs["Color"], bsdf.inputs["Base Color"])
    rough = texture_file("oak_veneer_01", "rough")
    if rough:
        r = image_node(tree, rough, False)
        tree.links.new(mapping.outputs["Vector"], r.inputs["Vector"])
        ramp = tree.nodes.new("ShaderNodeMapRange")
        ramp.inputs["To Min"].default_value = 0.28
        ramp.inputs["To Max"].default_value = 0.5
        tree.links.new(r.outputs["Color"], ramp.inputs["Value"])
        tree.links.new(ramp.outputs["Result"], bsdf.inputs["Roughness"])
    nor = texture_file("oak_veneer_01", "nor")
    if nor:
        n = image_node(tree, nor, False)
        tree.links.new(mapping.outputs["Vector"], n.inputs["Vector"])
        nm = tree.nodes.new("ShaderNodeNormalMap")
        nm.inputs["Strength"].default_value = 0.6
        tree.links.new(n.outputs["Color"], nm.inputs["Color"])
        tree.links.new(nm.outputs["Normal"], bsdf.inputs["Normal"])
    set_in(bsdf, "Coat Weight", 0.35)
    set_in(bsdf, "Coat Roughness", 0.22)
    return mat


# ---- wear shared by the glazed parts: smudges in the gloss ------------------
def smudged_roughness(tree, low, high, scale):
    coords = tree.nodes.new("ShaderNodeTexCoord")
    noise = tree.nodes.new("ShaderNodeTexNoise")
    noise.inputs["Scale"].default_value = scale
    noise.inputs["Detail"].default_value = 6.0
    noise.inputs["Roughness"].default_value = 0.65
    shift = tree.nodes.new("ShaderNodeMapping")
    shift.inputs["Location"].default_value = (SEED * 1.7, SEED * 0.9, SEED * 0.3)
    tree.links.new(coords.outputs["Object"], shift.inputs["Vector"])
    tree.links.new(shift.outputs["Vector"], noise.inputs["Vector"])
    ramp = tree.nodes.new("ShaderNodeMapRange")
    ramp.inputs["From Min"].default_value = 0.35
    ramp.inputs["From Max"].default_value = 0.75
    ramp.inputs["To Min"].default_value = low
    ramp.inputs["To Max"].default_value = high
    tree.links.new(noise.outputs["Fac"], ramp.inputs["Value"])
    return ramp.outputs["Result"], shift.outputs["Vector"]


def porcelain_material():
    mat = bpy.data.materials.new("Porcelain")
    bsdf = principled(mat)
    tree = mat.node_tree
    rough, vec = smudged_roughness(tree, 0.04, 0.16, 90.0)
    tree.links.new(rough, bsdf.inputs["Roughness"])
    # A grey film towards the edge, and fine crazing in it.
    geo = tree.nodes.new("ShaderNodeNewGeometry")
    sep = tree.nodes.new("ShaderNodeSeparateXYZ")
    tree.links.new(geo.outputs["Normal"], sep.inputs["Vector"])
    edge = tree.nodes.new("ShaderNodeMapRange")  # normal.z: 1 at the crown, lower at the edge
    edge.inputs["From Min"].default_value = 0.80
    edge.inputs["From Max"].default_value = 0.985
    edge.inputs["To Min"].default_value = 1.0
    edge.inputs["To Max"].default_value = 0.0
    tree.links.new(sep.outputs["Z"], edge.inputs["Value"])
    grime = tree.nodes.new("ShaderNodeTexNoise")
    grime.inputs["Scale"].default_value = 260.0
    grime.inputs["Detail"].default_value = 4.0
    tree.links.new(vec, grime.inputs["Vector"])
    film = tree.nodes.new("ShaderNodeMath")
    film.operation = "MULTIPLY"
    tree.links.new(edge.outputs["Result"], film.inputs[0])
    tree.links.new(grime.outputs["Fac"], film.inputs[1])
    mix = tree.nodes.new("ShaderNodeMixRGB")
    mix.inputs["Color1"].default_value = (0.80, 0.79, 0.74, 1.0)
    mix.inputs["Color2"].default_value = (0.30, 0.29, 0.26, 1.0)
    tree.links.new(film.outputs["Value"], mix.inputs["Fac"])
    tree.links.new(mix.outputs["Color"], bsdf.inputs["Base Color"])
    set_in(bsdf, "Coat Weight", 1.0)
    set_in(bsdf, "Coat Roughness", 0.03)
    set_in(bsdf, "Subsurface Weight", 0.15)
    set_in(bsdf, "Subsurface Radius", (0.002, 0.002, 0.0018))
    set_in(bsdf, "IOR", 1.52)
    return mat


def enamel_material(colour):
    mat = bpy.data.materials.new("Enamel")
    bsdf = principled(mat)
    tree = mat.node_tree
    rough, vec = smudged_roughness(tree, 0.08, 0.26, 140.0)
    # Chips: small islands where the enamel is gone and dark metal shows.
    chips = tree.nodes.new("ShaderNodeTexNoise")
    chips.inputs["Scale"].default_value = 420.0
    chips.inputs["Detail"].default_value = 8.0
    chips.inputs["Roughness"].default_value = 0.7
    tree.links.new(vec, chips.inputs["Vector"])
    cut = tree.nodes.new("ShaderNodeMapRange")
    cut.inputs["From Min"].default_value = 0.615
    cut.inputs["From Max"].default_value = 0.64
    tree.links.new(chips.outputs["Fac"], cut.inputs["Value"])
    # Uneven colour, as fired enamel has.
    cloud = tree.nodes.new("ShaderNodeTexNoise")
    cloud.inputs["Scale"].default_value = 60.0
    tree.links.new(vec, cloud.inputs["Vector"])
    shade = tree.nodes.new("ShaderNodeMixRGB")
    shade.blend_type = "MULTIPLY"
    shade.inputs["Color1"].default_value = (*colour, 1.0)
    shade.inputs["Color2"].default_value = (0.4, 0.4, 0.4, 1.0)
    tree.links.new(cloud.outputs["Fac"], shade.inputs["Fac"])
    mix = tree.nodes.new("ShaderNodeMixRGB")
    mix.inputs["Color2"].default_value = (0.05, 0.04, 0.035, 1.0)
    tree.links.new(shade.outputs["Color"], mix.inputs["Color1"])
    tree.links.new(cut.outputs["Result"], mix.inputs["Fac"])
    tree.links.new(mix.outputs["Color"], bsdf.inputs["Base Color"])
    worn = tree.nodes.new("ShaderNodeMixRGB")
    worn.inputs["Color2"].default_value = (0.6, 0.6, 0.6, 1.0)
    tree.links.new(rough, worn.inputs["Color1"])
    tree.links.new(cut.outputs["Result"], worn.inputs["Fac"])
    tree.links.new(worn.outputs["Color"], bsdf.inputs["Roughness"])
    bump = tree.nodes.new("ShaderNodeBump")
    bump.inputs["Strength"].default_value = 0.25
    bump.inputs["Distance"].default_value = 0.0002
    inv = tree.nodes.new("ShaderNodeMath")
    inv.operation = "SUBTRACT"
    inv.inputs[0].default_value = 1.0
    tree.links.new(cut.outputs["Result"], inv.inputs[1])
    tree.links.new(inv.outputs["Value"], bump.inputs["Height"])
    tree.links.new(bump.outputs["Normal"], bsdf.inputs["Normal"])
    set_in(bsdf, "Coat Weight", 0.9)
    set_in(bsdf, "Coat Roughness", 0.06)
    return mat


def rim_material():
    mat = bpy.data.materials.new("Rim")
    bsdf = principled(mat)
    set_in(bsdf, "Base Color", (0.018, 0.015, 0.013, 1.0))
    tree = mat.node_tree
    rough, _ = smudged_roughness(tree, 0.2, 0.5, 200.0)
    tree.links.new(rough, bsdf.inputs["Roughness"])
    return mat


def ink_material(colour):
    mat = bpy.data.materials.new("Ink")
    bsdf = principled(mat)
    set_in(bsdf, "Base Color", (*colour, 1.0))
    set_in(bsdf, "Roughness", 0.1)
    set_in(bsdf, "Coat Weight", 1.0)
    set_in(bsdf, "Coat Roughness", 0.03)
    return mat


# ---- the knob: a turned profile, metres ------------------------------------
# (radius, height, material): rim 0, enamel 1, porcelain 2
R = 0.0225


def profile():
    pts = [(R, 0.0, 0), (R, 0.0042, 0), (R - 0.0006, 0.0050, 0)]
    # The enamel band: a rounded bead from the rim in to the face.
    outer, inner, top = R - 0.0008, 0.0168, 0.0074
    for i in range(0, 13):
        t = i / 12.0
        r = outer + (inner - outer) * t
        z = 0.0050 + (top - 0.0050) * math.sin(math.pi * t) ** 0.8
        pts.append((r, z, 1))
    pts.append((inner - 0.0002, 0.0046, 0))  # the dark line between ring and face
    # The porcelain dome: a low cap.
    face, crown = inner - 0.0004, 0.0086
    for i in range(0, 25):
        t = i / 24.0
        r = face * (1.0 - t)
        z = 0.0048 + (crown - 0.0048) * math.sqrt(max(0.0, 1.0 - (r / face) ** 2.2))
        pts.append((r, z, 2))
    return pts


def lathe(name, pts, segments=160):
    mesh = bpy.data.meshes.new(name)
    bm = bmesh.new()
    rings = []
    for (r, z, _m) in pts:
        if r <= 1e-7:
            rings.append([bm.verts.new((0.0, 0.0, z))])
            continue
        rings.append([bm.verts.new((r * math.cos(2 * math.pi * s / segments), r * math.sin(2 * math.pi * s / segments), z))
                      for s in range(segments)])
    for i in range(len(rings) - 1):
        a, b = rings[i], rings[i + 1]
        m = pts[i + 1][2]
        for s in range(segments):
            s2 = (s + 1) % segments
            if len(b) == 1:
                f = bm.faces.new((a[s], a[s2], b[0]))
            else:
                f = bm.faces.new((a[s], a[s2], b[s2], b[s]))
            f.material_index = m
            f.smooth = True
    bm.to_mesh(mesh)
    bm.free()
    obj = bpy.data.objects.new(name, mesh)
    scene.collection.objects.link(obj)
    return obj


knob = lathe("Knob", profile())
knob.data.materials.append(rim_material())
knob.data.materials.append(enamel_material(RING))
knob.data.materials.append(porcelain_material())
knob.location = (0.0, 0.0, 0.0012)  # the gap to the jamb

bpy.ops.mesh.primitive_plane_add(size=0.2, location=(0, 0, 0))
jamb = bpy.context.active_object
jamb.data.materials.append(jamb_material())


# ---- lettering on the face, laid on the dome -------------------------------
def lettering(text, size, y, colour):
    curve = bpy.data.curves.new("Text", "FONT")
    curve.body = text
    curve.size = size
    curve.align_x = "CENTER"
    curve.align_y = "CENTER"
    curve.extrude = 0.0
    obj = bpy.data.objects.new("Text", curve)
    scene.collection.objects.link(obj)
    obj.location = (0.0, y, 0.02)
    bpy.context.view_layer.objects.active = obj
    obj.select_set(True)
    bpy.ops.object.convert(target="MESH")
    obj = bpy.context.active_object
    obj.select_set(False)
    wrap = obj.modifiers.new("OnDome", "SHRINKWRAP")
    wrap.target = knob
    wrap.wrap_method = "PROJECT"
    wrap.use_project_z = True
    wrap.use_negative_direction = True
    wrap.use_positive_direction = False
    wrap.offset = 0.00012
    obj.data.materials.append(ink_material(colour))
    return obj


if NAME:
    lettering(NAME, 0.0078, 0.0026, INK)
if FOOT:
    lettering(FOOT, 0.0086, -0.0066, INK)

# ---- light: one large soft window up and to the left, a dim room -----------
world = bpy.data.worlds.new("Room")
scene.world = world
world.use_nodes = True
env = world.node_tree.nodes.new("ShaderNodeTexEnvironment")
studio = os.path.join(bpy.utils.resource_path("LOCAL"), "datafiles", "studiolights", "world", "interior.exr")
if os.path.exists(studio):
    env.image = bpy.data.images.load(studio)
    background = world.node_tree.nodes["Background"]
    world.node_tree.links.new(env.outputs["Color"], background.inputs["Color"])
    background.inputs["Strength"].default_value = 0.12

light_data = bpy.data.lights.new("Window", "AREA")
light_data.shape = "RECTANGLE"
light_data.size = 0.16
light_data.size_y = 0.12
light_data.energy = 2.6
light = bpy.data.objects.new("Window", light_data)
scene.collection.objects.link(light)
light.location = (-0.20, 0.24, 0.26)
track = light.constraints.new("TRACK_TO")
track.target = knob
track.track_axis = "TRACK_NEGATIVE_Z"
track.up_axis = "UP_Y"

cam_data = bpy.data.cameras.new("Cam")
cam_data.type = "ORTHO"
cam_data.ortho_scale = 0.062
cam = bpy.data.objects.new("Cam", cam_data)
scene.collection.objects.link(cam)
cam.location = (0.0, 0.0, 0.5)
scene.camera = cam

scene.render.engine = "CYCLES"
scene.cycles.samples = SAMPLES
scene.cycles.use_denoising = True
scene.render.resolution_x = SIZE
scene.render.resolution_y = SIZE
scene.render.image_settings.file_format = "PNG"
scene.view_settings.view_transform = "Standard"
scene.view_settings.exposure = float(arg("--exposure", "0"))
scene.render.filepath = OUT
bpy.ops.render.render(write_still=True)
print("rendered", OUT)
