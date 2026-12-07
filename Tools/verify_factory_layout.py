import json
import unreal

level=unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
assert level.load_level('/Game/DigitalTwin/Factory')
actors=unreal.get_editor_subsystem(unreal.EditorActorSubsystem).get_all_level_actors()
signs=[a for a in actors if 'FactoryZoneLayout' in [str(t) for t in a.tags]
       and isinstance(a,unreal.TextRenderActor)]
assert len(signs)==40, len(signs)
labels={a.get_actor_label() for a in signs}
assert all('FactoryZone_INBOUND-%02d'%bay in labels for bay in range(1,7))
assert all('FactoryZone_%02d-%02d'%(bay,cell) in labels for bay in range(1,7) for cell in range(1,5))
assert not any('INSPECTION' in label or 'PRODUCTION' in label for label in labels)
assert len({(a.get_actor_location().x,a.get_actor_location().y,a.get_actor_location().z) for a in signs})==40
assert all(abs(a.get_actor_rotation().yaw-90)<.1 for a in signs)

# Check usable lanes with all 24 positions occupied (centimetres).
floor_actor=next(a for a in actors if a.get_actor_label()=='Factory_Floor')
origin,extent=floor_actor.get_actor_bounds(False)
cell_centres=[]
for bay in range(1,7):
    for cell in range(1,5):
        marker=next(a for a in signs if a.get_actor_label()=='FactoryZone_%02d-%02d'%(bay,cell))
        p=marker.get_actor_location()
        x=origin.x-3700+(bay-3.5)*1000+(-250 if cell%2 else 250)
        y=origin.y-extent.y+1300+(-400 if cell<=2 else 400)
        assert abs(p.x-x)<1 and abs(p.y-(y+105))<1
        assert origin.x-extent.x+400 < x-85 and x+85 < origin.x-600
        assert origin.y-extent.y+400 < y-90
        cell_centres.append((x,y))
xs=sorted(set(x for x,y in cell_centres))
ys=sorted(set(y for x,y in cell_centres))
assert len(xs)==12 and len(ys)==2
assert min(b-a-170 for a,b in zip(xs,xs[1:]))>=330
assert ys[1]-ys[0]-180>=620
decks=[]
for a in actors:
    if a.get_actor_label().startswith('Factory_Rack_') and '_Deck' in a.get_actor_label():
        c,e=a.get_actor_bounds(False)
        decks.append((c.x-e.x,c.x+e.x,c.y-e.y,c.y+e.y,c.z+e.z))
assert len(decks)==216
pallets=[a for a in actors if a.get_class().get_name()=='Pallet']
loaded=[a for a in pallets if a.get_editor_property('has_cargo')]
empty=[a for a in pallets if not a.get_editor_property('has_cargo')]
for a in empty:
    p=a.get_actor_location()
    assert not any(x0<=p.x<=x1 and y0<=p.y<=y1 and abs(p.z-z)<=25 for x0,x1,y0,y1,z in decks),a.get_actor_label()
assert loaded
assert len(pallets)==54 and not empty
assert all(a.get_editor_property('cargo_visual').is_visible() for a in loaded)
assert len([a for a in actors if a.get_class().get_name()=='AutomatedForklift'])==1
unreal.log('FACTORY_LAYOUT_VERIFIED '+json.dumps(dict(signs=len(signs),shelf_decks=len(decks),pallets=len(pallets),loaded=len(loaded),empty_floor_pallets=len(empty))))
