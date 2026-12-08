"""Remove obsolete floor paint and extra inbound labels from the Factory map.

Run with UnrealEditor-Cmd -run=pythonscript; this edits the map without PIE.
"""
import re
import unreal

level = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
assert level.load_level('/Game/DigitalTwin/Factory')
removed = []
for actor in actors.get_all_level_actors():
    label = actor.get_actor_label()
    obsolete = (
        label.startswith(('FactoryZone_INBOUND_Boundary_',
                          'FactoryZone_OUTBOUND_Boundary_',
                          'FactoryZone_CHARGING_Boundary_',
                          'FactoryZone_INBOUND_')) and label.endswith('_Edge')
        or label.startswith(('FactoryZone_OUTBOUND_BayEdge',
                             'FactoryZone_CHARGING_BayEdge'))
        or label.endswith('_DockArrow') and label.startswith('FactoryZone_CHARGING')
        or label.startswith(('Factory_LaneEdge', 'Factory_Receiving_Line'))
        or re.fullmatch(r'FactoryZone_\d\d-0[34]', label) is not None
    )
    if obsolete:
        assert actors.destroy_actor(actor), label
        removed.append(label)
assert level.save_current_level()
print('Removed floor-line and obsolete inbound actors:', len(removed))
