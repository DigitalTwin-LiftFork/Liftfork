import json
import argparse
import subprocess
import time
import urllib.request
from pathlib import Path
repo=Path(__file__).resolve().parents[1]
ue=r'C:\Program Files\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor-Cmd.exe'
temporary=repo/'Saved/SkewedDockingCheck'
temporary.mkdir(parents=True,exist_ok=True)
all_cases=[('Left',3,13.8,-52.3),('Right',-3,13.8,-127.7),('Straight',0,500,-90),('BoundaryLeft',343.35095,551.81793,83.2376),('BoundaryRight',-343.35095,551.81793,96.7624),('SideLeft',-500,500,-90),('SideRight',500,500,-90)]
parser=argparse.ArgumentParser()
parser.add_argument('--case',action='append',choices=[c[0] for c in all_cases])
args=parser.parse_args()
cases=[c for c in all_cases if not args.case or c[0] in args.case]
prepare=temporary/'prepare.py'
prepare.write_text('''import unreal
assets=unreal.EditorAssetLibrary
level=unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
editor=unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
for name,dx,dy,yaw in CASE_LIST:
    path='/Game/DigitalTwin/DockPose'+name+'Check'
    assert not assets.does_asset_exist(path)
    assert assets.duplicate_asset('/Game/DigitalTwin/Factory',path)
    assert level.load_level(path)
    actors=editor.get_all_level_actors()
    floor=next(a for a in actors if a.get_actor_label()=='Factory_Floor')
    c,e=floor.get_actor_bounds(False)
    for a in actors:
        if a.get_class().get_name()=='AutomatedForklift' or isinstance(a,unreal.PlayerStart):
            a.set_actor_location(unreal.Vector(c.x+5100+dx,c.y-e.y+1400+dy,55),False,True)
            a.set_actor_rotation(unreal.Rotator(pitch=0,yaw=yaw,roll=0),False)
    assert level.save_current_level()
unreal.log('SKEWED_DOCKING_MAPS_READY')
'''.replace('CASE_LIST',repr(cases)),encoding='utf-8')
def state():
    with urllib.request.urlopen('http://127.0.0.1:8765/api/state',timeout=4) as response:return json.load(response)
def post(endpoint,data):
    request=urllib.request.Request('http://127.0.0.1:8765'+endpoint,data=json.dumps(data).encode(),headers={'Content-Type':'application/json'})
    with urllib.request.urlopen(request,timeout=4) as response:return json.load(response)
process=None
for name,*_ in cases:
    assert not (repo/f'Content/DigitalTwin/DockPose{name}Check.umap').exists(), 'A test map already exists; refusing to replace it'
assert not state()['online'], 'Stop the current Factory play session before running this check'
try:
    with (temporary/'prepare-console.log').open('w',encoding='utf-8') as output:
        subprocess.run([ue,str(repo/'DigitalTwin.uproject'),'-run=pythonscript',f'-script={prepare}','-unattended','-nullrhi','-nosound'],stdout=output,stderr=subprocess.STDOUT,check=True)
    for name,dx,dy,yaw in cases:
        old=state()['snapshot'].get('session')
        process=subprocess.Popen([ue,str(repo/'DigitalTwin.uproject'),'/Game/DigitalTwin/DockPose'+name+'Check','-BatteryInitialPercent=19','-game','-unattended','-nullrhi','-nosound',f'-abslog={temporary}/{name}.log'],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
        for _ in range(100):
            time.sleep(1);s=state()
            if s['online'] and s['snapshot'].get('session')!=old and 'battery' in s['snapshot']:break
        else:raise AssertionError('No live test snapshot')
        started=time.monotonic();max_distance=0;backout=False;charged=None;entered_dock=False;outside_dock=False;history=[]
        for _ in range(240):
            time.sleep(.5);s=state();b=s['snapshot']['battery']
            max_distance=max(max_distance,b['distance_to_dock_cm'])
            entered_dock=entered_dock or b.get('docking_active',False)
            if entered_dock and b['state']=='returning' and b['distance_to_dock_cm']>660:
                outside_dock=True
                assert b['docking_active'], dict(case=name,reason='Docking mode lost outside entry radius',battery=b)
            history.append((round(b['distance_to_dock_cm'],1),b.get('docking_route_index'),b.get('docking_route_count'),s['snapshot'].get('message')))

            backout=backout or '후진 정렬' in s['snapshot'].get('message','')
            if b['power_kw']>0:
                assert b['dock_lateral_error_cm']<=2 and b['dock_longitudinal_error_cm']<=5 and b['dock_heading_error_deg']<=3,b
            if b['state']=='failed':raise AssertionError(dict(case=name,battery=b,navigation=s['snapshot'].get('message')))
            if b['state']=='charging' and b['power_kw']>0:
                if charged is None:charged=b['percent']
                elif b['percent']>charged+.001:break
        else:raise AssertionError(dict(case=name,battery=b,navigation=s['snapshot'].get('message'),history=history[-12:]))
        print('DOCK_POSE_CHECK '+json.dumps(dict(case=name,initial_angle_error=min(abs(yaw+90),360-abs(yaw+90)),outside_entry_radius=outside_dock,elapsed_seconds=round(time.monotonic()-started,1),backout=backout,max_distance_cm=round(max_distance,1),final_distance_cm=b['distance_to_dock_cm'],final_angle_deg=b['dock_heading_error_deg'],charging_kw=b['power_kw']),ensure_ascii=False),flush=True)
        post('/api/charging',dict(action='cancel'))
        for _ in range(15):
            time.sleep(.5);b=state()['snapshot']['battery']
            if b['state']=='idle' and not b['contacts_connected']:break
        else:raise AssertionError('Contact release failed')
        process.terminate();process.wait(timeout=10);process=None
finally:
    if process and process.poll() is None:
        process.terminate()
        try:process.wait(timeout=10)
        except subprocess.TimeoutExpired:process.kill();process.wait()
    for name,*_ in cases:
        path=repo/f'Content/DigitalTwin/DockPose{name}Check.umap'
        if path.exists():path.unlink()
