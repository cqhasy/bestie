"""Authoring tool. Run Blender on a new file with --python-exit-code 1 --python this_file -- OUTPUT.blend [CLOSED.png] [OPEN.png]."""
import json
import math
from pathlib import Path
import sys

import bpy
from mathutils import Matrix, Vector


def aim(obj, target):
    obj.rotation_euler = (Vector(target) - obj.location).to_track_quat('-Z', 'Y').to_euler()


def linear(channel):
    return channel / 12.92 if channel <= .04045 else ((channel + .055) / 1.055) ** 2.4


def material(label, color, emissive):
    mat = bpy.data.materials.new(label)
    rgb = [linear(int(color[i:i+2], 16) / 255) for i in (1, 3, 5)]
    mat.diffuse_color = (*rgb, 1)
    mat.use_nodes = True
    bsdf = mat.node_tree.nodes.get('Principled BSDF')
    bsdf.inputs['Base Color'].default_value = mat.diffuse_color
    bsdf.inputs['Roughness'].default_value = .47
    bsdf.inputs['Specular IOR Level'].default_value = .28
    if emissive:
        bsdf.inputs['Emission Color'].default_value = mat.diffuse_color
        bsdf.inputs['Emission Strength'].default_value = 2.2
    return mat


def build(mesh):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    avatar = bpy.data.collections.new('LAN / Character')
    studio = bpy.data.collections.new('Studio / Preview only')
    scene.collection.children.link(avatar)
    scene.collection.children.link(studio)
    arm = bpy.data.armatures.new('LAN • 6 joints')
    rig = bpy.data.objects.new('LAN Rig', arm)
    avatar.objects.link(rig)
    rig.show_in_front = True
    rig['profile'] = mesh['format']
    rig['preview'] = '1 ball | 38 left ear | 56 right ear | 74–134 flutter | 152 ball'
    bpy.context.view_layer.objects.active = rig
    rig.select_set(True)
    bpy.ops.object.mode_set(mode='EDIT')
    for name, source in mesh['bones'].items():
        bone = arm.edit_bones.new(name)
        bone.head = source['pivot']
        # Ear bone Y follows the shared tangent. Other local axes match model space.
        length = {'root': .38, 'body': .53, 'ear.L': .24, 'ear.R': .24}.get(name, .13)
        bone.tail = bone.head + length * Vector(source.get('axis', (0, 1, 0)))
        bone.use_deform = name != 'root'
        if 'parent' in source:
            bone.parent = arm.edit_bones[source['parent']]
    bpy.ops.object.mode_set(mode='OBJECT')
    for bone in arm.bones:
        bone.color.palette = ('THEME04' if bone.name == 'root' else 'THEME03' if bone.name.startswith('ear.')
                              else 'THEME02' if bone.name.startswith('eye.') else 'THEME09')
    for source in mesh['parts']:
        m = bpy.data.meshes.new(source['name'])
        m.from_pydata(source['vertices'], [], source['triangles'])
        m.update()
        for face in m.polygons:
            face.use_smooth = not source.get('flat', False)
        m.materials.append(material(source['name'], source['color'], source.get('emission', 0)))
        obj = bpy.data.objects.new(source['name'], m)
        avatar.objects.link(obj)
        obj.parent = rig
        g = obj.vertex_groups.new(name=source['bone'])
        g.add(list(range(len(m.vertices))), 1.0, 'REPLACE')
        mod = obj.modifiers.new('LAN rig skin', 'ARMATURE')
        mod.object = rig

    for p in rig.pose.bones:
        p.rotation_mode = 'YXZ'
    ears = {name: math.radians(mesh['bones'][name]['openDegrees']) for name in ('ear.L', 'ear.R')}
    for name, angle in ears.items():
        ear = rig.pose.bones[name]
        hinge = ear.constraints.new('LIMIT_ROTATION')
        hinge.name = 'Ear hinge • Y only'
        hinge.owner_space = 'LOCAL'
        hinge.use_limit_x = hinge.use_limit_y = hinge.use_limit_z = hinge.use_transform_limit = True
        hinge.min_y, hinge.max_y = min(0., angle), max(0., angle)
    for frame, row in {
        1: {}, 18: {}, 22: {'blink': 1}, 25: {},
        38: {'ear.L': 1}, 50: {}, 56: {'ear.R': 1}, 67: {},
        74: {'flutter': .45}, 80: {'flutter': .98}, 92: {'flutter': .45},
        98: {'flutter': .98}, 110: {'flutter': .45}, 116: {'flutter': .98},
        128: {'flutter': .45}, 134: {'flutter': .98}, 152: {},
    }.items():
        key_pose(rig, frame, row, ears)
    rig.animation_data.action.name = 'LAN | ball · independent hinges · flutter · fold'
    for frame, label in [(1, 'BALL'), (22, 'BLINK'), (38, 'LEFT'), (56, 'RIGHT'),
                         (74, 'FLUTTER'), (152, 'BALL')]:
        scene.timeline_markers.new(label, frame=frame)
    scene.frame_end = 152
    scene.render.fps = 30

    data = bpy.data.cameras.new('Orthographic portrait')
    camera = bpy.data.objects.new(data.name, data)
    studio.objects.link(camera)
    camera.location = (3.8, -7, 1.13)
    aim(camera, (0, 0, .38))
    data.type = 'ORTHO'
    data.ortho_scale = 3.25
    scene.camera = camera
    for label, position, power, size in (
        ('Key', (-3, -4, 5), 290, 4.5), ('Fill', (4, -3, 1), 120, 4), ('Rim', (1, 2, 4), 175, 3),
    ):
        data = bpy.data.lights.new(label, 'AREA')
        obj = bpy.data.objects.new(label, data)
        studio.objects.link(obj)
        obj.location = position
        aim(obj, (0, 0, 0))
        data.energy = power
        data.shape = 'DISK'
        data.size = size
    world = bpy.data.worlds.new('Studio ambient')
    world.use_nodes = True
    world.node_tree.nodes['Background'].inputs[0].default_value = (.56, .62, .49, 1)
    world.node_tree.nodes['Background'].inputs[1].default_value = .37
    scene.world = world
    scene.view_settings.view_transform = 'Standard'
    scene.render.engine = 'CYCLES'
    scene.cycles.samples = 24
    scene.cycles.use_denoising = True
    scene.render.film_transparent = True
    scene.render.resolution_x = scene.render.resolution_y = 640
    scene.render.resolution_percentage = 100
    scene.frame_set(1)
    for screen in bpy.data.screens:
        for area in screen.areas:
            if area.type == 'VIEW_3D':
                view = area.spaces.active
                view.region_3d.view_rotation = camera.rotation_euler.to_quaternion()
                view.region_3d.view_distance = 3.25
                view.region_3d.view_perspective = 'ORTHO'
                view.shading.color_type = 'MATERIAL'
                view.shading.show_cavity = True
                view.overlay.show_overlays = False
    return scene, rig


def key_pose(rig, frame, row, ears):
    root, body = (rig.pose.bones[name] for name in ('root', 'body'))
    s = row.get('squash', 0)
    root.location.z = row.get('lift', 0)
    root.scale = (1 - s*.5, 1 - s*.5, 1 + s)
    body.rotation_euler = tuple(math.radians(row.get(k, 0)) for k in ('pitch', 'roll', 'yaw'))
    for name, angle in ears.items():
        ear = rig.pose.bones[name]
        ear.rotation_euler.y = angle * row.get(name, row.get('flutter', 0))
        ear.keyframe_insert(data_path='rotation_euler', frame=frame, group=name)
    for name in ('eye.L', 'eye.R'):
        p = rig.pose.bones[name]
        gaze = Matrix.Rotation(math.radians(row.get('lookX', 0)*5), 3, 'Z') @ Matrix.Rotation(math.radians(row.get('lookY', 0)*-4), 3, 'X')
        p.location = gaze @ p.bone.head_local - p.bone.head_local
        p.rotation_euler = gaze.to_euler('YXZ')
        p.scale.z = 1 - .89 * row.get('blink', 0)
        for property_name in ('location', 'rotation_euler', 'scale'):
            p.keyframe_insert(data_path=property_name, frame=frame, group=p.name)
    for p, fields in ((root, ('location', 'scale')), (body, ('rotation_euler',))):
        for field in fields:
            p.keyframe_insert(data_path=field, frame=frame, group=p.name)


def main():
    args = sys.argv[sys.argv.index('--') + 1:]
    output = Path(args[0]).resolve()
    mesh_path = Path(__file__).resolve().parents[1] / 'plugins/starter/assets/lan-mesh.json'
    model = json.loads(mesh_path.read_text(encoding='utf-8'))
    scene, rig = build(model)
    assert len(rig.data.bones) == 6
    scene.frame_set(38)
    assert rig.pose.bones['ear.L'].rotation_euler.y > 1 and abs(rig.pose.bones['ear.R'].rotation_euler.y) < .001
    scene.frame_set(56)
    assert rig.pose.bones['ear.R'].rotation_euler.y > 1 and abs(rig.pose.bones['ear.L'].rotation_euler.y) < .001
    scene.frame_set(1)
    bpy.context.preferences.filepaths.save_version = 0
    bpy.ops.wm.save_as_mainfile(filepath=str(output))
    if len(args) > 1:
        scene.render.filepath = str(Path(args[1]).resolve())
        bpy.ops.render.render(write_still=True)
    if len(args) > 2:
        scene.frame_set(80)
        scene.render.filepath = str(Path(args[2]).resolve())
        bpy.ops.render.render(write_still=True)


if __name__ == '__main__':
    main()
