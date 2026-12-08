"""Restore two noncolliding pallet outlines per inbound bay and compact zone border."""
import unreal

level = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
editor = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
assert level.load_level('/Game/DigitalTwin/Factory')
existing = editor.get_all_level_actors()
for actor in existing:
    label = actor.get_actor_label()
    if label.startswith('FactoryZone_INBOUND_Boundary') or (
            label.startswith('FactoryZone_INBOUND_') and label.endswith('_Edge')):
        assert editor.destroy_actor(actor), label

floor_actor = next(actor for actor in editor.get_all_level_actors()
                   if actor.get_actor_label() == 'Factory_Floor')
origin, extent = floor_actor.get_actor_bounds(False)
floor_z = origin.z + extent.z
zone_x = origin.x - 3700
zone_y = origin.y - extent.y + 1300
cube = unreal.load_asset('/Engine/BasicShapes/Cube')
yellow = unreal.load_asset('/Game/DigitalTwin/FactoryAssets/M_Yellow')

def line(label, x, y, z, size_x, size_y):
    actor = editor.spawn_actor_from_class(unreal.StaticMeshActor, unreal.Vector(x, y, z))
    actor.set_actor_label('FactoryZone_' + label)
    actor.set_folder_path('Factory/Zones')
    actor.tags = [unreal.Name('FactoryZoneLayout')]
    component = actor.static_mesh_component
    component.set_static_mesh(cube)
    component.set_material(0, yellow)
    component.set_collision_profile_name('NoCollision')
    actor.set_actor_scale3d(unreal.Vector(size_x / 100, size_y / 100, .02))

line_y = zone_y - 400
for side in (-1, 1):
    line('INBOUND_Boundary', zone_x, line_y + side * 300, floor_z + 1, 6000, 5)
    line('INBOUND_Boundary', zone_x + side * 3000, line_y, floor_z + 1, 5, 600)
for bay in range(6):
    bay_x = zone_x + (bay - 2.5) * 1000
    for cell in range(2):
        cell_x = bay_x + (-250 if cell == 0 else 250)
        for side in (-1, 1):
            label = 'INBOUND_%02d_%02d_Edge' % (bay + 1, cell + 1)
            line(label, cell_x + side * 85, line_y, floor_z + 2, 5, 180)
            line(label, cell_x, line_y + side * 90, floor_z + 2, 170, 5)
assert level.save_current_level()
print('Restored compact inbound lines: 52, collision NoCollision')
