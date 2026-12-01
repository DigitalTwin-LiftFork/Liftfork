import json,subprocess,time,urllib.request
from pathlib import Path
r=Path(__file__).resolve().parents[1]
ue=r'C:\Program Files\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor-Cmd.exe'
t=r/'Saved/ReceivingFlowCheck';t.mkdir(parents=True,exist_ok=True)
asset=r/'Content/DigitalTwin/ReceivingFlowCheck.umap'
assert not asset.exists(), 'Refusing to replace an existing flow check map'
import socket
with socket.socket() as probe: probe.bind(('127.0.0.1',8766))
prepare=t/'prepare.py'
prepare.write_text('''import unreal
assets=unreal.EditorAssetLibrary
level=unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
editor=unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
assert assets.duplicate_asset('/Game/DigitalTwin/Factory','/Game/DigitalTwin/ReceivingFlowCheck')
assert level.load_level('/Game/DigitalTwin/ReceivingFlowCheck')
actors=editor.get_all_level_actors()
floor=next(a for a in actors if a.get_actor_label()=='Factory_Floor')
c,e=floor.get_actor_bounds(False)
truck=next(a for a in actors if a.get_class().get_name()=='AutomatedForklift')
x=c.x+2500-300;y=c.y-e.y+1400
for a in actors:
    if a==truck or isinstance(a,unreal.PlayerStart):
        a.set_actor_location(unreal.Vector(x,y+800,55),False,True)
        a.set_actor_rotation(unreal.Rotator(pitch=0,yaw=-90,roll=0),False)
truck.get_editor_property('transport_coordinator').set_editor_property('server_url','http://127.0.0.1:8766')
boxes=truck.get_components_by_class(unreal.BoxComponent)
tines=[b for b in boxes if b.get_name() in ['LeftForkCollision','RightForkCollision']]
assert len(tines)==2,[(b.get_name()) for b in boxes]
p=(tines[0].get_world_location()+tines[1].get_world_location())/2+truck.get_actor_forward_vector()*5
p.z=c.z+e.z+1
pal=editor.spawn_actor_from_class(unreal.Pallet,p,unreal.Rotator(pitch=0,yaw=-90,roll=0))
pal.set_editor_property('has_cargo',True)
pal.set_editor_property('pallet_id',unreal.Name('FLOW-OUT-CHECK'))
assert level.save_current_level()
unreal.log('RECEIVING_FLOW_MAP_READY '+str(p))
''',encoding='utf-8')
base='http://127.0.0.1:8766'
def get():
    with urllib.request.urlopen(base+'/api/state',timeout=5) as h:return json.load(h)
def post(url,data):
    req=urllib.request.Request(base+url,data=json.dumps(data).encode(),headers={'Content-Type':'application/json'})
    with urllib.request.urlopen(req,timeout=5) as h:return json.load(h)
server=None;game=None
try:
    with (t/'prepare-console.log').open('w',encoding='utf-8') as output:
        subprocess.run([ue,str(r/'DigitalTwin.uproject'),'-run=pythonscript',f'-script={prepare}','-unattended','-nullrhi','-nosound'],stdout=output,stderr=subprocess.STDOUT,check=True)
    server=subprocess.Popen([__import__('sys').executable,str(r/'Tools/transport/server.py'),'--port','8766','--database',str(t/('test-'+str(time.time_ns())+'.sqlite'))],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
    time.sleep(2)
    game=subprocess.Popen([ue,str(r/'DigitalTwin.uproject'),'/Game/DigitalTwin/ReceivingFlowCheck','-game','-unattended','-nullrhi','-nosound',f'-abslog={t}/game.log'],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
    for _ in range(100):
        time.sleep(1);s=get()
        if s['online'] and len(s['slots'])>=220:break
    else:raise AssertionError('No live flow snapshot')
    receipt=post('/api/inbound',dict(item='검증 상자',mass_kg=150))
    for _ in range(30):
        time.sleep(.5);s=get();row=next(x for x in s['receipts'] if x['id']==receipt['id'])
        if row['status']!='pending':break
    assert row['status']=='spawned',row
    pallet=next(p for p in s['snapshot']['pallets'] if p['id']==receipt['pallet'])
    assert pallet['has_cargo'] and pallet['mass_kg']==175,pallet
    assert receipt['bay'] in pallet['location'],pallet
    receipt2=post('/api/inbound',dict(item='두 번째 상자',mass_kg=100))
    assert receipt2['bay']!=receipt['bay']
    time.sleep(2)
    try:post('/api/inbound',dict(item='초과',mass_kg=150));raise AssertionError('Full inbound accepted')
    except urllib.error.HTTPError as e:assert e.code==400
    print('INBOUND_FLOW_CHECK '+json.dumps(dict(spawned=pallet,second_bay=receipt2['bay'],full_rejected=True),ensure_ascii=False),flush=True)
    for _ in range(25):
        s=get()
        if s['snapshot'].get('loaded')=='FLOW-OUT-CHECK' and s['snapshot'].get('ready'):break
        time.sleep(1)
    else:raise AssertionError(('Automatic pickup fixture not ready',s['snapshot'].get('message'),s['snapshot'].get('loaded')))
    job=post('/api/jobs',dict(pallet='FLOW-OUT-CHECK',destination='OUTBOUND-01'))
    started=time.monotonic();seen=set()
    for _ in range(240):
        time.sleep(.5);s=get();j=next(x for x in s['jobs'] if x['id']==job['id']);seen.add(j['status'])
        if j['status'] in {'completed','failed','cancelled'}:break
    assert j['status']=='completed',(j,s['snapshot'].get('message'),s['snapshot'].get('battery'))
    floor=next(x for x in s['slots'] if x['id']=='OUTBOUND-01')
    assert floor['pallet']=='FLOW-OUT-CHECK' and not s['snapshot']['loaded'],floor
    assert 'withdrawing' in seen,seen
    print('OUTBOUND_FLOW_CHECK '+json.dumps(dict(elapsed=round(time.monotonic()-started,1),stages=sorted(seen),slot=floor),ensure_ascii=False),flush=True)
finally:
    for process in [game,server]:
        if process and process.poll() is None:
            process.terminate()
            try:process.wait(timeout=15)
            except subprocess.TimeoutExpired:process.kill();process.wait()
    if asset.exists():asset.unlink()
