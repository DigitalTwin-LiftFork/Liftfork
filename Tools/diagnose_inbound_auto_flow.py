"""Exercise real inbound pickup in a disposable Factory copy and isolated DB."""
import json
import socket
import subprocess
import sys
import time
import urllib.request
from pathlib import Path

root = Path(__file__).resolve().parents[1]
start_yaw = float(sys.argv[1]) if len(sys.argv) > 1 else -90.0
start_offset = int(sys.argv[2]) if len(sys.argv) > 2 else 800
max_ticks = int(sys.argv[3]) if len(sys.argv) > 3 else 480
inbound_zone = int(sys.argv[4]) if len(sys.argv) > 4 else 3
engine = Path('D:/UE_5.8/Engine/Binaries/Win64/UnrealEditor-Cmd.exe')
out = root / 'Saved/InboundAutoFlowCheck'
out.mkdir(parents=True, exist_ok=True)
asset = root / 'Content/DigitalTwin/InboundAutoFlowCheck.umap'
assert not asset.exists(), 'Test map already exists; refusing overwrite'
with socket.socket() as probe:
    probe.bind(('127.0.0.1', 8766))
prepare = out / 'prepare.py'
prepare_source = '''import unreal
assert unreal.EditorAssetLibrary.duplicate_asset('/Game/DigitalTwin/Factory', '/Game/DigitalTwin/InboundAutoFlowCheck')
level=unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
assert level.load_level('/Game/DigitalTwin/InboundAutoFlowCheck')
actors=unreal.get_editor_subsystem(unreal.EditorActorSubsystem).get_all_level_actors()
truck=next(a for a in actors if a.get_class().get_name()=='AutomatedForklift')
floor=next(a for a in actors if a.get_actor_label()=='Factory_Floor')
c,e=floor.get_actor_bounds(False)
x=c.x-3700-750
y=c.y-e.y+1300-400
truck.set_actor_location(unreal.Vector(x,y+800,55),False,True)
truck.set_actor_rotation(unreal.Rotator(pitch=0,yaw=-90,roll=0),False)
truck.get_editor_property('transport_coordinator').set_editor_property('server_url','http://127.0.0.1:8766')
assert level.save_current_level()
'''
if start_offset == 0:
    prepare_source = '\n'.join(line for line in prepare_source.splitlines()
                               if not line.startswith(('truck.set_actor_location(', 'truck.set_actor_rotation(')))
elif start_offset == -1:
    prepare_source = prepare_source.replace('unreal.Vector(x,y+800,55)', 'unreal.Vector(-4749.6,-3720.2,55)')
    prepare_source = prepare_source.replace('yaw=-90', f'yaw={start_yaw}')
elif start_offset == -2:
    prepare_source = prepare_source.replace('unreal.Vector(x,y+800,55)', 'unreal.Vector(-4870,-3660,55)')
    prepare_source = prepare_source.replace('yaw=-90', f'yaw={start_yaw}')
else:
    prepare_source = prepare_source.replace('y+800', f'y+{start_offset}').replace('yaw=-90', f'yaw={start_yaw}')
prepare.write_text(prepare_source, encoding='utf-8')

def request(path, data=None):
    req = urllib.request.Request('http://127.0.0.1:8766/api/' + path,
                                 data=json.dumps(data).encode() if data is not None else None,
                                 headers={'Content-Type': 'application/json'})
    with urllib.request.urlopen(req, timeout=5) as response:
        return json.load(response)

server = game = None
try:
    with (out/'prepare.log').open('w') as log:
        subprocess.run([str(engine), str(root/'DigitalTwin.uproject'), '-run=pythonscript',
                        f'-script={prepare}', '-unattended', '-nullrhi', '-nosound'],
                       stdout=log, stderr=subprocess.STDOUT, check=True)
    server = subprocess.Popen([sys.executable, str(root/'Tools/transport/server.py'), '--port', '8766',
                               '--database', str(out/f'test-{time.time_ns()}.sqlite')],
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    game = subprocess.Popen([str(engine), str(root/'DigitalTwin.uproject'), '/Game/DigitalTwin/InboundAutoFlowCheck',
                             '-game', '-RenderOffscreen', '-unattended', '-nosound', '-ResX=640', '-ResY=480',
                             f'-abslog={out}/game.log'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    for _ in range(100):
        time.sleep(1)
        try:
            state = request('state')
            if state['online'] and len(state['slots']) >= 242:
                break
        except OSError:
            pass
    else:
        raise AssertionError('No live Factory snapshot')
    receipt = request('inbound', dict(zone=inbound_zone, item='inbound regression', mass_kg=150))
    initial = state['snapshot']['battery']
    seen = set()
    for tick in range(max_ticks):
        time.sleep(.5)
        state = request('state')
        (out/'state.json').write_text(json.dumps(state, ensure_ascii=False), encoding='utf-8')
        jobs = [j for j in state['jobs'] if j['pallet'] == receipt['pallet']]
        if not jobs:
            continue
        job = jobs[0]; seen.add(job['status'])
        if tick % 30 == 0:
            print(json.dumps(dict(status=job['status'], message=job['message'],
                                  navigation=state['snapshot'].get('message')), ensure_ascii=True), flush=True)
        if job['status'] in {'completed', 'failed', 'cancelled'}:
            break
    battery = state['snapshot']['battery']
    distance = ((battery['world_x_cm']-initial['world_x_cm'])**2 + (battery['world_y_cm']-initial['world_y_cm'])**2)**.5
    print(json.dumps(dict(job=job, moved_cm=distance, stages=sorted(seen)), ensure_ascii=True), flush=True)
    assert job['status'] == 'completed', job
    assert next(s for s in state['slots'] if s['id']==job['destination'])['pallet']==receipt['pallet']
finally:
    for process in (game, server):
        if process and process.poll() is None:
            process.terminate()
            try:
                process.wait(timeout=15)
            except subprocess.TimeoutExpired:
                process.kill(); process.wait()
    if asset.exists():
        asset.unlink()
