"""The composite organ window's console pieces: knobs, tabs, tablets, pistons, keys, shoe.

Run without a window:

  blender -b --factory-startup -P console_set.py -- --textures <folder>
          --out <folder> [--only ivory,ringed,tab] [--at 00,24] [--samples 128] [--scale 1.0] [--gpu]

Each piece is rendered twice, once with its tintable parts white and once with
them black (-l and -d), and once as a mask (-m: red the coloured part, green
the lettering's face). Light adds up, so for any colour c the picture is
d + c * (l - d), exact under the glaze: one render serves every division
colour and every stop name. What needs no colour has the -l picture only.
Sizes are real, in metres.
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
OUT = arg("--out", "master")
ONLY = [s for s in arg("--only", "").split(",") if s]
SAMPLES = int(arg("--samples", "128"))
SCALE = float(arg("--scale", "1"))
VARIANTS = int(arg("--variants", "4"))
os.makedirs(OUT, exist_ok=True)

# Colour inputs that go black for the -d picture: (node input, its value).
tintable = []
seed = 0.0


def fresh():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    tintable.clear()


def set_in(node, name, value):
    if name in node.inputs:
        node.inputs[name].default_value = value


def material(name, role):
    """role: ring, face or none; the mask picture is painted by it."""
    mat = bpy.data.materials.new(name)
    mat.use_nodes = True
    mat["role"] = role
    return mat, mat.node_tree, mat.node_tree.nodes["Principled BSDF"]


def tinted(tree, colour_out, bsdf, emission=0.0, warmth=(1.0, 0.86, 0.6)):
    """colour_out times a colour of ours: white now, black for -d."""
    mul = tree.nodes.new("ShaderNodeMixRGB")
    mul.blend_type = "MULTIPLY"
    mul.inputs["Fac"].default_value = 1.0
    mul.inputs["Color2"].default_value = (1, 1, 1, 1)
    if isinstance(colour_out, tuple):
        mul.inputs["Color1"].default_value = (*colour_out, 1.0)
    else:
        tree.links.new(colour_out, mul.inputs["Color1"])
    tree.links.new(mul.outputs["Color"], bsdf.inputs["Base Color"])
    tintable.append(mul.inputs["Color2"])
    if emission > 0.0:
        warm = tree.nodes.new("ShaderNodeMixRGB")
        warm.blend_type = "MULTIPLY"
        warm.inputs["Fac"].default_value = 1.0
        warm.inputs["Color2"].default_value = (*warmth, 1.0)
        tree.links.new(mul.outputs["Color"], warm.inputs["Color1"])
        tree.links.new(warm.outputs["Color"], bsdf.inputs["Emission Color"])
        set_in(bsdf, "Emission Strength", emission)


def shifted(tree, scale=(1.0, 1.0, 1.0)):
    """Object coordinates, moved along by the variant's number."""
    coords = tree.nodes.new("ShaderNodeTexCoord")
    m = tree.nodes.new("ShaderNodeMapping")
    m.inputs["Location"].default_value = (seed * 1.7, seed * 0.9, seed * 0.3)
    m.inputs["Scale"].default_value = scale
    tree.links.new(coords.outputs["Object"], m.inputs["Vector"])
    return m.outputs["Vector"]


def noise(tree, vec, scale, detail=5.0, rough=0.6):
    n = tree.nodes.new("ShaderNodeTexNoise")
    n.inputs["Scale"].default_value = scale
    n.inputs["Detail"].default_value = detail
    n.inputs["Roughness"].default_value = rough
    tree.links.new(vec, n.inputs["Vector"])
    return n.outputs["Fac"]


def span(tree, value, a, b, lo, hi):
    r = tree.nodes.new("ShaderNodeMapRange")
    for k, v in (("From Min", a), ("From Max", b), ("To Min", lo), ("To Max", hi)):
        r.inputs[k].default_value = v
    tree.links.new(value, r.inputs["Value"])
    return r.outputs["Result"]


def blend(tree, fac, a, b, mode="MIX"):
    n = tree.nodes.new("ShaderNodeMixRGB")
    n.blend_type = mode
    for key, v in (("Fac", fac), ("Color1", a), ("Color2", b)):
        if isinstance(v, (int, float)):
            n.inputs[key].default_value = v
        elif isinstance(v, tuple):
            n.inputs[key].default_value = (*v, 1.0)
        else:
            tree.links.new(v, n.inputs[key])
    return n.outputs["Color"]


def glaze(bsdf, weight=1.0, rough=0.03):
    set_in(bsdf, "Coat Weight", weight)
    set_in(bsdf, "Coat Roughness", rough)


# ---- materials --------------------------------------------------------------
# All from photographs in the public domain; art/SOURCES.md names them.
FILES = {
    "ivory": ("Ivory002A", "Ivory002A_2K-JPG_Color", "Ivory002A_2K-JPG_Roughness", "Ivory002A_2K-JPG_NormalGL"),
    "bone": ("Ivory001A", "Ivory001A_2K-JPG_Color", "Ivory001A_2K-JPG_Roughness", "Ivory001A_2K-JPG_NormalGL"),
    "brass": ("Metal007", "Metal007_2K-JPG_Color", "Metal007_2K-JPG_Roughness", "Metal007_2K-JPG_NormalGL"),
    "leather": ("Leather037", "Leather037_2K-JPG_Color", "Leather037_2K-JPG_Roughness", "Leather037_2K-JPG_NormalGL"),
    "lacquer": ("lacquered_cherry_wood", "diff", "rough", "nor"),
    "walnut": ("black_walnut_veneer_01", "diff", "rough", "nor"),
    "oak": ("red_oak_veneer", "diff", "rough", "nor"),
}


def photo(tree, folder, name, vec, colour=False):
    n = tree.nodes.new("ShaderNodeTexImage")
    n.image = bpy.data.images.load(os.path.join(TEXTURES, folder, name + ".jpg"), check_existing=True)
    if not colour:
        n.image.colorspace_settings.name = "Non-Color"
    n.projection = "BOX"
    n.projection_blend = 0.25
    tree.links.new(vec, n.inputs["Vector"])
    return n.outputs["Color"]


def placed(tree, size, turn=0.0):
    """Object coordinates for a photograph `size` metres wide, moved along by the variant."""
    coords = tree.nodes.new("ShaderNodeTexCoord")
    m = tree.nodes.new("ShaderNodeMapping")
    m.inputs["Scale"].default_value = (1.0 / size,) * 3
    m.inputs["Location"].default_value = (seed * 0.377, seed * 0.619, seed * 0.271)
    m.inputs["Rotation"].default_value = (0.0, 0.0, turn)
    tree.links.new(coords.outputs["Object"], m.inputs["Vector"])
    return m.outputs["Vector"]


def surface(what, role, size, turn=0.0, rough=(0.1, 0.4), relief=0.3, wear=0.12, coat=0.0, coat_rough=0.05):
    """A photographed material; `wear` is how much hands and years show in its gloss."""
    mat, t, b = material(what, role)
    folder, colour, gloss, normal = FILES[what]
    vec = placed(t, size, turn)
    r = span(t, photo(t, folder, gloss, vec), 0.05, 0.75, *rough)
    # Smears and fine scratches dull the gloss, in the glaze as well.
    use = placed(t, 0.075, 0.6 * seed)
    smear = photo(t, "SurfaceImperfections003", "SurfaceImperfections003_2K-JPG_Opacity", use)
    scratch = photo(t, "Scratches003", "Scratches003_2K-JPG_Opacity", use)
    worn = blend(t, 1.0, blend(t, 1.0, smear, (wear, wear, wear), "MULTIPLY"), blend(t, 1.0, scratch, (wear * 2.2,) * 3, "MULTIPLY"), "ADD")
    t.links.new(blend(t, 1.0, r, worn, "ADD"), b.inputs["Roughness"])
    if coat > 0.0:
        set_in(b, "Coat Weight", coat)
        t.links.new(blend(t, 1.0, (coat_rough,) * 3, blend(t, 1.0, worn, (0.6, 0.6, 0.6), "MULTIPLY"), "ADD"), b.inputs["Coat Roughness"])
    n = t.nodes.new("ShaderNodeNormalMap")
    n.inputs["Strength"].default_value = relief
    t.links.new(photo(t, folder, normal, vec), n.inputs["Color"])
    t.links.new(n.outputs["Normal"], b.inputs["Normal"])
    return mat, t, b, photo(t, folder, colour, vec, True)


def ivory(role, lit=0.0, what="ivory", tone=(1.0, 0.945, 0.93), shade=1.0, satin=False):
    look = dict(rough=(0.52, 0.70), coat=0.0, coat_rough=0.4) if satin else dict(rough=(0.16, 0.42), coat=0.45, coat_rough=0.07)
    mat, t, b, colour = surface(what, role, 0.09, relief=0.35, wear=0.22, **look)
    colour = blend(t, 1.0, colour, tuple(c * shade for c in tone), "MULTIPLY")
    if role == "none":
        t.links.new(colour, b.inputs["Base Color"])
    else:
        tinted(t, colour, b, lit)
    set_in(b, "Subsurface Weight", 0.10)
    set_in(b, "Subsurface Radius", (0.0020, 0.0015, 0.0009))
    return mat


def lacquer(role="none", dark=1.9, satin=False):
    """Turned wood under old polish. As the coloured part, its grain only.
    satin: rubbed down, so the room's windows do not show in it as two lamps."""
    look = dict(rough=(0.55, 0.72), coat=0.0, coat_rough=0.4) if satin else dict(rough=(0.16, 0.42), coat=0.8, coat_rough=0.04)
    mat, t, b, colour = surface("lacquer", role, 0.11, relief=0.55, wear=0.10, **look)
    if role == "none":
        t.links.new(blend(t, 1.0, colour, (dark, dark * 0.92, dark * 0.88), "MULTIPLY"), b.inputs["Base Color"])
    else:
        grey = t.nodes.new("ShaderNodeRGBToBW")
        t.links.new(colour, grey.inputs["Color"])
        grain = span(t, grey.outputs["Val"], 0.0, 0.05, 0.42, 1.0)
        tinted(t, blend(t, 1.0, grain, (1.0, 1.0, 1.0), "MULTIPLY"), b)
    return mat


def dark():
    return lacquer("none", 1.2)


def ebony():
    mat, t, b, colour = surface("walnut", "none", 0.10, 0.0, rough=(0.24, 0.46), relief=0.6, wear=0.14, coat=0.3, coat_rough=0.12)
    t.links.new(blend(t, 1.0, colour, (0.065, 0.055, 0.050), "MULTIPLY"), b.inputs["Base Color"])
    return mat


def brass():
    mat, t, b, colour = surface("brass", "none", 0.10, rough=(0.14, 0.50), relief=0.5, wear=0.18)
    t.links.new(blend(t, 1.0, colour, (0.92, 0.80, 0.62), "MULTIPLY"), b.inputs["Base Color"])
    set_in(b, "Metallic", 1.0)
    return mat


def rubber():
    mat, t, b, colour = surface("leather", "none", 0.05, rough=(0.38, 0.72), relief=0.9, wear=0.20)
    t.links.new(blend(t, 1.0, colour, (0.10, 0.17, 0.22), "MULTIPLY"), b.inputs["Base Color"])
    return mat


def oak(value=0.45, turn=0.0):
    mat, t, b, colour = surface("oak", "none", 0.16, turn, rough=(0.24, 0.52), relief=0.6, wear=0.18, coat=0.4, coat_rough=0.14)
    t.links.new(blend(t, 1.0, colour, (value, value * 0.80, value * 0.60), "MULTIPLY"), b.inputs["Base Color"])
    return mat


def felt(role):
    mat, t, b = material("Felt", role)
    fibre = noise(t, shifted(t), 1400.0, 8.0, 0.75)
    shade = span(t, fibre, 0.3, 0.7, 0.45, 1.0)
    tinted(t, blend(t, 1.0, shade, (0.24, 0.025, 0.02) if role == "none" else (1.0, 1.0, 1.0), "MULTIPLY"), b)
    set_in(b, "Roughness", 0.95)
    set_in(b, "Sheen Weight", 0.6)
    bump = t.nodes.new("ShaderNodeBump")
    bump.inputs["Distance"].default_value = 0.0004
    t.links.new(fibre, bump.inputs["Height"])
    t.links.new(bump.outputs["Normal"], b.inputs["Normal"])
    return mat


def hollow():
    mat, _t, b = material("Hollow", "none")
    set_in(b, "Base Color", (0.004, 0.003, 0.003, 1.0))
    set_in(b, "Roughness", 1.0)
    set_in(b, "Specular IOR Level", 0.0)
    return mat


# ---- shapes -----------------------------------------------------------------
def link(obj):
    bpy.context.scene.collection.objects.link(obj)
    return obj


def lathe(name, pts, segments=160):
    """pts: (radius, height, material index) from the rim to the axis."""
    mesh = bpy.data.meshes.new(name)
    bm = bmesh.new()
    rings = []
    for (r, z, _m) in pts:
        if r <= 1e-7:
            rings.append([bm.verts.new((0.0, 0.0, z))])
        else:
            rings.append([bm.verts.new((r * math.cos(2 * math.pi * s / segments), r * math.sin(2 * math.pi * s / segments), z))
                          for s in range(segments)])
    for i in range(len(rings) - 1):
        a, b = rings[i], rings[i + 1]
        for s in range(segments):
            s2 = (s + 1) % segments
            f = bm.faces.new((a[s], a[s2], b[0]) if len(b) == 1 else (a[s], a[s2], b[s2], b[s]))
            f.material_index = pts[i + 1][2]
            f.smooth = True
    bm.to_mesh(mesh)
    bm.free()
    return link(bpy.data.objects.new(name, mesh))


def slab(name, w, h, d, bevel, mats, z=0.0, y=0.0, x=0.0, segments=5):
    """A box with rounded edges, standing on z."""
    bpy.ops.mesh.primitive_cube_add(size=1.0, location=(x, y, z + d / 2))
    o = bpy.context.active_object
    o.name = name
    o.scale = (w, h, d)
    bpy.ops.object.transform_apply(location=False, rotation=False, scale=True)
    m = o.modifiers.new("Round", "BEVEL")
    m.width = bevel
    m.segments = segments
    m.limit_method = "NONE"
    for f in o.data.polygons:
        f.use_smooth = True
    for mat in mats:
        o.data.materials.append(mat)
    return o


# ---- the room, the camera and the pictures ----------------------------------
ROOM = "church_meeting_room.hdr"


def room(w, h, px, target, energy=1.0, view=None, upright=True, lean=None, light_at=(-0.30, 0.30, 0.42), back_light=0.26):
    """upright: the piece stands on a wall before the player, else it lies flat.
    lean: how far the player's eye is from straight ahead, as (x, y) slopes."""
    scene = bpy.context.scene
    world = bpy.data.worlds.new("Room")
    scene.world = world
    world.use_nodes = True
    tree = world.node_tree
    back = tree.nodes["Background"]
    env = tree.nodes.new("ShaderNodeTexEnvironment")
    env.image = bpy.data.images.load(os.path.join(TEXTURES, ROOM), check_existing=True)
    coords = tree.nodes.new("ShaderNodeTexCoord")
    turn = tree.nodes.new("ShaderNodeMapping")
    turn.vector_type = "VECTOR"
    turn.inputs["Rotation"].default_value = (math.pi / 2 if upright else 0.0, 0.0, 0.9)
    tree.links.new(coords.outputs["Generated"], turn.inputs["Vector"])
    tree.links.new(turn.outputs["Vector"], env.inputs["Vector"])
    tree.links.new(env.outputs["Color"], back.inputs["Color"])
    back.inputs["Strength"].default_value = back_light
    data = bpy.data.lights.new("Lamp", "AREA")
    data.shape = "DISK"
    data.size = 0.085
    data.color = (1.0, 0.90, 0.77)
    data.energy = 1.8 * energy
    light = link(bpy.data.objects.new("Lamp", data))
    light.location = light_at
    track = light.constraints.new("TRACK_TO")
    track.target = target
    track.track_axis = "TRACK_NEGATIVE_Z"
    track.up_axis = "UP_Y"
    cam_data = bpy.data.cameras.new("Cam")
    cam = link(bpy.data.objects.new("Cam", cam_data))
    big = max(w, h)
    if lean is None:
        cam_data.type = "ORTHO"
        cam_data.ortho_scale = big
        cam.location = (0.0, 0.0, 0.5)
        if view is not None:  # looked at from the front, by this many radians
            cam.location = (0.0, -0.5 * math.sin(view), 0.5 * math.cos(view))
            cam.rotation_euler = (view, 0.0, 0.0)
    else:
        # The eye straight before the console, the picture taken off its axis,
        # as a wide photograph shows what stands at its side.
        cam_data.type = "PERSP"
        cam_data.sensor_width = 36.0
        cam_data.lens = 36.0 * EYE / big
        cam.location = (-lean[0] * EYE, -lean[1] * EYE, EYE)
        cam_data.shift_x = lean[0] * EYE / big
        cam_data.shift_y = lean[1] * EYE / big
        cam_data.clip_end = 10.0
    scene.camera = cam
    scene.render.engine = "CYCLES"
    scene.cycles.use_denoising = True
    scene.cycles.samples = SAMPLES
    scene.render.film_transparent = True
    scene.render.resolution_x = int(round(px * SCALE * w / big))
    scene.render.resolution_y = int(round(px * SCALE * h / big))
    scene.render.image_settings.file_format = "PNG"
    scene.render.image_settings.color_mode = "RGBA"
    scene.view_settings.view_transform = "Standard"
    use_gpu(scene)


def use_gpu(scene):
    if "--gpu" not in argv:
        return
    prefs = bpy.context.preferences.addons["cycles"].preferences
    for kind in ("OPTIX", "CUDA", "HIP", "METAL"):
        try:
            prefs.compute_device_type = kind
        except TypeError:
            continue
        prefs.get_devices()
        if any(d.type == kind for d in prefs.devices):
            for d in prefs.devices:
                d.use = d.type == kind
            scene.cycles.device = "GPU"
            return
    scene.cycles.device = "CPU"


def catcher():
    """The board the piece stands on, seen only where a shadow falls."""
    bpy.ops.mesh.primitive_plane_add(size=0.6, location=(0, 0, 0))
    p = bpy.context.active_object
    p.is_shadow_catcher = True
    return p


def write(name):
    bpy.context.scene.render.filepath = os.path.join(OUT, name + ".png")
    bpy.ops.render.render(write_still=True)
    print("rendered", name, flush=True)


def shoot(name, mask=True):
    last = os.path.join(OUT, name + ("-m" if tintable and mask else "-l") + ".png")
    if os.path.exists(last):  # a render that was cut short goes on here
        return
    write(name + "-l")
    if tintable:
        for socket in tintable:
            socket.default_value = (0, 0, 0, 1)
        write(name + "-d")
    if not (tintable and mask):
        return
    for mat in bpy.data.materials:
        if not mat.use_nodes:
            continue
        t = mat.node_tree
        glow = t.nodes.new("ShaderNodeEmission")
        glow.inputs["Color"].default_value = {"ring": (1, 0, 0, 1), "face": (0, 1, 0, 1)}.get(mat.get("role"), (0, 0, 0, 1))
        end = next(n for n in t.nodes if n.type == "OUTPUT_MATERIAL")
        t.links.new(glow.outputs["Emission"], end.inputs["Surface"])
    scene = bpy.context.scene
    for o in list(scene.objects):
        if o.type == "LIGHT" or getattr(o, "is_shadow_catcher", False):
            bpy.data.objects.remove(o)
    scene.world.node_tree.nodes["Background"].inputs["Strength"].default_value = 0.0
    scene.cycles.samples = 16
    scene.cycles.use_denoising = False
    scene.view_settings.view_transform = "Raw"
    write(name + "-m")


# ---- the pieces -------------------------------------------------------------
EYE = 1.0  # the player's eye from the board, in metres
# Slopes of the grid the knobs are rendered on, by column and row: the eye is
# before the middle of the page, a little above it.
LEAN_X = (-0.36, -0.18, 0.0, 0.18, 0.36)
LEAN_Y = (0.04, -0.09, -0.21, -0.33, -0.45)
IN, OUT_ = 0.021, 0.043  # the head's front above the board, pushed in and drawn
FRAME = 0.107  # the picture, twice the 53.5 mm of the control's own square


def neck(front):
    """The turned stem from the measured knob, scaled to a 45 mm head: from the
    board's far side up to the head's back. (radius, height)"""
    k = 0.0225 / 18.6
    side = [(0.0052, 0.0310), (0.0052, 0.0190), (0.0056, 0.0140), (0.0066, 0.0100), (0.0084, 0.0075), (0.0110, 0.0058)]
    return [(r, front - d * k / 0.0012) for r, d in side]


def knob(kind, on, lean):
    front = OUT_ if on else IN
    R = 0.0225
    pts = [(r, z, 0) for r, z in neck(front)]
    if kind == "ivory":
        # One piece: a rounded edge and a face that is all but flat.
        back, edge = front - 0.0048, 0.0021
        pts += [(R * 0.80, back, 0)]
        for i in range(15):
            a = -math.pi / 2 + math.pi * i / 14
            pts.append((R - edge + edge * math.cos(a), back + edge + edge * math.sin(a), 0))
        top = back + 2 * edge
        for i in range(1, 25):
            k = i / 24.0
            pts.append(((R - edge) * (1.0 - k), top + 0.0011 * (1.0 - (1.0 - k) ** 2), 0))
        mats = [ivory("face")]
    else:
        # A dark head, rounded on its outside; its lip ends in a straight wall
        # round a disc that stands a little proud.
        seat, lip, low = 0.0188, front - 0.0010, front - 0.0062
        pts += [(R * 0.86, low - 0.0016, 0)]
        for i in range(19):
            a = -math.pi / 3 + (math.pi / 2 + math.pi / 3) * i / 18
            pts.append((R - 0.0032 + 0.0032 * math.cos(a), low + (lip - low) * max(-0.35, math.sin(a)), 0))
        pts += [(seat + 0.0001, lip, 0), (seat, lip - 0.0001, 0), (seat, lip - 0.0014, 0)]
        r, edge, top = seat - 0.00012, 0.0004, lip + 0.0006
        pts += [(r, lip - 0.0014, 1), (r, top - edge, 1)]
        for i in range(1, 7):
            a = math.pi / 2 * i / 6
            pts.append((r - edge + edge * math.cos(a), top - edge + edge * math.sin(a), 1))
        for i in range(1, 17):
            k = i / 16.0
            pts.append(((r - edge) * (1.0 - k), top + 0.0008 * (1.0 - (1.0 - k) ** 2), 1))
        mats = [lacquer("ring"), ivory("face")]
    # The head, pushed in, is in the middle of the picture, so a row of stops
    # is even; the board's hole is behind it as the eye sees it.
    at = (-lean[0] * IN / (1.0 - IN), -lean[1] * IN / (1.0 - IN))
    parts = [lathe("Knob", pts)]
    for m in mats:
        parts[0].data.materials.append(m)
    collar = [(0.0168, 0.0, 0), (0.0168, 0.0016, 0)]
    for i in range(1, 13):
        a = math.pi * i / 12
        collar.append((0.0143 + 0.0025 * math.cos(a), 0.0016 + 0.0020 * math.sin(a), 0))
    collar.append((0.0118, 0.0006, 0))
    ring = lathe("Collar", collar)
    ring.data.materials.append(ivory("none") if kind == "ivory" else lacquer("none"))
    cloth = lathe("Felt", [(0.0118, 0.0010, 0), (0.0106, 0.0022, 0), (0.0094, 0.0024, 0), (0.0086, 0.0016, 0), (0.0084, 0.0003, 0)])
    cloth.data.materials.append(felt("ring" if kind == "ivory" else "none"))
    hole = lathe("Hole", [(0.0120, 0.0003, 0), (0.0, 0.0003, 0)])
    hole.data.materials.append(hollow())
    parts += [ring, cloth, hole]
    for p in parts:
        p.location.x, p.location.y = at
    parts[0].rotation_euler.z = 0.7 * seed
    c = catcher()
    room(FRAME, FRAME, 384, c, lean=lean)


def tab(on):
    # A square key of bone in a dark frame, with an enamel strip along its
    # top. On, the lamp behind it shows through.
    frame = slab("Frame", 0.0232, 0.0232, 0.0022, 0.0008, [dark()])
    z = 0.0006 if on else 0.0018
    slab("Face", 0.0212, 0.0164, 0.0030, 0.0009, [ivory("face", 0.16 if on else 0.0, tone=(1.0, 0.94, 0.80) if on else (0.86, 0.83, 0.76), satin=True)],
         z=z, y=-0.0024)
    slab("Strip", 0.0212, 0.0044, 0.0030, 0.0008, [lacquer("ring", satin=True)], z=z, y=0.0084)
    catcher()
    room(0.0245, 0.0245, 256, frame)


def tablet(on):
    # A tilting tablet: its foot stands out when off, goes in when on.
    frame = slab("Bed", 0.0352, 0.0212, 0.0012, 0.0006, [dark()])
    pivot = link(bpy.data.objects.new("Pivot", None))
    face = slab("Face", 0.0336, 0.0166, 0.0034, 0.0011, [ivory("face", 0.14 if on else 0.0, tone=(1.0, 0.94, 0.80) if on else (0.86, 0.83, 0.76), satin=True)],
                y=-0.0016)
    strip = slab("Strip", 0.0336, 0.0030, 0.0034, 0.0008, [lacquer("ring", satin=True)], y=0.0084)
    for o in (face, strip):
        o.parent = pivot
    pivot.location.z = 0.0034
    pivot.rotation_euler.x = math.radians(-9.0 if on else 11.0)
    catcher()
    room(0.0366, 0.0366 * 44 / 72, 288, frame)


def piston(on):
    r = 0.0072
    ring = [(0.0094, -0.002, 0), (0.0094, 0.0016, 0), (0.0090, 0.0022, 0), (0.0080, 0.0022, 0), (0.0076, 0.0016, 0), (0.0076, -0.004, 0)]
    o = lathe("Ring", ring)
    o.data.materials.append(brass())
    h = 0.0024 if on else 0.0058
    pts = [(r, -0.004, 0), (r, h - 0.0012, 0)]
    for i in range(9):
        a = math.pi / 2 * i / 8
        pts.append((r - 0.0012 + 0.0012 * math.cos(a), h - 0.0012 + 0.0012 * math.sin(a), 0))
    for i in range(1, 13):
        k = i / 12.0
        pts.append(((r - 0.0012) * (1 - k), h - 0.0005 * math.sin(math.pi / 2 * k), 0))
    f = lathe("Button", pts)
    f.data.materials.append(ivory("face", 0.22 if on else 0.0))
    catcher()
    room(0.0212, 0.0212, 160, o)


def natural(on):
    # The visible front of a key; the sharps lie over its upper part.
    w, h = 0.0235, 0.0235 * 32 / 12
    bed = slab("Bed", w * 1.2, h * 1.2, 0.001, 0.0001, [dark()], z=-0.012)
    o = slab("Key", w - 0.0011, h * 1.25, 0.010, 0.0012, [ivory("none", tone=(1.0, 0.95, 0.90), shade=1.25)], z=-0.0058, y=h * 0.125 + 0.0002)
    # Its neighbours, which shade it when it goes down.
    for x in (-w, w):
        slab("Next", w - 0.0011, h * 1.25, 0.010, 0.0012, [ivory("none", tone=(1.0, 0.95, 0.90), shade=1.25)], z=-0.0058, y=h * 0.125 + 0.0002, x=x)
    if on:
        o.location.z -= 0.0062
        o.rotation_euler.x = math.radians(4.0)
    room(w, h, 512, bed, 1.35, upright=False, back_light=0.36)


def sharp(on, pedal=False):
    w, h = 0.0118, 0.0118 * 19 / 6
    if pedal:
        h = w * 18 / 7
    o = slab("Sharp", w * 0.86, h * 1.18, 0.012, 0.0022, [ebony()], z=0.0, y=h * 0.10)
    o.data.vertices[0].co.x *= 1.0
    if on:
        o.location.z -= 0.0072
        o.rotation_euler.x = math.radians(3.0)
    c = catcher()
    c.location.z = -0.001
    room(w, h, 304, c, 1.0, upright=False)


def pedal_natural(on):
    w, h = 0.0235, 0.0235 * 40 / 7
    # The boards under it are the page's own; only its shadow falls on them.
    bed = catcher()
    bed.location.z = -0.024
    o = slab("Key", w * 0.80, h * 0.985, 0.020, 0.0040, [oak(0.62)], z=-0.014)
    if on:
        o.location.z -= 0.0100
        o.rotation_euler.x = math.radians(-1.5)
    room(w, h, 512, bed, 1.0, upright=False)


def shoe(stage):
    # Seen from the bench: closed, the toe is up; open, it lies forward.
    w, h = 0.046, 0.061
    plate = slab("Plate", w * 0.97, h * 0.97, 0.002, 0.0015, [dark()], z=-0.006)
    pivot = link(bpy.data.objects.new("Pivot", None))
    parts = [slab("Shoe", w * 0.80, h * 0.86, 0.0045, 0.0030, [brass()])]
    tread = rubber()
    parts.append(slab("Tread", w * 0.72, h * 0.78, 0.0016, 0.0012, [tread], z=0.0040))
    for i in range(9):
        parts.append(slab("Rib", w * 0.68, 0.0021, 0.0016, 0.0006, [tread], z=0.0054, y=(i - 4) * h * 0.082, segments=3))
    for p in parts:
        p.parent = pivot
    pivot.location.z = 0.006
    pivot.rotation_euler.x = math.radians(26.0 - 50.0 * stage / 17.0)
    room(w, h, 244, plate, 1.3, upright=False)


def wanted(name):
    return not ONLY or name in ONLY


AT = [tuple(int(d) for d in a) for a in arg("--at", "").split(",") if a]  # "00,24": columns and rows
for kind in ("ivory", "ringed"):
    if wanted(kind):
        for row in range(5):
            for column in range(5):
                if AT and (column, row) not in AT:
                    continue
                for on in (False, True):
                    seed = 1.0 + column + 5 * row
                    fresh()
                    knob(kind, on, (LEAN_X[column], LEAN_Y[row]))
                    shoot("%s-%d%d-%s" % (kind, column, row, "on" if on else "off"))
for piece, build in (("tab", tab), ("tablet", tablet), ("piston", piston)):
    if wanted(piece):
        for v in range(VARIANTS if piece != "piston" else 1):
            for on in (False, True):
                seed = 1.0 + v
                fresh()
                build(on)
                shoot("%s-%d-%s" % (piece, v, "on" if on else "off"))
for piece, build, n in (("natural", natural, 3), ("sharp", sharp, 2), ("pedalnatural", pedal_natural, 3),
                        ("pedalsharp", lambda on: sharp(on, True), 2)):
    if wanted(piece):
        for v in range(n):
            for on in (False, True):
                seed = 1.0 + v
                fresh()
                build(on)
                shoot("%s-%d-%s" % (piece, v, "on" if on else "off"))
if wanted("shoe"):
    for s in range(18):
        seed = 1.0
        fresh()
        shoe(s)
        shoot("shoe-%02d" % s)
