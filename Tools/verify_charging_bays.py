import unreal
level=unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
assert level.load_level('/Game/DigitalTwin/Factory')
actors=unreal.get_editor_subsystem(unreal.EditorActorSubsystem).get_all_level_actors()
pads=[a for a in actors if a.get_actor_label().startswith('FactoryZone_CHARGING') and '_DockPad' in a.get_actor_label()]
rails=[a for a in actors if a.get_actor_label().startswith('FactoryZone_CHARGING') and '_ContactRail' in a.get_actor_label()]
lights=[a for a in actors if a.get_actor_label().startswith('FactoryZone_CHARGING') and '_StatusLight' in a.get_actor_label()]
assert len(pads)==3 and len(rails)==6 and len(lights)==3
xs=sorted(a.get_actor_location().x for a in pads)
assert abs(xs[1]-xs[0]-500)<.1 and abs(xs[2]-xs[1]-500)<.1
red=unreal.load_asset('/Game/DigitalTwin/FactoryAssets/M_ChargingBusy')
assert red
for pad in pads:
    assert pad.static_mesh_component.get_material(0)!=red
unreal.log('THREE_CHARGING_BAYS_VERIFIED: 3 pads, 6 contacts, 3 lights, 5m spacing, red material ready')
