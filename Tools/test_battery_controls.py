import json,subprocess,time,urllib.request
from pathlib import Path
r=Path(__file__).resolve().parents[1]
ue=r'C:\Program Files\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor-Cmd.exe'
t=r/'Saved/BatteryControlsCheck';t.mkdir(parents=True,exist_ok=True)
asset=r/'Content/DigitalTwin/BatteryControlsCheck.umap'
assert not asset.exists(), 'Refusing to replace an existing flow check map'
import socket
with socket.socket() as probe: probe.bind(('127.0.0.1',8766))
prepare=t/'prepare.py'
prepare.write_text('''import unreal
assets=unreal.EditorAssetLibrary
level=unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
editor=unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
assert assets.duplicate_asset('/Game/DigitalTwin/Factory','/Game/DigitalTwin/BatteryControlsCheck')
assert level.load_level('/Game/DigitalTwin/BatteryControlsCheck')
actors=editor.get_all_level_actors()
floor=next(a for a in actors if a.get_actor_label()=='Factory_Floor')
c,e=floor.get_actor_bounds(False)
for a in actors:
    if a.get_class().get_name()=='AutomatedForklift' or isinstance(a,unreal.PlayerStart):
        a.set_actor_location(unreal.Vector(c.x,c.y,55),False,True)
        a.set_actor_rotation(unreal.Rotator(),False)
    if a.get_class().get_name()=='AutomatedForklift':
        a.get_editor_property('transport_coordinator').set_editor_property('server_url','http://127.0.0.1:8766')
assert level.save_current_level()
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
    game=subprocess.Popen([ue,str(r/'DigitalTwin.uproject'),'/Game/DigitalTwin/BatteryControlsCheck','-game','-unattended','-nullrhi','-nosound',f'-abslog={t}/game.log'],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
    for _ in range(100):
        time.sleep(1);s=get()
        if s['online'] and len(s['slots'])>=220:break
    else:raise AssertionError('No live flow snapshot')
    results=[]
    for percent in [19,85,0,100]:
        command=post('/api/battery-test',dict(percent=percent))
        for _ in range(30):
            time.sleep(.2);s=get();battery=s['snapshot'].get('battery',{})
            if s['snapshot'].get('battery_test_ack')==command['id']:break
        else:raise AssertionError('Battery adjustment not acknowledged')
        assert abs(battery['percent']-percent)<.1,battery
        if percent>20:assert battery['state']=='idle',battery
        results.append(dict(requested=percent,actual=round(battery['percent'],2),state=battery['state']))
    print('BATTERY_CONTROLS_CHECK '+json.dumps(results),flush=True)
finally:
    for process in [game,server]:
        if process and process.poll() is None:
            process.terminate()
            try:process.wait(timeout=15)
            except subprocess.TimeoutExpired:process.kill();process.wait()
    if asset.exists():asset.unlink()
