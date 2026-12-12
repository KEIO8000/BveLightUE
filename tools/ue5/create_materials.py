"""Creates the parent materials of the run-time scene loader (/Game/BVE/Materials/M_Bve_*).

Run inside the editor, or headless:
  UnrealEditor-Cmd.exe <uproject> -run=pythonscript -script=<this file>

The application never compiles shaders for a route: every BVE material becomes an instance of
one of these, with the texture and colours as parameters (docs/U1_DESIGN.md 2.7).
"""
import math

import unreal

TONE_COUNT = 64  # samples of the tone table (BveTone::Count in BveToneCurve.h)
MEL = unreal.MaterialEditingLibrary
EAL = unreal.EditorAssetLibrary
TOOLS = unreal.AssetToolsHelpers.get_asset_tools()
DIR = "/Game/BVE/Materials"
WHITE = unreal.load_asset("/Engine/EngineResources/WhiteSquareTexture")
P = unreal.MaterialProperty


def expr(m, cls, x, y):
    return MEL.create_material_expression(m, cls, x, y)


def multiply(m, a, a_out, b, b_out, x, y):
    e = expr(m, unreal.MaterialExpressionMultiply, x, y)
    MEL.connect_material_expressions(a, a_out, e, "A")
    MEL.connect_material_expressions(b, b_out, e, "B")
    return e


def constant(m, value, x, y):
    e = expr(m, unreal.MaterialExpressionConstant, x, y)
    e.set_editor_property("r", value)
    return e


def make_params():
    """MPC_Bve: values every material reads, set once a frame by the scene actor.
    InvExposure: how far the camera is closed against its setting for the dark (1 in a tunnel or at
    night, the daylight gain by day). The game draws a surface without lighting, and the glow of a
    material, as a colour on the screen: whatever the exposure, it looks the same. Scene values
    times InvExposure do that here (stage 2, 2026-11-30: daylight is many times brighter than the
    lamps of the route, and the exposure follows what the camera sees)."""
    name = "MPC_Bve"
    path = DIR + "/" + name
    # Kept when it exists (the materials that use it are deleted and made again below, but while
    # they exist the collection cannot be deleted - and its parameters keep their ids this way).
    mpc = unreal.load_asset(path) if EAL.does_asset_exist(path) else None
    if mpc is None:
        mpc = TOOLS.create_asset(name, DIR, unreal.MaterialParameterCollection, unreal.MaterialParameterCollectionFactoryNew())
    have = [str(q.get_editor_property("parameter_name")) for q in mpc.get_editor_property("scalar_parameters")]
    if "InvExposure" not in have:
        p = unreal.CollectionScalarParameter()
        p.set_editor_property("parameter_name", "InvExposure")
        p.set_editor_property("default_value", 1.0)
        mpc.set_editor_property("scalar_parameters", list(mpc.get_editor_property("scalar_parameters")) + [p])
        EAL.save_asset(path, only_if_is_dirty=False)
    unreal.log("[BveLightUE] parameter collection %s (%d scalar)" % (name, len(mpc.get_editor_property("scalar_parameters"))))
    return mpc


MPC = make_params()


def inv_exposure(m, x, y):
    """InvExposure of MPC_Bve raised to the material's ExposureFollow (1 = looks the same at every
    exposure, like the game; 0 = a fixed brightness in the scene: dim by day, glaring in the dark)."""
    cp = expr(m, unreal.MaterialExpressionCollectionParameter, x, y)
    cp.set_editor_property("collection", MPC)
    cp.set_editor_property("parameter_name", "InvExposure")
    follow = expr(m, unreal.MaterialExpressionScalarParameter, x, y + 150)
    follow.set_editor_property("parameter_name", "ExposureFollow")
    follow.set_editor_property("default_value", 1.0)
    pw = expr(m, unreal.MaterialExpressionPower, x + 200, y)
    MEL.connect_material_expressions(cp, "", pw, "Base")
    MEL.connect_material_expressions(follow, "", pw, "Exp")
    return pw


def connect(a, a_out, b, b_in):
    """Connects two nodes; a pin that is not there is an error, not a silent gap in the graph."""
    if not MEL.connect_material_expressions(a, a_out, b, b_in):
        raise RuntimeError("could not connect %s.%s to %s.%s" % (a.get_name(), a_out, b.get_name(), b_in))


def fade_coverage(m, x, y):
    """How far an object that is fading in has come: 0 (not there) .. 1 (all there). For the fade twins
    (make(..., fade=True); docs/EDGE_FADE.md).

    An instance's custom data 0. A mesh component that is no instance has none: there the node gives its default,
    the parameter "Coverage", which is bound to the component's custom primitive data 0 - so one twin serves the
    instances of a group and the components of moving objects alike. (Custom primitive data that was never
    set reads 0, not the parameter's default: the application sets it whenever it puts the twin on a component.)

    Only the picture fades. For ray tracing and for the capture of the bounced light's surface cache (both take
    the "ray traced" side of the quality switch) the object is all there from the start - a half dissolved wall
    must not be captured as a wall with holes - and so it is in the shadow pass: it casts its whole shadow while
    it fades in, far away."""
    param = expr(m, unreal.MaterialExpressionScalarParameter, x, y)
    param.set_editor_property("parameter_name", "Coverage")
    param.set_editor_property("default_value", 1.0)
    param.set_editor_property("use_custom_primitive_data", True)
    param.set_editor_property("primitive_data_index", 0)
    inst = expr(m, unreal.MaterialExpressionPerInstanceCustomData, x + 250, y)
    inst.set_editor_property("data_index", 0)
    connect(param, "", inst, "DefaultValue")
    one = constant(m, 1.0, x + 250, y + 150)
    rt = expr(m, unreal.MaterialExpressionRayTracingQualitySwitch, x + 500, y)
    connect(inst, "", rt, "Normal")
    connect(one, "", rt, "RayTraced")
    shadow = expr(m, unreal.MaterialExpressionShadowReplace, x + 750, y)
    connect(rt, "", shadow, "Default")
    connect(one, "", shadow, "Shadow")
    return shadow


def make(lit, blend, two_sided, fade=False):
    """One parent material. fade: its fade twin (M_Bve_..._Fade), which objects are drawn with while they fade in
    at the far end of what the game draws (docs/EDGE_FADE.md) - the same graph, with the coverage worked in:
    an opaque or cut-out surface is dithered by it (an opaque material cannot be: both become masked, with the
    engine's dithered opacity mask), a blended one is multiplied by it."""
    name = "M_Bve_%s_%s%s%s" % ("Lit" if lit else "Unlit", blend, "_2S" if two_sided else "", "_Fade" if fade else "")
    path = DIR + "/" + name
    if EAL.does_asset_exist(path):
        EAL.delete_asset(path)
    m = TOOLS.create_asset(name, DIR, unreal.Material, unreal.MaterialFactoryNew())
    inv = inv_exposure(m, -700, 1500)

    tex = expr(m, unreal.MaterialExpressionTextureSampleParameter2D, -700, 0)
    tex.set_editor_property("parameter_name", "Tex")
    tex.set_editor_property("texture", WHITE)
    tint = expr(m, unreal.MaterialExpressionVectorParameter, -700, 300)
    tint.set_editor_property("parameter_name", "Tint")
    tint.set_editor_property("default_value", unreal.LinearColor(1, 1, 1, 1))
    emis = expr(m, unreal.MaterialExpressionVectorParameter, -700, 600)
    emis.set_editor_property("parameter_name", "EmissiveTint")
    emis.set_editor_property("default_value", unreal.LinearColor(0, 0, 0, 1))

    color = multiply(m, tex, "RGB", tint, "", -350, 0)
    alpha = multiply(m, tex, "A", tint, "A", -350, 300)
    cover = fade_coverage(m, -1800, 1900) if fade else None
    if fade and blend in ("Translucent", "Additive"):
        # A blended surface fades in by its alpha: whatever takes the alpha below - the opacity, the reflections
        # of a lit translucent surface, the brightness of an additive one - takes alpha times the coverage.
        alpha = multiply(m, alpha, "", cover, "", -200, 300)

    if lit:
        MEL.connect_material_property(color, "", P.MP_BASE_COLOR)
        # Bump from the texture's own brightness (a trial, off by default: BumpScale = 0; -BlBump=).
        # No normal map and no tangents are needed: the slope of the brightness across the pixel
        # tilts the normal (Mikkelsen, "Bump mapping unparametrized surfaces on the GPU"). BumpScale
        # is the height, in centimetres, between black and white. What is painted into a texture
        # (shade, lettering) becomes relief as well - that is the weakness of the method.
        bump = expr(m, unreal.MaterialExpressionScalarParameter, -700, 1100)
        bump.set_editor_property("parameter_name", "BumpScale")
        bump.set_editor_property("default_value", 0.0)
        wpos = expr(m, unreal.MaterialExpressionWorldPosition, -700, 1200)
        vnrm = expr(m, unreal.MaterialExpressionVertexNormalWS, -700, 1300)
        bc = expr(m, unreal.MaterialExpressionCustom, -350, 1150)
        bc.set_editor_property("output_type", unreal.CustomMaterialOutputType.CMOT_FLOAT3)
        bc.set_editor_property("description", "BveBump")
        bins = []
        for n in ("Color", "WP", "N", "Scale"):
            ci = unreal.CustomInput()
            ci.set_editor_property("input_name", n)
            bins.append(ci)
        bc.set_editor_property("inputs", bins)
        bc.set_editor_property("code",
            "float3 n = normalize(N);\n"
            "if (Scale <= 0.0) return n;\n"
            "float h = dot(Color.rgb, float3(0.3, 0.59, 0.11));\n"
            "float3 sx = ddx(WP), sy = ddy(WP);\n"
            "float dhx = ddx(h), dhy = ddy(h);\n"
            "float3 r1 = cross(sy, n), r2 = cross(n, sx);\n"
            "float det = dot(sx, r1);\n"
            "float3 grad = sign(det) * (dhx * r1 + dhy * r2);\n"
            "return normalize(abs(det) * n - Scale * grad);\n")
        MEL.connect_material_expressions(tex, "RGB", bc, "Color")
        MEL.connect_material_expressions(wpos, "", bc, "WP")
        MEL.connect_material_expressions(vnrm, "", bc, "N")
        MEL.connect_material_expressions(bump, "", bc, "Scale")
        m.set_editor_property("tangent_space_normal", False)
        MEL.connect_material_property(bc, "", P.MP_NORMAL)
        # Emissive: the texture times EmissiveTint (the game's ambient floor, glow of materials), plus,
        # for textures a lamp is painted into (HotGlow > 0), their nearly white texels by themselves.
        hot = expr(m, unreal.MaterialExpressionScalarParameter, -700, 700)
        hot.set_editor_property("parameter_name", "HotGlow")
        hot.set_editor_property("default_value", 0.0)
        # EmissiveDisplay: the material's own glow as the route's author set it - a colour on the
        # screen, so it follows the exposure (Inv). EmissiveTint (the floor, rule glows) and the
        # painted lamps are light of the dark part of the world and do not.
        emisd = expr(m, unreal.MaterialExpressionVectorParameter, -700, 850)
        emisd.set_editor_property("parameter_name", "EmissiveDisplay")
        emisd.set_editor_property("default_value", unreal.LinearColor(0, 0, 0, 1))
        ec = expr(m, unreal.MaterialExpressionCustom, -350, 600)
        ec.set_editor_property("output_type", unreal.CustomMaterialOutputType.CMOT_FLOAT3)
        ec.set_editor_property("description", "BveEmissive")
        eins = []
        for n in ("Color", "E", "G", "ED", "Inv"):
            ci = unreal.CustomInput()
            ci.set_editor_property("input_name", n)
            eins.append(ci)
        ec.set_editor_property("inputs", eins)
        ec.set_editor_property("code",
            "float3 c = Color.rgb;\n"
            "float l = dot(c, float3(0.3, 0.59, 0.11));\n"
            "float h = saturate((l - 0.75) * 4.0);\n"
            "return c * (E.rgb + ED.rgb * Inv) + c * (h * h * G);\n")
        MEL.connect_material_expressions(tex, "RGB", ec, "Color")
        MEL.connect_material_expressions(emis, "", ec, "E")
        MEL.connect_material_expressions(hot, "", ec, "G")
        MEL.connect_material_expressions(emisd, "", ec, "ED")
        MEL.connect_material_expressions(inv, "", ec, "Inv")
        MEL.connect_material_property(ec, "", P.MP_EMISSIVE_COLOR)
        MEL.connect_material_property(constant(m, 0.85, -350, 800), "", P.MP_ROUGHNESS)
        # No highlights by default, like the game (it never enables specular). With the engine's
        # usual 0.2-0.5 the dark textures of a track bed, seen at the flat angle of the track ahead,
        # drown in a smooth colourless sheen of every lamp and of the sky (dark ballast came out
        # light grey).
        spec = expr(m, unreal.MaterialExpressionScalarParameter, -350, 900)
        spec.set_editor_property("parameter_name", "Specular")
        spec.set_editor_property("default_value", 0.0)
        if blend == "Translucent":
            # Reflections on a translucent surface are not scaled by its opacity: without this,
            # the fully transparent parts of a texture (the gaps of a truss) show a milky sheen.
            MEL.connect_material_property(multiply(m, spec, "", alpha, "", -100, 900), "", P.MP_SPECULAR)
        else:
            MEL.connect_material_property(spec, "", P.MP_SPECULAR)
    else:
        m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
        # drawn as it is by the game: the same on the screen at every exposure
        shown = multiply(m, color, "", inv, "", -200, 150)
        if blend == "Additive":
            MEL.connect_material_property(multiply(m, shown, "", alpha, "", -100, 0), "", P.MP_EMISSIVE_COLOR)
        else:
            MEL.connect_material_property(shown, "", P.MP_EMISSIVE_COLOR)

    if blend == "Masked" or (fade and blend == "Opaque"):
        m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
        m.set_editor_property("opacity_mask_clip_value", 0.5)
        if fade:
            # The engine's dithered opacity mask draws a pixel where  mask - clip + 0.83 * noise - 0.5 >= 0  (blue
            # noise, 0 .. 1, another pattern every frame, which the temporal anti-aliasing blends into an even
            # fade).
            # With the clip value 0.5 a mask of 0.17 draws nothing and a mask of 1 everything, evenly in between:
            # the coverage goes onto 0.17 .. 1. Where the plain material draws nothing (a cut-out's alpha below
            # 0.5, as it clips) the mask is 0. The passes that do not dither - ray tracing, the shadow depth -
            # draw where the mask reaches the clip value, and the coverage is 1 for them (fade_coverage): there
            # the twin draws exactly what the plain material does.
            m.set_editor_property("dither_opacity_mask", True)
            mask = expr(m, unreal.MaterialExpressionCustom, -100, 450)
            mask.set_editor_property("output_type", unreal.CustomMaterialOutputType.CMOT_FLOAT1)
            mask.set_editor_property("description", "BveFadeMask")
            mins = []
            for n in ("Alpha", "Cover"):
                ci = unreal.CustomInput()
                ci.set_editor_property("input_name", n)
                mins.append(ci)
            mask.set_editor_property("inputs", mins)
            mask.set_editor_property("code", "return (Alpha >= 0.5 ? 1.0 : 0.0) * lerp(0.17, 1.0, saturate(Cover));")
            if blend == "Masked":
                connect(alpha, "", mask, "Alpha")
            else:
                connect(constant(m, 1.0, -350, 450), "", mask, "Alpha")  # opaque: all of it is drawn
            connect(cover, "", mask, "Cover")
            MEL.connect_material_property(mask, "", P.MP_OPACITY_MASK)
        else:
            MEL.connect_material_property(alpha, "", P.MP_OPACITY_MASK)
    elif blend == "Translucent":
        m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
        if lit:
            m.set_editor_property("translucency_lighting_mode", unreal.TranslucencyLightingMode.TLM_SURFACE)
        MEL.connect_material_property(alpha, "", P.MP_OPACITY)
    elif blend == "Additive":
        m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_ADDITIVE)

    m.set_editor_property("two_sided", two_sided)
    MEL.set_material_usage(m, unreal.MaterialUsage.MATUSAGE_INSTANCED_STATIC_MESHES)
    MEL.recompile_material(m)
    EAL.save_asset(path, only_if_is_dirty=False)
    unreal.log("[BveLightUE] material " + name)


for lit in (True, False):
    for blend in ("Opaque", "Masked", "Translucent", "Additive"):
        if lit and blend == "Additive":
            continue
        for two_sided in (False, True):
            make(lit, blend, two_sided)
            make(lit, blend, two_sided, fade=True)


def fog_custom(m, x, y):
    """The custom node that applies BVE's fog to a colour (inputs: Color, Depth, Fog, P, Cut, Sky, Dens, Amt, SkyLum, Mode, Dark, Amb, Thick, A0-A15, R, K).

    31 inputs: the engine's newer material translator takes 32 at most (MaterialIR.h)."""
    c = expr(m, unreal.MaterialExpressionCustom, x, y)
    c.set_editor_property("output_type", unreal.CustomMaterialOutputType.CMOT_FLOAT3)
    c.set_editor_property("description", "BveFog")
    inputs = []
    for n in ("Color", "Depth", "Fog", "P", "Cut", "Sky", "Dens", "Amt", "SkyLum", "Mode", "Dark", "Amb", "Thick") + tuple("A%d" % i for i in range(TONE_COUNT // 4)) + ("R", "K"):
        ci = unreal.CustomInput()
        ci.set_editor_property("input_name", n)
        inputs.append(ci)
    c.set_editor_property("inputs", inputs)
    c.set_editor_property("code",
        # Post-process: nothing beyond Cut (the sky dome fogs itself, in its own material; the engine's
        # sky is left as it is - what the sky shows is decided at its source, the sun and the moon).
        # Sky material: Cut < 0, and Sky = 1 / how much larger than in the game the dome is drawn.
        "if (Cut >= 0.0 && Depth.r > Cut) return Color.rgb;\n"
        "float d = Depth.r * Sky;\n"
        # beyond Cut lies the sky dome: the game fogs it by the distance it draws the dome at (Sky)
        "float x = abs(Dens) * d * 0.01;\n"   # depth is in cm, the density per metre; Dens < 0: squared
        "float lin = saturate((d - P.r) / max(P.g - P.r, 1.0));\n"
        "float ex = 1.0 - exp(Dens < 0.0 ? -x * x : -x);\n"
        "float f = (Dens != 0.0 ? ex : lin) * Amt;\n"   # Amt (FogParams.a): share of the fog that applies (0 only when the route has no fog)
        # Mode 1 (the engine's sky, docs/LIGHTING_REDESIGN.md 4.4): how much fog is the route's, what colour
        # it has is the atmosphere's - the sky in the direction looked at (SkyLum: the same table the sky
        # sphere shows, so what is far away fades into the sky behind it, at any hour and heading, and
        # goes dark with the sun when the route's background is black). Dark: 0 where the author made
        # the fog black (the tunnels), 1 for any light fog. Blended in scene values: this is light.
        # Thick (2026-12-02, the user: at sunset the fog dyed the whole scenery orange): the sky in the
        # direction looked at is the colour of thin haze over many kilometres. Fog that closes within a
        # few hundred metres - what most routes have, to hide where the drawing ends - is lit from all
        # sides: its colour is the light that falls into it, the sky as a whole and the sun without its
        # glare (Amb). Towards a low sun the sky's own colour is the brightest orange there is, and
        # everything beyond 300 m shone with it. Thick: 1 for such fog, 0 for haze of tens of kilometres.
        "if (Mode > 0.5) return lerp(Color.rgb, lerp(SkyLum, Amb, Thick) * Dark, f);\n"
        # The fog colour is a colour on the screen, so the pixel goes to the value the screen shows, is
        # blended there the way the game does it, and goes back. The post-process leaves a pixel without
        # fog as it is: nothing to blend, and the way there and back would cut off what is brighter than
        # the curve's top (the lamps, which need it for their glow).
        "if (Cut >= 0.0 && f <= 0.0) return Color.rgb;\n"
        # What the engine's tone curve shows (0..1) for scene colour times exposure (x): 64 samples,
        # uniform over log2(x) from R.r on, R.g samples a stop (Tone0..Tone15, ToneRange). The actor
        # works them out from the camera's Film settings (BveToneCurve.h; BveTone::FTable does the same
        # arithmetic as the lines below). Between samples: straight lines over log2(x); below the first:
        # a straight line to black, as in the engine's own table.
        "float TY[64] = {" + ", ".join("A%d.%s" % (i // 4, "rgba"[i % 4]) for i in range(TONE_COUNT)) + "};\n"
        "float X0 = exp2(R.r);\n"
        "float Top = TY[63];\n"
        "float Ex = max(P.b, 1e-30);\n"   # (the actor never sends 0; the floor only guards the division)
        "float3 o = Color.rgb;\n"
        "for (int ch = 0; ch < 3; ++ch) {\n"
        "  float dsp;\n"
        "  if (Cut < 0.0) {\n"
        # The sky (Cut < 0): its colour is what the game shows - a colour on the screen, not light. The
        # texture comes in decoded by the sRGB curve, so that curve gives the screen value back. It goes
        # the same way back as the fog, so the dome looks as the route's author painted it whatever the
        # tone curve does to bright colours (clouds used to wash out into a white sky).
        "    float c = saturate(Color[ch]);\n"
        "    dsp = c < 0.00313067 ? c * 12.92 : 1.055 * pow(c, 1.0 / 2.4) - 0.055;\n"
        "  } else {\n"
        "    float x = max(Color[ch] * Ex, 0.0);\n"
        "    if (x <= X0) dsp = TY[0] * (x / X0);\n"
        "    else {\n"
        "      float u = (log2(x) - R.r) * R.g;\n"
        "      if (u >= 63.0) dsp = Top;\n"
        "      else { int i = min((int)u, 62); dsp = lerp(TY[i], TY[i + 1], u - (float)i); }\n"
        "    }\n"
        "  }\n"
        "  float m = clamp(lerp(dsp, Fog[ch], f), 0.0, Top);\n"
        "  float y;\n"
        "  if (m <= TY[0]) y = TY[0] > 0.0 ? X0 * (m / TY[0]) : 0.0;\n"
        "  else {\n"
        # TY[lo] < m <= TY[hi] all the way: the first sample that reaches m ends up in hi, so the
        # division below is never by 0 (the table never falls, and may be flat at its ends)
        "    int lo = 0; int hi = 63;\n"
        "    for (int k = 0; k < 6; ++k) { int mid = (lo + hi) >> 1; if (TY[mid] < m) lo = mid; else hi = mid; }\n"
        "    y = exp2(R.r + ((float)lo + (m - TY[lo]) / (TY[hi] - TY[lo])) / R.g);\n"
        "  }\n"
        # The dome's white is a sunlit cloud, not a light source (BveSceneActor.h, DomeKneeX): above the
        # screen value K.r a straight line (screen value against log2 of x) from K.g to K.b at white.
        # The fog material gets K.r = 2: never reached.
        "  if (m > K.r) y = exp2(lerp(K.g, K.b, saturate((m - K.r) / max(1.0 - K.r, 1e-6))));\n"
        "  o[ch] = y / Ex;\n"
        "}\n"
        "return o;")
    # The tone table: 64 screen values in 16 vector parameters, and where they lie. The defaults are a
    # table without a film curve (the sRGB curve alone), only there until the actor sends its own.
    lin0 = 0.18 * 2.0 ** ((0.0 - 444.0 / 1023.0) * 14.0)
    log_lo = math.log2(0.18 * 2.0 ** ((1.0 / 31.0 - 444.0 / 1023.0) * 14.0) - lin0)
    log_hi = math.log2(0.18 * 2.0 ** ((1.0 - 444.0 / 1023.0) * 14.0) - lin0)
    def plain(i):
        v = min(2.0 ** (log_lo + (log_hi - log_lo) * i / (TONE_COUNT - 1)), 1.0)
        return v * 12.92 if v < 0.00313067 else 1.055 * v ** (1.0 / 2.4) - 0.055
    def connect(e, out, name):
        if not MEL.connect_material_expressions(e, out, c, name):
            raise RuntimeError("fog_custom: could not connect %s to %s" % (out, name))
    for i in range(TONE_COUNT // 4):
        t = expr(m, unreal.MaterialExpressionVectorParameter, x - 450, y + 1500 + 220 * i)
        t.set_editor_property("parameter_name", "Tone%d" % i)
        t.set_editor_property("default_value", unreal.LinearColor(plain(4 * i), plain(4 * i + 1), plain(4 * i + 2), plain(4 * i + 3)))
        connect(t, "RGBA", "A%d" % i)
    r = expr(m, unreal.MaterialExpressionVectorParameter, x - 750, y + 1500)
    r.set_editor_property("parameter_name", "ToneRange")
    r.set_editor_property("default_value", unreal.LinearColor(log_lo, (TONE_COUNT - 1) / (log_hi - log_lo), 0, 0))
    connect(r, "RGBA", "R")
    k = expr(m, unreal.MaterialExpressionVectorParameter, x - 750, y + 1720)
    k.set_editor_property("parameter_name", "ToneCap")
    k.set_editor_property("default_value", unreal.LinearColor(2, 0, 0, 0))
    connect(k, "RGBA", "K")
    return c


def make_sky():
    """BVE's sky dome: unlit, flagged as sky so that the sky light's real-time capture sees it."""
    name = "M_Bve_Sky"
    path = DIR + "/" + name
    if EAL.does_asset_exist(path):
        EAL.delete_asset(path)
    m = TOOLS.create_asset(name, DIR, unreal.Material, unreal.MaterialFactoryNew())
    tex = expr(m, unreal.MaterialExpressionTextureSampleParameter2D, -700, 0)
    tex.set_editor_property("parameter_name", "Tex")
    tex.set_editor_property("texture", WHITE)
    tint = expr(m, unreal.MaterialExpressionVectorParameter, -700, 300)
    tint.set_editor_property("parameter_name", "Tint")
    tint.set_editor_property("default_value", unreal.LinearColor(1, 1, 1, 1))
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
    # The game fogs the dome like everything else, by the depth it draws it at: whiter towards the
    # horizon, clear overhead. A sky material writes no depth for the post-process to use, so the
    # dome applies the fog itself, from its own depth.
    c = fog_custom(m, -100, 0)
    MEL.connect_material_expressions(multiply(m, tex, "RGB", tint, "", -350, 0), "", c, "Color")
    depth = expr(m, unreal.MaterialExpressionPixelDepth, -700, 500)
    MEL.connect_material_expressions(depth, "", c, "Depth")
    fog = expr(m, unreal.MaterialExpressionVectorParameter, -700, 650)
    fog.set_editor_property("parameter_name", "FogColor")
    fog.set_editor_property("default_value", unreal.LinearColor(1, 1, 1, 1))
    MEL.connect_material_expressions(fog, "", c, "Fog")
    prm = expr(m, unreal.MaterialExpressionVectorParameter, -700, 900)
    prm.set_editor_property("parameter_name", "FogParams")
    prm.set_editor_property("default_value", unreal.LinearColor(0, 1.0e9, 1, 0))
    MEL.connect_material_expressions(prm, "", c, "P")
    MEL.connect_material_expressions(prm, "A", c, "Amt")
    cut = expr(m, unreal.MaterialExpressionConstant, -700, 1150)
    cut.set_editor_property("r", -1.0)
    MEL.connect_material_expressions(cut, "", c, "Cut")
    # (the dome is the route's picture: always the route's fog colour, mode 0)
    zero3 = expr(m, unreal.MaterialExpressionConstant3Vector, -700, 1200)
    zero3.set_editor_property("constant", unreal.LinearColor(0, 0, 0, 1))
    MEL.connect_material_expressions(zero3, "", c, "SkyLum")
    mode0 = expr(m, unreal.MaterialExpressionConstant, -700, 1215)
    mode0.set_editor_property("r", 0.0)
    MEL.connect_material_expressions(mode0, "", c, "Mode")
    dark1 = expr(m, unreal.MaterialExpressionConstant, -700, 1230)
    dark1.set_editor_property("r", 1.0)
    MEL.connect_material_expressions(dark1, "", c, "Dark")
    MEL.connect_material_expressions(zero3, "", c, "Amb")
    MEL.connect_material_expressions(mode0, "", c, "Thick")
    sky = expr(m, unreal.MaterialExpressionScalarParameter, -700, 1250)
    sky.set_editor_property("parameter_name", "SkyFog")  # 1 / scale of the dome
    sky.set_editor_property("default_value", 0.0)
    MEL.connect_material_expressions(sky, "", c, "Sky")
    dens = expr(m, unreal.MaterialExpressionScalarParameter, -700, 1400)
    dens.set_editor_property("parameter_name", "FogDensity")
    dens.set_editor_property("default_value", 0.0)
    MEL.connect_material_expressions(dens, "", c, "Dens")
    MEL.connect_material_property(c, "", P.MP_EMISSIVE_COLOR)
    m.set_editor_property("two_sided", True)
    m.set_editor_property("is_sky", True)
    MEL.set_material_usage(m, unreal.MaterialUsage.MATUSAGE_INSTANCED_STATIC_MESHES)
    MEL.recompile_material(m)
    EAL.save_asset(path, only_if_is_dirty=False)
    unreal.log("[BveLightUE] material " + name)


def make_fog():
    """BVE's fog as a post-process: linear between two distances, blended the way the game
    does it - in display (gamma) space - so that a route's fog looks as its author set it up."""
    name = "M_Bve_Fog"
    path = DIR + "/" + name
    if EAL.does_asset_exist(path):
        EAL.delete_asset(path)
    m = TOOLS.create_asset(name, DIR, unreal.Material, unreal.MaterialFactoryNew())
    m.set_editor_property("material_domain", unreal.MaterialDomain.MD_POST_PROCESS)
    loc = None
    for cand in ("BL_SCENE_COLOR_BEFORE_DOF", "BL_SCENE_COLOR_AFTER_DOF", "BL_SCENE_COLOR_BEFORE_BLOOM", "BL_BEFORE_TONEMAPPING"):
        loc = getattr(unreal.BlendableLocation, cand, None)
        if loc is not None:
            unreal.log("[BveLightUE] fog: blendable location " + cand)
            break
    if loc is not None:
        m.set_editor_property("blendable_location", loc)

    color = expr(m, unreal.MaterialExpressionSceneTexture, -700, 0)
    color.set_editor_property("scene_texture_id", unreal.SceneTextureId.PPI_POST_PROCESS_INPUT0)
    depth = expr(m, unreal.MaterialExpressionSceneTexture, -700, 250)
    depth.set_editor_property("scene_texture_id", unreal.SceneTextureId.PPI_SCENE_DEPTH)
    fog = expr(m, unreal.MaterialExpressionVectorParameter, -700, 500)
    fog.set_editor_property("parameter_name", "FogColor")
    fog.set_editor_property("default_value", unreal.LinearColor(1, 1, 1, 1))
    prm = expr(m, unreal.MaterialExpressionVectorParameter, -700, 750)
    prm.set_editor_property("parameter_name", "FogParams")  # start cm, end cm, display scale
    prm.set_editor_property("default_value", unreal.LinearColor(0, 1.0e9, 1, 1))

    c = fog_custom(m, -250, 200)
    MEL.connect_material_expressions(color, "Color", c, "Color")
    MEL.connect_material_expressions(depth, "Color", c, "Depth")
    MEL.connect_material_expressions(fog, "", c, "Fog")
    MEL.connect_material_expressions(prm, "", c, "P")
    unreal.log("[BveLightUE] fog: amount pin connected %s" % MEL.connect_material_expressions(prm, "A", c, "Amt"))
    cut = expr(m, unreal.MaterialExpressionScalarParameter, -700, 1000)
    cut.set_editor_property("parameter_name", "FogCut")  # no fog beyond this depth (cm): the sky dome
    cut.set_editor_property("default_value", 1.0e6)
    MEL.connect_material_expressions(cut, "", c, "Cut")
    one = expr(m, unreal.MaterialExpressionConstant, -700, 1150)
    one.set_editor_property("r", 1.0)
    MEL.connect_material_expressions(one, "", c, "Sky")
    # Mode 1: the fog's colour from the atmosphere, in the direction of the pixel (kept just above the
    # horizon, as the sky sphere does it: below the horizon the sky sphere shows the horizon too).
    cam = expr(m, unreal.MaterialExpressionCameraVectorWS, -1150, 1500)
    sd = expr(m, unreal.MaterialExpressionCustom, -950, 1500)
    sd.set_editor_property("output_type", unreal.CustomMaterialOutputType.CMOT_FLOAT3)
    sd.set_editor_property("description", "BveFogSkyDir")
    sci = unreal.CustomInput()
    sci.set_editor_property("input_name", "C")
    sd.set_editor_property("inputs", [sci])
    sd.set_editor_property("code", "float3 v = -C;\nreturn normalize(float3(v.x, v.y, max(v.z, 0.0015)));")
    MEL.connect_material_expressions(cam, "", sd, "C")
    lum = expr(m, unreal.MaterialExpressionSkyAtmosphereViewLuminance, -700, 1500)
    ok_dir = False
    for pin in ("WorldDirection", "World Direction", "Direction"):
        if MEL.connect_material_expressions(sd, "", lum, pin):
            ok_dir = True
            break
    unreal.log("[BveLightUE] fog: sky direction pin connected %s" % ok_dir)
    unreal.log("[BveLightUE] fog: sky colour pin connected %s" % MEL.connect_material_expressions(lum, "", c, "SkyLum"))
    mode = expr(m, unreal.MaterialExpressionScalarParameter, -700, 1650)
    mode.set_editor_property("parameter_name", "FogMode")  # 0: the route's colour, blended as on the game's screen; 1: the atmosphere's
    mode.set_editor_property("default_value", 0.0)
    MEL.connect_material_expressions(mode, "", c, "Mode")
    dark = expr(m, unreal.MaterialExpressionScalarParameter, -700, 1750)
    dark.set_editor_property("parameter_name", "FogDark")  # mode 1: 0 where the route's fog is black, 1 where it is light
    dark.set_editor_property("default_value", 1.0)
    MEL.connect_material_expressions(dark, "", c, "Dark")
    # Amb: the light that falls into thick fog - the mean of the sky (five directions of the same table:
    # straight up and 30 degrees up to the four sides) and the sun's light after the air, scattered to
    # all sides alike (1 / 4 pi).
    amb = expr(m, unreal.MaterialExpressionCustom, -450, 1900)
    amb.set_editor_property("output_type", unreal.CustomMaterialOutputType.CMOT_FLOAT3)
    amb.set_editor_property("description", "BveFogAmbient")
    amb_inputs = []
    for n in ("A0", "A1", "A2", "A3", "A4", "SunE"):
        ci = unreal.CustomInput()
        ci.set_editor_property("input_name", n)
        amb_inputs.append(ci)
    amb.set_editor_property("inputs", amb_inputs)
    amb.set_editor_property("code", "return (A0 + A1 + A2 + A3 + A4) * 0.2 + SunE * 0.0796;")
    dirs = ((0.0, 0.0, 1.0), (0.866, 0.0, 0.5), (-0.866, 0.0, 0.5), (0.0, 0.866, 0.5), (0.0, -0.866, 0.5))
    for i, d in enumerate(dirs):
        dv = expr(m, unreal.MaterialExpressionConstant3Vector, -1150, 1900 + 120 * i)
        dv.set_editor_property("constant", unreal.LinearColor(d[0], d[1], d[2], 1))
        al = expr(m, unreal.MaterialExpressionSkyAtmosphereViewLuminance, -900, 1900 + 120 * i)
        ok = False
        for pin in ("WorldDirection", "World Direction", "Direction"):
            if MEL.connect_material_expressions(dv, "", al, pin):
                ok = True
                break
        ok2 = MEL.connect_material_expressions(al, "", amb, "A%d" % i)
        unreal.log("[BveLightUE] fog: ambient sky %d direction %s colour %s" % (i, ok, ok2))
    sun_e = expr(m, unreal.MaterialExpressionSkyAtmosphereLightIlluminance, -900, 2550)
    unreal.log("[BveLightUE] fog: ambient sun pin connected %s" % MEL.connect_material_expressions(sun_e, "", amb, "SunE"))
    unreal.log("[BveLightUE] fog: ambient pin connected %s" % MEL.connect_material_expressions(amb, "", c, "Amb"))
    thick = expr(m, unreal.MaterialExpressionScalarParameter, -700, 1850)
    thick.set_editor_property("parameter_name", "FogThick")  # mode 1: 1 = the colour of thick fog (Amb), 0 = the sky's in that direction
    thick.set_editor_property("default_value", 1.0)
    MEL.connect_material_expressions(thick, "", c, "Thick")
    dens = expr(m, unreal.MaterialExpressionScalarParameter, -700, 1300)
    dens.set_editor_property("parameter_name", "FogDensity")  # 0: linear fog; > 0 exponential; < 0 exponential squared
    dens.set_editor_property("default_value", 0.0)
    MEL.connect_material_expressions(dens, "", c, "Dens")
    ok = [MEL.connect_material_expressions(color, "Color", c, "Color"), MEL.connect_material_expressions(depth, "Color", c, "Depth")]
    unreal.log("[BveLightUE] fog: scene texture pins connected %s" % ok)
    MEL.connect_material_property(c, "", P.MP_EMISSIVE_COLOR)
    MEL.recompile_material(m)
    EAL.save_asset(path, only_if_is_dirty=False)
    unreal.log("[BveLightUE] material " + name)


def make_engine_sky():
    """The engine's sky (Sky = engine), drawn by a sphere around the camera instead of by the atmosphere
    itself: the same sky colour (the atmosphere's own table, SkyAtmosphereViewLuminance), but below the
    horizon it shows the sky just above the horizon instead of the planet's ground. Where a route's model
    ends before the horizon the ground would be a dark band with the clouds' shadows on it; in BVE the dome's lower half is sky. The sun's and the moon's discs are added as the
    atmosphere would draw them. Flagged as sky: the sky light's real-time capture sees it too."""
    name = "M_Bve_EngineSky"
    path = DIR + "/" + name
    if EAL.does_asset_exist(path):
        EAL.delete_asset(path)
    m = TOOLS.create_asset(name, DIR, unreal.Material, unreal.MaterialFactoryNew())
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
    cam = expr(m, unreal.MaterialExpressionCameraVectorWS, -900, 0)
    d = expr(m, unreal.MaterialExpressionCustom, -650, 0)
    d.set_editor_property("output_type", unreal.CustomMaterialOutputType.CMOT_FLOAT3)
    d.set_editor_property("description", "BveSkyDir")
    ci = unreal.CustomInput()
    ci.set_editor_property("input_name", "C")
    d.set_editor_property("inputs", [ci])
    # the camera vector points at the camera; the view direction, kept just above the horizon
    d.set_editor_property("code", "float3 v = -C;\nreturn normalize(float3(v.x, v.y, max(v.z, 0.0015)));")
    MEL.connect_material_expressions(cam, "", d, "C")
    lum = expr(m, unreal.MaterialExpressionSkyAtmosphereViewLuminance, -400, 0)
    ok = False
    for pin in ("WorldDirection", "World Direction", "Direction"):
        if MEL.connect_material_expressions(d, "", lum, pin):
            ok = True
            break
    if not ok:
        unreal.log_error("[BveLightUE] could not connect the direction of SkyAtmosphereViewLuminance")
    sun = expr(m, unreal.MaterialExpressionSkyAtmosphereLightDiskLuminance, -400, 200)
    sun.set_editor_property("light_index", 0)
    moon = expr(m, unreal.MaterialExpressionSkyAtmosphereLightDiskLuminance, -400, 350)
    moon.set_editor_property("light_index", 1)
    # the discs only above the horizon: the disc node has no test for the planet, and after sunset a dim
    # sun would show in the sky that is drawn below the horizon
    discs = expr(m, unreal.MaterialExpressionAdd, -150, 250)
    MEL.connect_material_expressions(sun, "", discs, "A")
    MEL.connect_material_expressions(moon, "", discs, "B")
    above = expr(m, unreal.MaterialExpressionCustom, -400, 500)
    above.set_editor_property("output_type", unreal.CustomMaterialOutputType.CMOT_FLOAT1)
    above.set_editor_property("description", "BveAboveHorizon")
    ca = unreal.CustomInput()
    ca.set_editor_property("input_name", "C")
    above.set_editor_property("inputs", [ca])
    above.set_editor_property("code", "return saturate(-C.z * 500.0 + 0.5);")
    MEL.connect_material_expressions(cam, "", above, "C")
    masked = expr(m, unreal.MaterialExpressionMultiply, 0, 300)
    MEL.connect_material_expressions(discs, "", masked, "A")
    MEL.connect_material_expressions(above, "", masked, "B")
    add2 = expr(m, unreal.MaterialExpressionAdd, 150, 150)
    MEL.connect_material_expressions(lum, "", add2, "A")
    MEL.connect_material_expressions(masked, "", add2, "B")
    MEL.connect_material_property(add2, "", P.MP_EMISSIVE_COLOR)
    m.set_editor_property("two_sided", True)
    m.set_editor_property("is_sky", True)
    MEL.recompile_material(m)
    EAL.save_asset(path, only_if_is_dirty=False)
    unreal.log("[BveLightUE] material " + name)


make_sky()
make_fog()
make_engine_sky()
unreal.log("[BveLightUE] parent materials done")
