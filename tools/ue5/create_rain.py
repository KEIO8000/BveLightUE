"""Creates the material of the falling rain (/Game/BVE/Materials/M_BveRain), used by BveRain.cpp.

Run headless after create_materials.py:
  UnrealEditor-Cmd.exe <uproject> -run=pythonscript -script=<this file>

No particle system: the rain is one static mesh of thin quads made at run time (BveRain.cpp), and
this material moves every quad in the vertex shader. Each quad is a drop with a random place in a
box around the camera (UV1, UV2.x); the box wraps, so the drops stay put in the world while the
camera moves through them and fall by the offset the application passes each frame. The quad is
the drop's motion-blurred streak: from where the drop is to where it was a short exposure ago,
relative to the moving camera, turned to face the eye. So streaks are short and vertical while the
train stands and long and slanted when it moves.
"""
import unreal

MEL = unreal.MaterialEditingLibrary
EAL = unreal.EditorAssetLibrary
TOOLS = unreal.AssetToolsHelpers.get_asset_tools()
DIR = "/Game/BVE/Materials"
P = unreal.MaterialProperty


def expr(m, cls, x, y):
    return MEL.create_material_expression(m, cls, x, y)


def vparam(m, name, default, x, y):
    e = expr(m, unreal.MaterialExpressionVectorParameter, x, y)
    e.set_editor_property("parameter_name", name)
    e.set_editor_property("default_value", unreal.LinearColor(*default))
    return e


def custom(m, desc, out_type, names, code, x, y):
    c = expr(m, unreal.MaterialExpressionCustom, x, y)
    c.set_editor_property("output_type", out_type)
    c.set_editor_property("description", desc)
    ins = []
    for n in names:
        ci = unreal.CustomInput()
        ci.set_editor_property("input_name", n)
        ins.append(ci)
    c.set_editor_property("inputs", ins)
    c.set_editor_property("code", code)
    return c


# The drop and its streak, shared by the position and the fade (both run in the vertex shader).
# Box: size of the box (cm), w = share of the drops shown. Offset: where the box wraps (0..1).
# Streak: the streak (cm, from the drop back along its motion relative to the camera), w = opacity.
# Shape: x = no rain closer than this (cm; full at twice), y = one pixel (radians),
#        z = least half-width (pixels), w = half-width of a drop (cm).
COMMON = (
    "float3 seed = float3(UV1.x, UV1.y, UV2.x);\n"
    "float r = UV2.y;\n"
    "float3 rel = (frac(seed + Offset.xyz) - 0.5) * Box.xyz;\n"
    "float3 S = Streak.xyz * (0.75 + 0.5 * frac(r * 7.13));\n"
    "float3 mid = rel - 0.5 * S;\n"
    "float3 toEye = Eye - mid;\n"
    "float dist = max(length(toEye), 1.0);\n"
    "float px = Shape.z * dist * Shape.y;\n"
    "float w = max(Shape.w, px);\n"
)

WPO_CODE = COMMON + (
    "float3 side = cross(S, toEye);\n"
    "float sl = length(side);\n"
    "side = sl > 1e-3 ? side / sl : normalize(cross(float3(0, 0, 1), toEye) + float3(1e-3, 0, 0));\n"
    "float3 p = rel - S * UV0.y + side * w * (UV0.x * 2.0 - 1.0);\n"
    # drops beyond the share shown collapse onto the component's origin (no pixels)
    "return r < Box.w ? p - LP : -LP;\n"
)

FADE_CODE = COMMON + (
    "float fNear = saturate((dist - Shape.x) / Shape.x);\n"
    "float3 q = abs(rel) / (0.5 * Box.xyz);\n"
    "float fFar = saturate((1.0 - max(q.x, max(q.y, q.z))) / 0.3);\n"
    # thinner than a pixel: the streak is drawn a pixel wide and fainter (distant rain turns to haze)
    "float fWidth = sqrt(Shape.w / w);\n"
    # a long streak spreads the drop's light: fainter, but not to nothing
    "float fLen = clamp(30.0 / max(length(S), 1.0), 0.35, 1.0);\n"
    "return Streak.w * fNear * fFar * fWidth * fLen * (0.5 + frac(r * 13.7));\n"
)

PROFILE_CODE = (
    "float x = UV0.x * 2.0 - 1.0;\n"
    "float a = 1.0 - x * x;\n"
    "a *= a;\n"
    "float v = UV0.y;\n"
    "float e = saturate(v / 0.12) * saturate((1.0 - v) / 0.4);\n"
    "return saturate(a * e * Fade);\n"
)


def make_rain():
    name = "M_BveRain"
    path = DIR + "/" + name
    if EAL.does_asset_exist(path):
        EAL.delete_asset(path)
    m = TOOLS.create_asset(name, DIR, unreal.Material, unreal.MaterialFactoryNew())
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
    m.set_editor_property("two_sided", True)
    # After depth of field: composited by the temporal upscaler after its history, so thin fast
    # streaks are not smeared into ghosts; and the route's fog (a post-process before depth of
    # field) is not laid over rain that falls a few metres in front of the cab.
    m.set_editor_property("translucency_pass", unreal.MaterialTranslucencyPass.MTP_AFTER_DOF)

    wp = expr(m, unreal.MaterialExpressionWorldPosition, -1400, 0)
    wp.set_editor_property("world_position_shader_offset", unreal.WorldPositionIncludedOffsets.WPT_EXCLUDE_ALL_SHADER_OFFSETS)
    obj = expr(m, unreal.MaterialExpressionObjectPositionWS, -1400, 150)
    cam = expr(m, unreal.MaterialExpressionCameraPositionWS, -1400, 300)
    lp = expr(m, unreal.MaterialExpressionSubtract, -1150, 50)
    MEL.connect_material_expressions(wp, "", lp, "A")
    MEL.connect_material_expressions(obj, "", lp, "B")
    eye = expr(m, unreal.MaterialExpressionSubtract, -1150, 250)
    MEL.connect_material_expressions(cam, "", eye, "A")
    MEL.connect_material_expressions(obj, "", eye, "B")
    uvs = []
    for i in range(3):
        t = expr(m, unreal.MaterialExpressionTextureCoordinate, -1400, 450 + 120 * i)
        t.set_editor_property("coordinate_index", i)
        uvs.append(t)
    offset = vparam(m, "Offset", (0, 0, 0, 0), -1400, 850)
    box = vparam(m, "Box", (3000, 3000, 1400, 1), -1400, 1050)
    streak = vparam(m, "Streak", (0, 0, -20, 0.3), -1400, 1250)
    shape = vparam(m, "Shape", (250, 0.0005, 0.7, 0.1), -1400, 1450)

    names = ("LP", "Eye", "UV0", "UV1", "UV2", "Offset", "Box", "Streak", "Shape")
    srcs = (lp, eye, uvs[0], uvs[1], uvs[2], offset, box, streak, shape)
    wpo = custom(m, "BveRainPosition", unreal.CustomMaterialOutputType.CMOT_FLOAT3, names, WPO_CODE, -800, 0)
    fade = custom(m, "BveRainFade", unreal.CustomMaterialOutputType.CMOT_FLOAT1, names, FADE_CODE, -800, 600)
    # the parameters are float4 (w is used): their default output is only RGB, so take "RGBA"
    params = (offset, box, streak, shape)
    for n, s in zip(names, srcs):
        out = "RGBA" if s in params else ""
        MEL.connect_material_expressions(s, out, wpo, n)
        MEL.connect_material_expressions(s, out, fade, n)
    MEL.connect_material_property(wpo, "", P.MP_WORLD_POSITION_OFFSET)

    vi = expr(m, unreal.MaterialExpressionVertexInterpolator, -550, 600)
    unreal.log("[BveLightUE] rain: interpolator connected %s" % MEL.connect_material_expressions(fade, "", vi, "VS"))
    prof = custom(m, "BveRainProfile", unreal.CustomMaterialOutputType.CMOT_FLOAT1, ("UV0", "Fade"), PROFILE_CODE, -300, 600)
    MEL.connect_material_expressions(uvs[0], "", prof, "UV0")
    unreal.log("[BveLightUE] rain: fade connected %s" % MEL.connect_material_expressions(vi, "PS", prof, "Fade"))
    MEL.connect_material_property(prof, "", P.MP_OPACITY)

    # Colour: a drop shows the sky around it (refracted and reflected), so the streaks are about as
    # bright as the sky: faint in front of the sky, light in front of dark things, dark at night.
    # The sky light's capture holds the route's sky dome or the engine's sky, whichever is shown.
    sky = expr(m, unreal.MaterialExpressionSkyLightEnvMapSample, -800, -400)
    up = expr(m, unreal.MaterialExpressionConstant3Vector, -1100, -450)
    up.set_editor_property("constant", unreal.LinearColor(0, 0, 1, 0))
    rough = expr(m, unreal.MaterialExpressionConstant, -1100, -330)
    rough.set_editor_property("r", 1.0)
    MEL.connect_material_expressions(up, "", sky, "Direction")
    MEL.connect_material_expressions(rough, "", sky, "Roughness")
    light = vparam(m, "Light", (1, 1, 1, 0), -800, -250)  # rgb: gain on the sky's colour; a: a floor
    col = custom(m, "BveRainColor", unreal.CustomMaterialOutputType.CMOT_FLOAT3, ("Sky", "Light"),
                 "return Sky * Light.rgb + Light.a;\n", -500, -350)
    MEL.connect_material_expressions(sky, "", col, "Sky")
    MEL.connect_material_expressions(light, "RGBA", col, "Light")
    MEL.connect_material_property(col, "", P.MP_EMISSIVE_COLOR)

    MEL.recompile_material(m)
    EAL.save_asset(path, only_if_is_dirty=False)
    unreal.log("[BveLightUE] material " + name)


make_rain()
unreal.log("[BveLightUE] rain materials done")
