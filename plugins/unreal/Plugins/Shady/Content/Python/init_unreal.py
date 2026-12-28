# Shady Bridge for Unreal Engine. Builds a Blueprint in /Game/Shady for every shader that Shady sends.
import glob
import hashlib
import json
import os
import shutil
import time

import unreal

PROJECT = unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_dir()).rstrip("/")
HELLO = {"protocol": 2, "engine": "Unreal", "name": os.path.basename(PROJECT), "path": PROJECT,
         "version": unreal.SystemLibrary.get_engine_version().split("-")[0]}
# The mailbox shared with Shady.
BOX = os.path.join(os.path.expanduser("~"), ".shady", "bridge", "unreal-" + hashlib.md5(PROJECT.encode()).hexdigest())
SHADERS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "Shaders")
MEL = unreal.MaterialEditingLibrary
ASSETS = unreal.EditorAssetLibrary


class Graph:
    """Adds nodes to one material."""

    def __init__(self, material, info, code):
        self.material, self.info, self.code = material, info, code
        self.shared = []  # inputs that every Custom node gets
        self.assign = ""

    def node(self, kind, **properties):
        node = MEL.create_material_expression(self.material, getattr(unreal, "MaterialExpression" + kind))
        for name, value in properties.items():
            node.set_editor_property(name, value)
        return node

    def custom(self, size, code, outputs={}, **inputs):
        # Unreal writes defines into the shader as they are. That puts the functions right into the
        # material, so it needs no shader folder and no C++.
        define = unreal.CustomDefine()
        define.set_editor_property("define_name", "SHADY_CODE")
        define.set_editor_property("define_value", "1\n" + self.code)
        inputs = [(name, value if isinstance(value, tuple) else (value, "")) for name, value in inputs.items()] + self.shared
        pins = []
        for name, _ in inputs:
            pin = unreal.CustomInput()
            pin.set_editor_property("input_name", name)
            pins.append(pin)
        extra = []
        for name, count in outputs.items():
            pin = unreal.CustomOutput()
            pin.set_editor_property("output_name", name)
            pin.set_editor_property("output_type", getattr(unreal.CustomMaterialOutputType, "CMOT_FLOAT%d" % count))
            extra.append(pin)
        node = self.node("Custom", additional_outputs=extra, code=self.assign + code, additional_defines=[define], inputs=pins,
                         output_type=getattr(unreal.CustomMaterialOutputType, "CMOT_FLOAT%d" % size))
        for name, (source, output) in inputs:
            if not MEL.connect_material_expressions(source, output, node, name):
                raise RuntimeError("cannot connect " + name)
        return node

    def chain(self, source, node, pin=""):
        if not MEL.connect_material_expressions(source, "", node, pin):
            raise RuntimeError("cannot connect a node")
        return node

    def add_shared(self, textures):
        """User parameters and textures: globals in the code, set at the start of every node."""
        for p in self.info["parameters"]:
            value = p["value"]
            if p["components"] == 1:
                source = (self.node("ScalarParameter", parameter_name=p["label"], default_value=value[0], group="Shader",
                                    slider_min=p["min"], slider_max=p["max"]), "")
            else:
                node = self.node("VectorParameter", parameter_name=p["label"], default_value=unreal.LinearColor(*value), group="Shader")
                source = (node, "RGBA")
            swizzle = {1: "", 2: ".xy", 3: ".xyz", 4: ""}[p["components"]]
            self.shared.append(("In" + p["name"], source))
            self.assign += "%s = %s(In%s%s);\n" % (p["name"], p["type"], p["name"], swizzle)
        for name, texture in textures.items():
            linear = not texture.get_editor_property("srgb")
            kind = unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR if linear else unreal.MaterialSamplerType.SAMPLERTYPE_COLOR
            node = self.node("TextureObjectParameter", parameter_name=name.strip("_"), texture=texture, sampler_type=kind, group="Shader")
            self.shared.append(("In" + name, (node, "")))
            self.assign += "%s = In%s; %sSampler = In%sSampler;\n" % ((name,) * 4)


def import_file(path, folder, name):
    task = unreal.AssetImportTask()
    for key, value in dict(filename=path, destination_path=folder, destination_name=name, automated=True,
                           replace_existing=True, save=False).items():
        task.set_editor_property(key, value)
    unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
    return unreal.load_asset(folder + "/" + name)


def make_asset(folder, name, kind, factory):
    path = folder + "/" + name
    if ASSETS.does_asset_exist(path):
        return unreal.load_asset(path)
    return unreal.AssetToolsHelpers.get_asset_tools().create_asset(name, folder, kind, factory)


def make_material(folder, name):
    material = make_asset(folder, name, unreal.Material, unreal.MaterialFactoryNew())
    MEL.delete_all_material_expressions(material)
    return material


def finish(material, folder):
    """Compiles it, and returns an instance that has every parameter set, ready to be changed in the details panel."""
    MEL.layout_material_expressions(material)
    MEL.recompile_material(material)
    instance = make_asset(folder, "MI_" + material.get_name()[2:], unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    MEL.clear_all_material_instance_parameters(instance)
    MEL.set_material_instance_parent(instance, material)
    for kind in ("scalar", "vector", "texture"):
        for name in getattr(MEL, "get_%s_parameter_names" % kind)(material):
            value = getattr(MEL, "get_material_default_%s_parameter_value" % kind)(material, name)
            getattr(MEL, "set_material_instance_%s_parameter_value" % kind)(instance, name, value)
    MEL.update_material_instance(instance)
    return instance


def build_surface(info, folder, textures, code):
    name = info["name"]
    material = make_material(folder, "M_" + name)
    blend = {"Opaque": unreal.BlendMode.BLEND_OPAQUE, "Alpha": unreal.BlendMode.BLEND_TRANSLUCENT,
             "Additive": unreal.BlendMode.BLEND_ADDITIVE}[info["blend"]]
    for key, value in dict(shading_model=unreal.MaterialShadingModel.MSM_DEFAULT_LIT if info["lit"] else unreal.MaterialShadingModel.MSM_UNLIT, blend_mode=blend,
                           two_sided=info["cull"] == "None").items():
        material.set_editor_property(key, value)
    MEL.set_base_material_usage(material, unreal.MaterialUsage.MATUSAGE_INSTANCED_STATIC_MESHES)
    g = Graph(material, info, code)
    g.add_shared(textures)

    scalar = lambda label, value: g.node("ScalarParameter", parameter_name=label, default_value=value)
    index = g.node("PerInstanceCustomData", data_index=0) if info["instances"] else g.node("Constant", r=0.0)
    position, uv = g.node("LocalPosition"), g.node("TextureCoordinate")
    to_local = g.node("Transform", transform_source_type=unreal.MaterialVectorCoordTransformSource.TRANSFORMSOURCE_WORLD,
                      transform_type=unreal.MaterialVectorCoordTransform.TRANSFORM_LOCAL)
    normal = g.chain(g.node("VertexNormalWS"), to_local)
    vertex = dict(Id=index, Position=position, Normal=normal, UV=uv, Extrude=scalar("ExtrudeAmount", info["extrude"]),
                  Scale=scalar("Scale", info["scale"]), Time=g.node("Time"))
    if info["instances"]:
        vertex.update(Count=scalar("InstanceCount", info["count"]), Spread=scalar("InstanceSpread", info["spread"]))
        instance = "ShadyInstance Inst = ShadyNext(uint(Id + 0.5), uint(Count + 0.5), 0u, Time, 0.0, Spread, Extrude, (ShadyInstance)0);\n"
    else:
        instance = "ShadyInstance Inst = (ShadyInstance)0; Inst.positionScale.w = 1.0; Inst.colorExtrude = float4(1.0, 1.0, 1.0, Extrude);\n"
    # Shady is Y-up in metres, Unreal is Z-up in centimetres.
    instance += ("float3 NewNormal;\n"
                 "float3 P = ShadyDisplace(Position.xzy / 100.0, normalize(Normal.xzy), UV, uint(Id + 0.5), Inst.colorExtrude.w, Time, NewNormal);\n")

    def to_world(source):
        return g.chain(source, g.node("Transform", transform_source_type=unreal.MaterialVectorCoordTransformSource.TRANSFORMSOURCE_LOCAL,
                                      transform_type=unreal.MaterialVectorCoordTransform.TRANSFORM_WORLD))

    offset = g.custom(3, instance + "return (P * Inst.positionScale.w * Scale + Inst.positionScale.xyz).xzy * 100.0 - Position;", **vertex)
    MEL.connect_material_property(to_world(offset), "", unreal.MaterialProperty.MP_WORLD_POSITION_OFFSET)

    # Worked out per vertex, then interpolated.
    interpolate = lambda source: g.chain(source, g.node("VertexInterpolator"))
    world_normal = interpolate(to_world(g.custom(3, instance + "return NewNormal.xzy;", **vertex)))
    tint = interpolate(g.custom(3, instance + "return Inst.colorExtrude.rgb;", **vertex))
    surface = dict(Id=interpolate(index), Position=interpolate(position), World=g.node("WorldPosition"), NormalWS=world_normal,
                   View=g.node("CameraVectorWS"), UV=uv, Tint=tint, Time=vertex["Time"],
                   Base=(g.node("VectorParameter", parameter_name="BaseColor", default_value=unreal.LinearColor(*info["color"])), "RGBA"))
    albedo = "float3 Albedo = Tint * Base.rgb * SampleMain(UV).rgb;\n"
    arguments = "(Position.xzy / 100.0, World.xzy / 100.0, NormalWS.xzy, View.xzy, UV, Albedo, uint(Id + 0.5), Time);\n"
    if info["lit"]:
        material.set_editor_property("tangent_space_normal", False)
        material.set_editor_property("translucency_lighting_mode", unreal.TranslucencyLightingMode.TLM_SURFACE_PER_PIXEL_LIGHTING)
        pixel = g.custom(3, albedo + "NormalWS *= Side;\nShadyMaterial M = ShadyLight" + arguments +
                         "OutColor = ShadyToWorking(M.color);\nOutNormal = normalize(M.normal).xzy;\nOutMetallic = M.metallic;\n"
                         "OutRoughness = M.roughness;\nOutAlpha = M.alpha;\nreturn ShadyToWorking(M.emission);",
                         outputs=dict(OutColor=3, OutNormal=3, OutMetallic=1, OutRoughness=1, OutAlpha=1),
                         Side=g.node("TwoSidedSign"), **surface)
        for output, target in dict(OutColor="BASE_COLOR", OutNormal="NORMAL", OutMetallic="METALLIC", OutRoughness="ROUGHNESS").items():
            if not MEL.connect_material_property(pixel, output, getattr(unreal.MaterialProperty, "MP_" + target)):
                raise RuntimeError("cannot connect " + output)
        rgb = g.chain(pixel, g.node("ComponentMask", r=True, g=True, b=True, a=False))
        alpha = (pixel, "OutAlpha")
    else:
        pixel = g.custom(4, albedo + "float4 Result = ShadyShade" + arguments + "return float4(ShadyToWorking(Result.rgb), Result.a);", **surface)
        rgb = g.chain(pixel, g.node("ComponentMask", r=True, g=True, b=True, a=False))
        alpha = (g.chain(pixel, g.node("ComponentMask", r=False, g=False, b=False, a=True)), "")
    # Unreal scales everything by the view's exposure. Undone here, so that 1 is as bright as in Shady. The lights keep it.
    steady = g.node("EyeAdaptationInverse")
    for source, pin in zip((rgb, scalar("IgnoreExposure", 1.0)), MEL.get_material_expression_input_names(steady)):
        g.chain(source, steady, pin)
    MEL.connect_material_property(steady, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    if info["blend"] != "Opaque":
        MEL.connect_material_property(*alpha, unreal.MaterialProperty.MP_OPACITY)
    return finish(material, folder)


def build_post(info, folder, textures, code):
    material = make_material(folder, "M_" + info["name"] + "_Post")
    material.set_editor_property("material_domain", unreal.MaterialDomain.MD_POST_PROCESS)
    material.set_editor_property("blendable_location", unreal.BlendableLocation.BL_SCENE_COLOR_BEFORE_BLOOM)
    g = Graph(material, info, "#define SHADY_POST 1\n" + code)
    g.add_shared(textures)
    # Color and Depth are not used by name, but Unreal leaves the textures out unless they are connected.
    color = g.node("SceneTexture", scene_texture_id=unreal.SceneTextureId.PPI_POST_PROCESS_INPUT0)
    depth = g.node("SceneTexture", scene_texture_id=unreal.SceneTextureId.PPI_SCENE_DEPTH)
    code = "ShadyExposure = lerp(1.0, Exposure, IgnoreExposure);\nreturn ShadyToWorking(PostProcess(UV, Texel, Time)) / ShadyExposure;"
    result = g.custom(3, code, Exposure=g.node("EyeAdaptation"),
                      IgnoreExposure=g.node("ScalarParameter", parameter_name="IgnoreExposure", default_value=1.0), Color=(color, "Color"), Depth=(depth, "Color"),
                      UV=(g.node("ScreenPosition"), "ViewportUV"), Texel=(color, "InvSize"), Time=g.node("Time"))
    MEL.connect_material_property(result, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    return finish(material, folder)


MESHES = (unreal.StaticMeshComponent, unreal.InstancedStaticMeshComponent)


def component(blueprint, kind, name):
    """The Blueprint's component of exactly this class, added if it is missing."""
    subobjects = unreal.get_engine_subsystem(unreal.SubobjectDataSubsystem)
    library = unreal.SubobjectDataBlueprintFunctionLibrary
    handles = subobjects.k2_gather_subobject_data_for_blueprint(blueprint)
    for handle in handles:
        found = library.get_object(library.get_data(handle))
        if type(found) is kind:
            return found
        if kind in MESHES and type(found) in MESHES:  # sent the other way before
            subobjects.delete_subobject(handles[0], handle, blueprint)
    handle, problem = subobjects.add_new_subobject(
        unreal.AddNewSubobjectParams(parent_handle=handles[0], new_class=kind, blueprint_context=blueprint))
    subobjects.rename_subobject(handle, unreal.Text(name))
    return library.get_object(library.get_data(handle))


def build_blueprint(info, folder, mesh, material, post):
    factory = unreal.BlueprintFactory()
    factory.set_editor_property("parent_class", unreal.Actor)
    blueprint = make_asset(folder, "BP_" + info["name"], unreal.Blueprint, factory)
    shape = component(blueprint, MESHES[info["instances"]], "Instances" if info["instances"] else "Mesh")
    shape.set_editor_property("static_mesh", mesh)
    shape.set_editor_property("override_materials", [material])
    # ponytail: a guess at how far DisplaceVertex goes. Too small, and the object is taken to be hidden behind itself.
    shape.set_editor_property("bounds_scale", 3.0 * max(1.0, abs(info["scale"])) + 6.0 * abs(info["extrude"]))
    if info["instances"]:
        shape.set_editor_property("num_custom_data_floats", 1)
        # The material moves the instances, and Unreal cannot know how far.
        shape.set_editor_property("bounds_scale", 1000.0)
        # Distance fields and ray tracing would see all of them in one place, darkening the ground there.
        shape.set_editor_property("affect_distance_field_lighting", False)
        shape.set_editor_property("visible_in_ray_tracing", False)
        shape.set_collision_enabled(unreal.CollisionEnabled.NO_COLLISION)
        if shape.get_instance_count() != info["count"]:
            shape.clear_instances()
            shape.add_instances([unreal.Transform()] * info["count"], False)
            for i in range(info["count"]):
                shape.set_custom_data_value(i, 0, float(i))
    volume = component(blueprint, unreal.PostProcessComponent, "Post") if post else None
    if volume:
        settings = volume.get_editor_property("settings")
        blendables = unreal.WeightedBlendables()
        blendables.set_editor_property("array", [unreal.WeightedBlendable(1.0, post)])
        settings.set_editor_property("weighted_blendables", blendables)
        volume.set_editor_property("settings", settings)
    unreal.BlueprintEditorLibrary.compile_blueprint(blueprint)
    return blueprint


def build(source):
    with open(os.path.join(source, "shady.json"), encoding="utf-8") as file:
        info = json.load(file)
    version = info["version"]
    with open(os.path.join(source, info["name"] + ".ush"), encoding="utf-8") as file:
        code = file.read()
    folder = "/Game/Shady/" + info["name"]
    blueprint_path = folder + "/BP_" + info["name"]
    if ASSETS.does_asset_exist(blueprint_path) and ASSETS.get_metadata_tag(unreal.load_asset(blueprint_path), "ShadyVersion") == version:
        return blueprint_path + " is up to date."
    with unreal.ScopedSlowTask(4, "Shady: building " + info["name"]) as progress:
        progress.make_dialog()
        progress.enter_progress_frame(1)
        textures = {}
        for t in info["textures"]:
            if t["file"]:
                texture = import_file(os.path.join(source, t["file"]), folder, "T_" + info["name"] + "_" + t["name"].strip("_"))
            else:
                texture = unreal.load_asset("/Engine/EngineResources/WhiteSquareTexture")
            if t["file"]:
                if t["linear"]:  # exact values, for data
                    texture.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_VECTOR_DISPLACEMENTMAP)
                texture.set_editor_property("srgb", not t["linear"])
            textures[t["name"]] = texture
        mesh = import_file(os.path.join(source, info["name"] + ".obj"), folder, "SM_" + info["name"])
        progress.enter_progress_frame(1)
        material = build_surface(info, folder, textures, code)
        progress.enter_progress_frame(1)
        post = build_post(info, folder, textures, code) if info["post"] else None
        progress.enter_progress_frame(1)
        blueprint = build_blueprint(info, folder, mesh, material, post)
        ASSETS.set_metadata_tag(blueprint, "ShadyVersion", version)
        ASSETS.save_directory(folder, only_if_is_dirty=True, recursive=True)
    ASSETS.sync_browser_to_objects([blueprint_path])
    message = "%s is ready. Drag it into a level." % blueprint_path
    if info["state"] and info["instances"]:
        message += " It shows the first frame only, because it cannot keep values between frames in Unreal."
    return message


def write_json(path, value):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path + ".tmp", "w", encoding="utf-8") as file:
        json.dump(value, file)
    os.replace(path + ".tmp", path)


def receive(name):
    """Takes a shader out of the inbox, builds it, and tells Shady how that went."""
    source = os.path.join(SHADERS, name)
    shutil.rmtree(source, ignore_errors=True)
    shutil.copytree(os.path.join(BOX, "inbox", name), source)
    shutil.rmtree(os.path.join(BOX, "inbox", name))
    try:
        ok, message = True, build(source)
    except Exception as problem:
        ok, message = False, "could not build %s: %s" % (name, problem)
    (unreal.log if ok else unreal.log_error)("Shady: " + message)
    write_json(os.path.join(BOX, "outbox", name + ".json"), {"ok": ok, "message": message})


next_check = 0.0
busy = False  # building shows a progress dialog, and that runs tick again


def tick(_):
    global next_check, busy
    if time.monotonic() < next_check:
        return
    next_check = time.monotonic() + 0.5
    write_json(os.path.join(BOX, "project.json"), HELLO)  # its age tells Shady that the editor is open
    if busy or unreal.AssetRegistryHelpers.get_asset_registry().is_loading_assets():
        return
    busy = True
    try:
        for manifest in glob.glob(os.path.join(BOX, "inbox", "*", "shady.json")):
            receive(os.path.basename(os.path.dirname(manifest)))
    finally:
        busy = False


def goodbye():
    try:
        os.remove(os.path.join(BOX, "project.json"))
    except OSError:
        pass


unreal.register_slate_post_tick_callback(tick)
unreal.register_python_shutdown_callback(goodbye)
