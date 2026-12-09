"""Local warehouse transport coordinator. Standard library only."""
import argparse
import json
import math
import sqlite3
import time
import uuid
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from threading import RLock

TERMINAL = {"completed", "failed", "cancelled", "interrupted"}
ACTIVE = {"assigned", "picking", "preparing_outbound", "resuming_loaded", "moving", "unloading", "withdrawing"}
STAGES = ACTIVE | TERMINAL


class Coordinator:
    def __init__(self, database):
        self.db = sqlite3.connect(database, check_same_thread=False)
        self.db.row_factory = sqlite3.Row
        self.db.executescript("""
        CREATE TABLE IF NOT EXISTS jobs(
          id TEXT PRIMARY KEY, pallet TEXT NOT NULL, destination TEXT NOT NULL,
          status TEXT NOT NULL, session TEXT, message TEXT NOT NULL DEFAULT '',
          cancel_requested INTEGER NOT NULL DEFAULT 0, created REAL NOT NULL, updated REAL NOT NULL);
        """)
        self.db.execute("""CREATE TABLE IF NOT EXISTS receipts(
          id TEXT PRIMARY KEY, pallet TEXT NOT NULL UNIQUE, item TEXT NOT NULL, mass REAL NOT NULL,
          bay TEXT NOT NULL, session TEXT NOT NULL, status TEXT NOT NULL, message TEXT NOT NULL DEFAULT '', created REAL NOT NULL)""")
        self.db.execute("UPDATE receipts SET status='interrupted',message='서버 재시작: 생성 여부를 현장에서 확인하세요' WHERE status IN ('pending','waiting','cancelling')")
        for table in ('jobs', 'receipts'):
            if 'archived' not in {row[1] for row in self.db.execute(f'PRAGMA table_info({table})')}:
                self.db.execute(f'ALTER TABLE {table} ADD COLUMN archived INTEGER NOT NULL DEFAULT 0')
        columns = {row[1] for row in self.db.execute('PRAGMA table_info(jobs)')}
        for name, declaration in [('mode', "TEXT NOT NULL DEFAULT 'manual'"),
                                  ('source', "TEXT NOT NULL DEFAULT ''"),
                                  ('vehicle_id', 'INTEGER NOT NULL DEFAULT 1'),
                                  ('pause_requested', 'INTEGER NOT NULL DEFAULT 0'),
                                  ('deferred', 'INTEGER NOT NULL DEFAULT 0'),
                                  ('transport_started', 'REAL'),
                                  ('dispatch_order', 'INTEGER'),
                                  ('request_order', 'INTEGER'),
                                  ('priority', 'INTEGER NOT NULL DEFAULT 1')]:
            if name not in columns:
                self.db.execute(f'ALTER TABLE jobs ADD COLUMN {name} {declaration}')
        if 'priority' not in {row[1] for row in self.db.execute('PRAGMA table_info(receipts)')}:
            self.db.execute('ALTER TABLE receipts ADD COLUMN priority INTEGER NOT NULL DEFAULT 1')
        if 'vehicle_id' not in {row[1] for row in self.db.execute('PRAGMA table_info(receipts)')}:
            self.db.execute('ALTER TABLE receipts ADD COLUMN vehicle_id INTEGER NOT NULL DEFAULT 0')
        if 'requested_zone' not in {row[1] for row in self.db.execute('PRAGMA table_info(receipts)')}:
            self.db.execute('ALTER TABLE receipts ADD COLUMN requested_zone INTEGER NOT NULL DEFAULT 0')
        # A restarted server never silently re-dispatches a previously assigned job.
        self.db.execute("UPDATE jobs SET status='interrupted', message='서버 재시작 후 현장 확인 필요', updated=? "
                        "WHERE status IN ('assigned','picking','preparing_outbound','resuming_loaded','moving','unloading','withdrawing')", (time.time(),))
        self.db.commit()
        self.snapshot = {}
        self.seen = 0.0
        self.session = None
        self.charging_command = None
        self.battery_test_command = None
        self.fleet_count_command = None
        self.control_command = None
        self.vehicle_resets = {}
        self.lock = RLock()

    def rows(self):
        return [dict(row) for row in self.db.execute("SELECT * FROM jobs WHERE archived=0 ORDER BY created DESC")]

    def online(self):
        return bool(self.snapshot) and time.time() - self.seen < 5

    @staticmethod
    def priority(data):
        value = data.get('priority', 1)
        if isinstance(value, bool) or not isinstance(value, int) or value not in (0, 1, 2):
            raise ValueError('우선도는 낮음·보통·높음 중에서 선택하세요')
        return value

    def selected_vehicle(self, data):
        vehicle_id = data.get('vehicle_id', 0)
        if isinstance(vehicle_id, bool) or not isinstance(vehicle_id, int) or vehicle_id not in range(4):
            raise ValueError('차량 번호를 확인하세요')
        if vehicle_id and not any(v.get('id') == vehicle_id for v in self.snapshot.get('simulation', {}).get('fleet', [])):
            raise ValueError('선택한 지게차가 현재 플레이에 없습니다')
        return vehicle_id

    @staticmethod
    def traffic_zones(source, destination):
        def zone(slot):
            if slot.startswith('INBOUND-'):
                try:
                    return 'INBOUND-' + slot.split('-')[1]
                except (ValueError, IndexError):
                    return slot
            if slot.startswith('OUTBOUND-'):
                return 'OUTBOUND'
            return slot.split('-')[0]
        return {zone(source), zone(destination)}

    @classmethod
    def active_traffic_zones(cls, job):
        # Reserve the area actually being serviced, rather than blocking both
        # the source and destination for the entire trip.
        slot = job['source'] if job['status'] in {'assigned', 'picking', 'preparing_outbound'} else job['destination']
        return cls.traffic_zones(slot, slot)

    def state(self):
        with self.lock:
            jobs = self.rows()
            slots = [dict(slot) for slot in self.snapshot.get("slots", [])]
            for slot in slots:
                job = next((j for j in jobs if j["destination"] == slot["id"] and j["status"] not in TERMINAL), None)
                slot["reserved_by"] = job["id"] if job else None
            orphans = []
            for slot in slots:
                if slot.get('kind') != 'inbound' or not slot.get('occupied') or not slot.get('pallet'):
                    continue
                receipt = self.db.execute("SELECT id,pallet,bay FROM receipts WHERE pallet=? AND bay=? AND status='cancelled' ORDER BY rowid DESC LIMIT 1", (slot['pallet'], slot['id'])).fetchone()
                if receipt and not any(j['pallet'] == receipt['pallet'] and j['status'] not in TERMINAL for j in jobs):
                    orphans.append(dict(receipt))
            return {"api_version": 2, "online": self.online(), "snapshot": self.snapshot, "slots": slots, "jobs": jobs, "orphaned_inbound": orphans, "resetting_vehicles": list(self.vehicle_resets), "battery_test_pending": self.battery_test_command is not None, "fleet_count_pending": self.fleet_count_command is not None, "receipts": [dict(row) for row in self.db.execute("SELECT * FROM receipts WHERE archived=0 ORDER BY created DESC")]}

    def cleanup_cancelled_inbound(self, receipt_id):
        with self.lock:
            if not self.online():
                raise ValueError('현재 Factory 연결 상태를 확인하세요')
            orphan = next((r for r in self.state()['orphaned_inbound'] if r['id'] == receipt_id), None)
            if not orphan:
                raise ValueError('삭제 가능한 취소 입고 화물이 아니거나 이미 이동되었습니다')
            self.db.execute("UPDATE receipts SET status='cancelling',session=?,archived=0,message='remove_failed_inbound' WHERE id=?", (self.session, receipt_id))
            self.db.commit()
            return {'ok': True}

    def create(self, data):
        with self.lock:
            if not self.online():
                raise ValueError("시뮬레이션 연결을 먼저 확인하세요")
            pallet = str(data.get("pallet", ""))
            destination = str(data.get("destination", ""))
            if not any(p["id"] == pallet for p in self.snapshot.get("pallets", [])):
                raise ValueError("팔레트 번호를 확인하세요")
            slot = next((s for s in self.snapshot.get("slots", []) if s["id"] == destination), None)
            if slot is None or slot.get("occupied") or slot.get("blocked") or slot.get("kind") == "inbound":
                raise ValueError("연결된 빈 선반 또는 출고 자리를 선택하세요")
            jobs = self.rows()
            if any(j["status"] not in TERMINAL and
                   (j["destination"] == destination or j["pallet"] == pallet) for j in jobs):
                raise ValueError("해당 팔레트 또는 선반에 진행 중인 작업이 있습니다")
            job_id = uuid.uuid4().hex[:12]
            now = time.time()
            # Preserve the existing loaded-pallet delivery path. A pallet still
            # at an inbound bay or on a rack must instead enter the existing
            # automatic pickup workflow; otherwise it waits forever for manual
            # loading despite having a known source.
            if self.snapshot.get('loaded') == pallet:
                self.db.execute("INSERT INTO jobs(id,pallet,destination,status,created,updated) VALUES(?,?,?,'queued',?,?)",
                                (job_id, pallet, destination, now, now))
            else:
                source = next((s for s in self.snapshot.get('slots', []) if s.get('pallet') == pallet and s.get('occupied') and s.get('kind') in (None, 'inbound')), None)
                if source is None:
                    self.db.execute("INSERT INTO jobs(id,pallet,destination,status,created,updated) VALUES(?,?,?,'queued',?,?)",
                                    (job_id, pallet, destination, now, now))
                else:
                    self.db.execute("INSERT INTO jobs(id,pallet,destination,status,created,updated,mode,source,vehicle_id) VALUES(?,?,?,'queued',?,?,'auto',?,0)",
                                    (job_id, pallet, destination, now, now, source['id']))
            self.db.commit()
            return {"id": job_id}

    def set_fleet_count(self, data):
        with self.lock:
            if not self.online():
                raise ValueError('Factory 플레이 연결을 먼저 확인하세요')
            total = data.get('total')
            if isinstance(total, bool) or not isinstance(total, int) or total not in (1, 2, 3):
                raise ValueError('전체 차량 수는 1~3대입니다')
            if self.fleet_count_command:
                raise ValueError('이전 차량 수 변경이 반영되는 중입니다')
            active = [j for j in self.rows() if j['mode'] == 'auto' and j['status'] not in TERMINAL]
            if any(j['vehicle_id'] > total for j in active):
                raise ValueError('제거할 차량에 진행 중인 자동 운반이 있습니다')
            self.fleet_count_command = {'id': uuid.uuid4().hex, 'total': total}
            return {'ok': True, 'id': self.fleet_count_command['id']}

    def create_auto(self, data):
        with self.lock:
            priority = self.priority(data)
            if not self.online():
                raise ValueError('Factory 플레이 연결을 먼저 확인하세요')
            source, destination = str(data.get('source', '')), str(data.get('destination', ''))
            vehicle_id = data.get('vehicle_id')
            if isinstance(vehicle_id, bool) or not isinstance(vehicle_id, int) or vehicle_id not in range(1, 5):
                raise ValueError('차량 F-01~F-04를 선택하세요')
            vehicles = self.snapshot.get('simulation', {}).get('fleet', [])
            if not any(v.get('id') == vehicle_id for v in vehicles):
                raise ValueError('선택한 지게차가 현재 배치되지 않았습니다')
            slots = {s['id']: s for s in self.snapshot.get('slots', [])}
            start, finish = slots.get(source), slots.get(destination)
            if not start or start.get('kind') not in (None, 'inbound') or not start.get('occupied') or not start.get('pallet'):
                raise ValueError('팔레트가 있는 출발 선반을 선택하세요')
            if not finish or finish.get('kind') not in (None, 'outbound') or finish.get('occupied') or finish.get('blocked') or source == destination:
                raise ValueError('비어 있는 다른 목적지 선반을 선택하세요')
            pallet = start['pallet']
            if any(j['status'] not in TERMINAL and
                   (j['pallet'] == pallet or j['destination'] == destination or
                    (j['mode'] == 'auto' and j['vehicle_id'] == vehicle_id)) for j in self.rows()):
                raise ValueError('팔레트, 목적지 또는 차량에 진행 중인 작업이 있습니다')
            job_id, now = uuid.uuid4().hex[:12], time.time()
            self.db.execute("INSERT INTO jobs(id,pallet,destination,status,created,updated,mode,source,vehicle_id,priority) VALUES(?,?,?,'queued',?,?,'auto',?,?,?)",
                            (job_id, pallet, destination, now, now, source, vehicle_id, priority))
            self.db.commit()
            return {'id': job_id, 'pallet': pallet}

    def inbound(self, data):
        with self.lock:
            if not self.online():
                raise ValueError("Factory 플레이 연결을 먼저 확인하세요")
            priority = self.priority(data)
            vehicle_id = self.selected_vehicle(data)
            item = str(data.get("item", "")).strip()
            mass = data.get("mass_kg")
            if not item or len(item) > 80:
                raise ValueError("품목명을 1~80자로 입력하세요")
            if isinstance(mass, bool) or not isinstance(mass, (int, float)) or not math.isfinite(mass) or not 1 <= mass <= 1000:
                raise ValueError("상자 무게는 1~1000kg으로 입력하세요 (팔레트 자체 무게 별도)")
            zone = data.get('zone')
            if zone is not None and (isinstance(zone, bool) or not isinstance(zone, int) or zone not in range(1, 7)):
                raise ValueError('입고 구역은 1~6번 중에서 선택하세요')
            pending = {row['bay'] for row in self.db.execute("SELECT bay FROM receipts WHERE status IN ('pending','cancelling')")}
            available = (slot for slot in self.snapshot.get('slots', []) if slot.get('kind') == 'inbound'
                         and int(slot['id'].split('-')[2]) <= 2
                         and (zone is None or slot['id'].startswith(f'INBOUND-{zone:02d}-'))
                         and not slot.get('occupied') and not slot.get('blocked') and slot['id'] not in pending)
            bay = next(available, None)
            key = uuid.uuid4().hex
            pallet = 'IN-' + key[:10].upper()
            bay_id = bay['id'] if bay else ''
            status = 'pending' if bay else 'waiting'
            self.db.execute("INSERT INTO receipts(id,pallet,item,mass,bay,session,status,created,priority,vehicle_id,requested_zone,message) VALUES(?,?,?,?,?,?,?,?,?,?,?,?)",
                            (key, pallet, item, mass, bay_id, self.session, status, time.time(), priority, vehicle_id, zone or 0, '' if bay else '입고 자리 대기'))
            self.db.commit()
            return {'id': key, 'pallet': pallet, 'bay': bay_id, 'status': status}

    def queue_waiting_inbound(self, data):
        reserved = {r['bay'] for r in self.db.execute("SELECT bay FROM receipts WHERE status IN ('pending','cancelling') AND session=?", (self.session,))}
        slots = sorted((s for s in data.get('slots', []) if s.get('kind') == 'inbound' and
                        int(s['id'].split('-')[2]) <= 2), key=lambda s: s['id'])
        for receipt in self.db.execute("SELECT * FROM receipts WHERE status='waiting' AND session=? ORDER BY created, rowid", (self.session,)).fetchall():
            zone = receipt['requested_zone']
            bay = next((s for s in slots if not s.get('occupied') and not s.get('blocked') and s['id'] not in reserved
                        and (not zone or s['id'].startswith(f'INBOUND-{zone:02d}-'))), None)
            if bay:
                reserved.add(bay['id'])
                self.db.execute("UPDATE receipts SET bay=?,status='pending',message='' WHERE id=?", (bay['id'], receipt['id']))

    def outbound(self, data):
        """Resolve a live rack or pallet ID and reserve a free exit."""
        with self.lock:
            if not self.online():
                raise ValueError('Factory 플레이 연결을 먼저 확인하세요')
            priority = self.priority(data)
            vehicle_id = self.selected_vehicle(data)
            receipt_id = str(data.get('receipt_id', '')).strip()
            pallet = str(data.get('pallet', '')).strip()
            rack = str(data.get('source', '')).strip().upper()
            if not pallet and not rack and receipt_id:
                receipt = self.db.execute('SELECT * FROM receipts WHERE id=?', (receipt_id,)).fetchone()
                if receipt is not None and receipt['status'] == 'spawned':
                    pallet = receipt['pallet']
            source = next((s for s in self.snapshot.get('slots', [])
                           if not s.get('kind') and s.get('occupied') and s.get('pallet')
                           and (not rack or s['id'] == rack)
                           and (not pallet or s.get('pallet') == pallet)
                           and (rack or pallet)), None)
            if source is None:
                raise ValueError('해당 선반 번호 또는 팔레트 번호가 현재 보관 선반에 없습니다')
            pallet = source['pallet']
            jobs = self.rows()
            if any(j['pallet'] == pallet and j['status'] not in TERMINAL for j in jobs):
                raise ValueError('해당 팔레트에 진행 중인 작업이 있습니다')
            reserved = {j['destination'] for j in jobs if j['status'] not in TERMINAL}
            destination = next((s['id'] for s in self.snapshot.get('slots', [])
                                if s.get('kind') == 'outbound' and not s.get('occupied')
                                and not s.get('blocked') and s['id'] not in reserved), None)
            if destination is None:
                raise ValueError('출고장에 빈 자리가 없습니다. 출고 팔레트를 먼저 이동하세요')
            if not self.snapshot.get('simulation', {}).get('fleet'):
                raise ValueError('운반 차량 연결을 확인하세요')
            key, now = uuid.uuid4().hex[:12], time.time()
            self.db.execute("INSERT INTO jobs(id,pallet,destination,status,created,updated,mode,source,vehicle_id,priority) "
                            "VALUES(?,?,?,'queued',?,?,'auto',?,?,?)",
                            (key, pallet, destination, now, now, source['id'], vehicle_id, priority))
            self.db.commit()
            return {'id': key, 'receipt_id': receipt_id, 'source': source['id'], 'pallet': pallet, 'destination': destination}

    def queue_inbound_storage(self, data):
        # Retry only receipts that have never had a transport job. Failures and
        # cancellations require operator action instead of silently restarting.
        for receipt in self.db.execute("SELECT * FROM receipts WHERE status='spawned' AND session=? ORDER BY created", (self.session,)).fetchall():
            if self.db.execute('SELECT 1 FROM jobs WHERE pallet=?', (receipt['pallet'],)).fetchone():
                continue
            start = next((s for s in data.get('slots', []) if s['id'] == receipt['bay']
                          and s.get('pallet') == receipt['pallet'] and s.get('occupied')), None)
            if not start:
                continue
            row_letter = 'ABCDEF'[int(receipt['bay'].split('-')[1]) - 1]
            reserved = {j['destination'] for j in self.rows() if j['status'] not in TERMINAL}
            destination = next((s['id'] for s in sorted(data.get('slots', []), key=lambda slot: slot['id'])
                                if s['id'].startswith(row_letter + '-') and not s.get('occupied')
                                and not s.get('blocked') and s['id'] not in reserved), None)
            if destination:
                now = time.time()
                self.db.execute("INSERT INTO jobs(id,pallet,destination,status,created,updated,mode,source,vehicle_id,priority) "
                                "VALUES(?,?,?,'queued',?,?,'auto',?,?,?)",
                                (uuid.uuid4().hex[:12], receipt['pallet'], destination, receipt['created'], now, receipt['bay'], receipt['vehicle_id'], receipt['priority']))
                message = destination + ' 자동 입고 대기'
            else:
                message = row_letter + ' 선반 빈칸 대기'
            self.db.execute('UPDATE receipts SET message=? WHERE id=?', (message, receipt['id']))

    def cancel(self, job_id):
        with self.lock:
            row = self.db.execute("SELECT * FROM jobs WHERE id=?", (job_id,)).fetchone()
            if row is None or row["status"] in TERMINAL:
                raise ValueError("취소 가능한 작업이 없습니다")
            if row["status"] == "queued":
                self.db.execute("UPDATE jobs SET status='cancelled', updated=? WHERE id=?", (time.time(), job_id))
            else:
                self.db.execute("UPDATE jobs SET cancel_requested=1, updated=? WHERE id=?", (time.time(), job_id))
            self.db.commit()
            return {"ok": True}

    def discard_queued_outbound(self, job_id):
        # Check and remove under the dispatch lock: never cancel a moving truck.
        with self.lock:
            row = self.db.execute("SELECT status,destination FROM jobs WHERE id=? AND archived=0", (job_id,)).fetchone()
            if not row or row['status'] != 'queued' or not row['destination'].startswith('OUTBOUND-'):
                raise ValueError("대기 중인 출고 작업만 삭제할 수 있습니다.")
            self.db.execute("UPDATE jobs SET status='cancelled',archived=1,updated=? WHERE id=?", (time.time(), job_id))
            self.db.commit()
            return {"ok": True}

    def cancel_waiting_receipt(self, receipt_id):
        """Cancel only work not yet sent to a vehicle; keep physical cargo."""
        with self.lock:
            receipt = self.db.execute('SELECT * FROM receipts WHERE id=? AND archived=0', (receipt_id,)).fetchone()
            if not receipt:
                raise ValueError('입고 기록을 찾을 수 없습니다')
            if receipt['status'] == 'pending':
                self.db.execute("UPDATE receipts SET status='cancelling',message='생성 취소 확인 대기' WHERE id=?", (receipt_id,))
                self.db.commit()
                return {'ok': True, 'pending_ue_ack': True, 'physical_cargo_remains': False}
            if receipt['status'] not in ('waiting', 'spawned'):
                raise ValueError('대기 중인 입고 요청이 아닙니다')
            jobs = list(self.db.execute('SELECT * FROM jobs WHERE pallet=? AND archived=0', (receipt['pallet'],)))
            if any(j['status'] in ACTIVE or (j['status'] not in TERMINAL and j['status'] != 'queued') for j in jobs):
                raise ValueError('이미 배차된 작업입니다. 작업 목록에서 취소 후 차량 정지를 확인하세요')
            now = time.time()
            self.db.execute("UPDATE jobs SET status='cancelled', message='배차 전 입고 요청 취소', updated=? WHERE pallet=? AND status='queued'", (now, receipt['pallet']))
            self.db.execute("UPDATE receipts SET status='cancelled',message='입고 요청 취소 · 현장 화물 유지',archived=1 WHERE id=?", (receipt_id,))
            self.db.commit()
            return {'ok': True, 'physical_cargo_remains': receipt['status'] == 'spawned'}

    def pause(self, job_id, resume=False):
        with self.lock:
            row = self.db.execute("SELECT * FROM jobs WHERE id=? AND archived=0", (job_id,)).fetchone()
            if not row or row['mode'] != 'auto' or row['status'] in TERMINAL:
                raise ValueError('중단·재개할 자동 작업이 없습니다')
            if not resume and row['status'] in {'unloading', 'withdrawing'}:
                raise ValueError('하역·포크 회수 중에는 중단할 수 없습니다')
            self.db.execute("UPDATE jobs SET pause_requested=?,updated=? WHERE id=?",
                            (0 if resume else 1, time.time(), job_id))
            self.db.commit()
            return {'ok': True}

    def defer_failed_pickup(self, job_id):
        """Release an unloaded truck and keep its failed pickup paused for review."""
        with self.lock:
            row = self.db.execute("SELECT * FROM jobs WHERE id=? AND archived=0", (job_id,)).fetchone()
            if not row or row['mode'] != 'auto' or row['status'] != 'failed':
                raise ValueError('복구할 실패 자동 작업이 없습니다')
            if not self.online() or row['session'] != self.snapshot.get('session'):
                raise ValueError('현재 시뮬레이션 연결과 작업 상태를 확인하세요')
            vehicle = next((v for v in self.snapshot.get('simulation', {}).get('fleet', []) if v.get('id') == row['vehicle_id']), None)
            source = next((s for s in self.snapshot.get('slots', []) if s.get('id') == row['source']), None)
            loaded = vehicle.get('loaded') if vehicle else None
            if not vehicle or abs(vehicle.get('speed_cm_s', 0)) > 1 or (loaded and loaded != row['pallet']):
                raise ValueError('차량 정지 상태와 적재 팔레트를 확인하세요')
            if not loaded and vehicle.get('emergency_stop'):
                raise ValueError('비상 정지를 먼저 확인하세요')
            if not loaded and (not source or source.get('pallet') != row['pallet']):
                raise ValueError('출발 위치에서 해당 팔레트를 확인할 수 없습니다')
            if loaded and not row['destination'].startswith('OUTBOUND-'):
                raise ValueError('적재된 차량의 이 목적지는 현장 확인이 필요합니다')
            if any(j['pallet'] == row['pallet'] and j['status'] not in TERMINAL for j in self.rows()):
                raise ValueError('해당 팔레트에 진행 중인 작업이 있습니다')
            now = time.time()
            new_id = uuid.uuid4().hex[:12]
            other_work = any(j['id'] != row['id'] and j['vehicle_id'] == row['vehicle_id'] and
                             j['status'] not in TERMINAL for j in self.rows())
            if not loaded and any(j['id'] != row['id'] and j['vehicle_id'] == row['vehicle_id'] and
                                  j['status'] in ACTIVE for j in self.rows()):
                raise ValueError('차량이 다른 작업을 수행 중입니다')
            if not loaded and row['vehicle_id'] in self.vehicle_resets:
                raise ValueError('차량 초기화 응답을 기다리는 중입니다')
            self.db.execute("UPDATE jobs SET archived=1 WHERE id=?", (job_id,))
            if loaded:
                self.db.execute("INSERT INTO jobs(id,pallet,destination,status,session,created,updated,mode,source,vehicle_id,priority,message) VALUES(?,?,?,'preparing_outbound',?,?,?,'auto',?,?,0,?)",
                                (new_id, row['pallet'], row['destination'], self.session, now, now, row['source'], row['vehicle_id'], '적재 상태 확인 후 출고 이동 재개 준비'))
            elif other_work:
                self.db.execute("INSERT INTO jobs(id,pallet,destination,status,created,updated,mode,source,vehicle_id,priority,deferred,message) VALUES(?,?,?,'queued',?,?,'auto',?,?,0,1,?)",
                                (new_id, row['pallet'], row['destination'], now, now, row['source'], row['vehicle_id'], '다른 작업 완료 후 재시도'))
            elif row['source'].startswith('INBOUND-'):
                receipt = self.db.execute("SELECT id FROM receipts WHERE pallet=? AND session=? AND status='spawned' AND archived=0", (row['pallet'], self.session)).fetchone()
                if receipt:
                    self.db.execute("UPDATE receipts SET status='cancelling',message='remove_failed_inbound' WHERE id=?", (receipt['id'],))
            if not loaded:
                has_other_work = any(j['id'] != row['id'] and j['status'] not in TERMINAL for j in self.rows())
                self.vehicle_resets[row['vehicle_id']] = {'id': uuid.uuid4().hex, 'vehicle_id': row['vehicle_id'],
                                                          'return_home': not has_other_work}
            self.db.commit()
            return {'ok': True, 'id': new_id if loaded or other_work else None, 'action': 'resume_loaded' if loaded else 'deferred' if other_work else 'removed'}

    def retry_failed_job(self, job_id):
        """Retry the same transport intent without deleting or moving cargo."""
        with self.lock:
            row = self.db.execute("SELECT rowid AS enqueue_order,* FROM jobs WHERE id=? AND archived=0", (job_id,)).fetchone()
            if not row or row['mode'] != 'auto' or row['status'] != 'failed':
                raise ValueError('재시도할 실패 작업을 찾을 수 없습니다')
            if not self.online() or row['session'] != self.snapshot.get('session'):
                raise ValueError('현재 Factory 연결과 작업 상태를 확인하세요')
            vehicle = next((v for v in self.snapshot.get('simulation', {}).get('fleet', []) if v.get('id') == row['vehicle_id']), None)
            if not vehicle or vehicle.get('emergency_stop') or abs(vehicle.get('speed_cm_s', 0)) > 1:
                raise ValueError('차량 정지와 비상 정지 해제를 확인하세요')
            loaded = vehicle.get('loaded') or ''
            if loaded and loaded != row['pallet']:
                raise ValueError('차량에 다른 화물이 적재되어 있습니다')
            if any(j['id'] != job_id and j['status'] not in TERMINAL and
                   (j['pallet'] == row['pallet'] or j['vehicle_id'] == row['vehicle_id'] or j['destination'] == row['destination']) for j in self.rows()):
                raise ValueError('같은 차량·화물·목적지에 진행 중인 작업이 있습니다')
            destination = next((s for s in self.snapshot.get('slots', []) if s.get('id') == row['destination']), None)
            if not destination or destination.get('occupied') or destination.get('blocked'):
                raise ValueError('목적지의 빈 공간을 확인하세요')
            if not loaded:
                source = next((s for s in self.snapshot.get('slots', []) if s.get('id') == row['source']), None)
                if not source or source.get('pallet') != row['pallet']:
                    raise ValueError('출발 위치에서 원래 팔레트를 확인할 수 없습니다')
            new_id, now = uuid.uuid4().hex[:12], time.time()
            status = 'resuming_loaded' if loaded else 'queued'
            self.db.execute('UPDATE jobs SET archived=1 WHERE id=?', (job_id,))
            self.db.execute("INSERT INTO jobs(id,pallet,destination,status,session,created,updated,mode,source,vehicle_id,priority,message,request_order) VALUES(?,?,?,?,?,?,?,'auto',?,?,?,?,?)",
                            (new_id, row['pallet'], row['destination'], status, self.session if loaded else None,
                             row['created'], now, row['source'], row['vehicle_id'], row['priority'], '동일 작업 재시도', row['request_order'] or row['enqueue_order']))
            self.db.commit()
            return {'ok': True, 'id': new_id, 'action': 'retry_loaded' if loaded else 'retry_pickup'}

    def control(self, data):
        with self.lock:
            action = data.get('action')
            if action not in {'patrol', 'pickup', 'map', 'fleet'}:
                raise ValueError('알 수 없는 Factory 조작입니다')
            if not self.online():
                raise ValueError('Factory 연결을 먼저 확인하세요')
            if self.control_command:
                raise ValueError('이전 조작 적용을 기다리는 중입니다')
            self.control_command = {'id': uuid.uuid4().hex, 'action': action}
            return {'ok': True, 'id': self.control_command['id']}

    def dismiss_vehicle_reset(self, data):
        with self.lock:
            vehicle_id = data.get('vehicle_id')
            if isinstance(vehicle_id, bool) or not isinstance(vehicle_id, int) or vehicle_id not in self.vehicle_resets:
                raise ValueError('초기화 대기 차량이 없습니다')
            vehicle = next((v for v in self.snapshot.get('simulation', {}).get('fleet', []) if v.get('id') == vehicle_id), None)
            if not self.online() or not vehicle or vehicle.get('loaded') or vehicle.get('emergency_stop') or abs(vehicle.get('speed_cm_s', 0)) > 1 or not vehicle.get('available_for_auto_job', False):
                raise ValueError('차량의 정지·미적재·대기 상태 확인 후 삭제할 수 있습니다')
            del self.vehicle_resets[vehicle_id]
            return {'ok': True}

    def archive(self, data):
        """Remove finished records from the monitor, retaining the audit rows and live cargo."""
        with self.lock:
            kind = data.get('kind')
            if kind not in {'jobs', 'receipts'}:
                raise ValueError('정리할 목록을 확인하세요')
            record_id = data.get('id')
            if record_id is not None and (not isinstance(record_id, str) or not record_id):
                raise ValueError('목록 번호를 확인하세요')
            candidates = list(self.db.execute(f'SELECT * FROM {kind} WHERE archived=0' + (' AND id=?' if record_id else ''), (record_id,) if record_id else ()))
            if kind == 'receipts':
                removed = 0
                for receipt in candidates:
                    if receipt['status'] in ('waiting', 'pending') or (receipt['status'] == 'spawned' and self.db.execute("SELECT 1 FROM jobs WHERE pallet=? AND status='queued'", (receipt['pallet'],)).fetchone()):
                        try:
                            self.cancel_waiting_receipt(receipt['id'])
                            removed += 1
                        except ValueError:
                            pass
                    elif receipt['status'] not in ('pending', 'cancelling') and not self.db.execute("SELECT 1 FROM jobs WHERE pallet=? AND status NOT IN ('completed','failed','cancelled','interrupted')", (receipt['pallet'],)).fetchone():
                        self.db.execute('UPDATE receipts SET archived=1 WHERE id=?', (receipt['id'],))
                        removed += 1
                if record_id and not removed:
                    raise ValueError('생성 중이거나 배차된 작업은 취소 및 차량 정지 확인이 필요합니다')
                self.db.commit()
                return {'ok': True, 'removed': removed}
            active_pallets = {row['pallet'] for row in self.db.execute("SELECT pallet FROM jobs WHERE status NOT IN ('completed','failed','cancelled','interrupted')")}
            eligible = [row['id'] for row in candidates if (row['status'] in TERMINAL if kind == 'jobs' else row['status'] not in {'pending','waiting'} and row['pallet'] not in active_pallets)]
            if record_id and not eligible:
                raise ValueError('진행 중이거나 생성 대기 중인 기록은 먼저 취소·완료한 뒤 삭제하세요')
            self.db.executemany(f'UPDATE {kind} SET archived=1 WHERE id=?', ((key,) for key in eligible))
            self.db.commit()
            return {'ok': True, 'removed': len(eligible)}

    def charging(self, data):
        with self.lock:
            if not self.online():
                raise ValueError("Factory 연결을 먼저 확인하세요")
            action = data.get("action")
            if action not in {"request", "cancel"}:
                raise ValueError("충전 명령을 확인하세요")
            self.charging_command = {"id": uuid.uuid4().hex, "action": action}
            return {"ok": True, "id": self.charging_command["id"]}

    def battery_test(self, data):
        with self.lock:
            if not self.online():
                raise ValueError("Factory 연결을 먼저 확인하세요")
            percent = data.get("percent")
            if isinstance(percent, bool) or not isinstance(percent, (float, int)) or not math.isfinite(percent) or not 0 <= percent <= 100:
                raise ValueError("테스트 잔량은 0~100 사이 숫자로 입력하세요")
            battery = self.snapshot.get("battery", {})
            if "percent" not in battery:
                raise ValueError("배터리 상태를 먼저 연결하세요")
            if battery.get("state") in {"connecting", "charging", "disconnecting"} or battery.get("contacts_connected"):
                raise ValueError("충전을 취소하고 접점이 해제된 뒤 테스트하세요")
            if self.battery_test_command:
                raise ValueError("이전 잔량 변경이 반영되는 중입니다")
            self.battery_test_command = {"id": uuid.uuid4().hex, "percent": float(percent)}
            return {"ok": True, "id": self.battery_test_command["id"]}

    def sync(self, data):
        with self.lock:
            session = str(data.get("session", ""))
            if not session:
                raise ValueError("session is required")
            if self.session and session != self.session and self.online():
                raise ValueError("이미 연결된 지게차 세션이 있습니다")
            if session != self.session:
                self.db.execute("UPDATE jobs SET status='interrupted', message='시뮬레이션 재시작 후 현장 확인 필요', updated=? "
                                "WHERE status IN ('assigned','picking','preparing_outbound','resuming_loaded','moving','unloading','withdrawing') AND session<>?",
                                (time.time(), session))
            if self.session and session != self.session:
                self.charging_command = None
                self.battery_test_command = None
                self.fleet_count_command = None
                self.vehicle_resets.clear()
            self.db.execute("UPDATE receipts SET status='interrupted',message='플레이 재시작: 이전 생성 명령 중단' WHERE status IN ('pending','waiting','cancelling') AND session<>?", (session,))
            self.session = session
            inbound_ack = data.get('inbound_ack')
            cancel_ack = data.get('inbound_cancel_ack')
            if isinstance(cancel_ack, str):
                cancel_receipt = self.db.execute("SELECT pallet,message FROM receipts WHERE id=? AND session=? AND status='cancelling'", (cancel_ack, session)).fetchone()
                if cancel_receipt and (cancel_receipt['message'] != 'remove_failed_inbound' or
                                       not any(p.get('id') == cancel_receipt['pallet'] for p in data.get('pallets', []))):
                    self.db.execute("UPDATE receipts SET status='cancelled',archived=1,message='생성 취소 확인' WHERE id=? AND session=? AND status='cancelling'", (cancel_ack, session))
            if isinstance(inbound_ack, dict) and inbound_ack.get('status') in {'spawned', 'failed'}:
                receipt = self.db.execute("SELECT * FROM receipts WHERE id=? AND session=? AND status='pending'", (inbound_ack.get('id'), session)).fetchone()
                if receipt:
                    verified = any(p.get('id') == receipt['pallet'] for p in data.get('pallets', []))
                    status = 'spawned' if inbound_ack['status'] == 'spawned' and verified else 'failed'
                    self.db.execute("UPDATE receipts SET status=?,message=? WHERE id=?", (status, str(inbound_ack.get('message', ''))[:500], receipt['id']))
            if self.charging_command and data.get("charge_ack") == self.charging_command["id"]:
                self.charging_command = None
            if self.battery_test_command and data.get("battery_test_ack") == self.battery_test_command["id"]:
                self.battery_test_command = None
            if self.fleet_count_command and data.get('fleet_count_ack') == self.fleet_count_command['id']:
                self.fleet_count_command = None
            self.snapshot = data
            self.seen = time.time()
            reset_ack = data.get('vehicle_reset_ack')
            for vehicle_id, command in list(self.vehicle_resets.items()):
                if command['id'] == reset_ack:
                    del self.vehicle_resets[vehicle_id]
            report = data.get("report")
            if self.control_command and data.get('control_ack') == self.control_command['id']:
                self.control_command = None
            if report:
                row = self.db.execute("SELECT * FROM jobs WHERE id=? AND session=?",
                                      (report.get("id"), session)).fetchone()
                status = report.get("status")
                if row and row["status"] not in TERMINAL and status in STAGES:
                    if status == "completed":
                        slot = next((s for s in data.get("slots", []) if s["id"] == row["destination"]), None)
                        if not slot or slot.get("pallet") != row["pallet"] or data.get("loaded"):
                            status = "failed"
                            report = dict(report, message="하역 완료 보고와 실제 선반 위치가 일치하지 않습니다")
                    self.db.execute("UPDATE jobs SET status=?,message=?,updated=? WHERE id=?",
                                    (status, str(report.get("message", ""))[:500], self.seen, row["id"]))
            auto_ack = []
            for auto_report in data.get('auto_reports', []):
                row = self.db.execute("SELECT * FROM jobs WHERE id=? AND session=? AND mode='auto'", (auto_report.get('id'), session)).fetchone()
                status = auto_report.get('status')
                if not row or row['status'] in TERMINAL or status not in STAGES:
                    continue
                if status == 'completed':
                    slot = next((s for s in data.get('slots', []) if s['id'] == row['destination']), None)
                    vehicle = next((v for v in data.get('simulation', {}).get('fleet', []) if v.get('id') == row['vehicle_id']), None)
                    if not slot or slot.get('pallet') != row['pallet'] or not vehicle or vehicle.get('loaded'):
                        status = 'failed'
                        auto_report = dict(auto_report, message='하역 완료 보고와 목적지 선반·차량 적재 상태가 일치하지 않습니다')
                self.db.execute('UPDATE jobs SET status=?,message=?,updated=? WHERE id=?',
                                (status, str(auto_report.get('message', ''))[:500], self.seen, row['id']))
                if status in TERMINAL:
                    auto_ack.append(row['id'])
            current = self.db.execute("SELECT COALESCE(request_order,rowid) AS enqueue_order,* FROM jobs WHERE mode='manual' AND session=? AND status IN "
                                      "('assigned','moving','unloading','withdrawing') LIMIT 1", (session,)).fetchone()
            battery = data.get("battery", {})
            battery_available = battery.get("percent", 100) > battery.get("low_threshold", 20) and battery.get("state") not in {"waiting", "returning", "connecting", "charging", "disconnecting"}
            if current is None and data.get("ready") and battery_available and not report and not self.charging_command and not self.battery_test_command:
                for row in self.db.execute("SELECT * FROM jobs WHERE status='queued' AND mode='manual' ORDER BY created"):
                    if row["pallet"] != data.get("loaded"):
                        continue
                    slot = next((s for s in data.get("slots", []) if s["id"] == row["destination"]), None)
                    if slot and not slot.get("occupied"):
                        self.db.execute("UPDATE jobs SET status='assigned',session=?,updated=?,transport_started=? WHERE id=?",
                                        (session, self.seen, self.seen, row["id"]))
                        current = self.db.execute("SELECT COALESCE(request_order,rowid) AS enqueue_order,* FROM jobs WHERE id=?", (row["id"],)).fetchone()
                        break
            self.queue_waiting_inbound(data)
            self.queue_inbound_storage(data)
            busy = {j['vehicle_id'] for j in self.rows() if j['mode'] == 'auto' and j['status'] in ACTIVE}
            busy.update(self.vehicle_resets)
            # Terminal failures release the vehicle. Live load state still
            # prevents assigning a second job to a truck carrying a pallet.
            vehicles = {v.get('id'): v for v in data.get('simulation', {}).get('fleet', [])}
            occupied_zones = set().union(*(self.active_traffic_zones(j)
                                           for j in self.rows() if j['mode'] == 'auto' and j['status'] in ACTIVE))
            pending = list(self.db.execute("SELECT COALESCE(request_order,rowid) AS enqueue_order,* FROM jobs WHERE mode='auto' AND status='queued' ORDER BY priority DESC, created, enqueue_order"))
            def wait_for(row, reason):
                if row['message'] != reason:
                    self.db.execute('UPDATE jobs SET message=?,updated=? WHERE id=?', (reason, self.seen, row['id']))
            while pending:
                row = pending.pop(0)
                if row['pause_requested']:
                    continue
                if row['deferred'] and any(j['id'] != row['id'] and j['vehicle_id'] == row['vehicle_id'] and
                                           j['status'] not in TERMINAL and
                                           (not j['deferred'] or j['created'] < row['created']) for j in self.rows()):
                    wait_for(row, '같은 차량의 우선 작업 완료 대기')
                    continue
                job_zones = self.traffic_zones(row['source'], row['source'])
                if job_zones & occupied_zones:
                    wait_for(row, '출발 작업 구역 사용 중: 구역이 비면 자동 배차')
                    continue
                vehicle_id = row['vehicle_id']
                if vehicle_id == 0:
                    next_vehicle = getattr(self, 'next_auto_vehicle_id', 1)
                    # Unspecified legacy requests may use the lead vehicle;
                    # parked vehicles 2/3 only leave on an explicit assignment.
                    ordered_ids = sorted((id for id in vehicles if id == 1),
                                         key=lambda id: (id - next_vehicle) % 3)
                    vehicle_id = next((id for id in ordered_ids
                                       if id not in busy and not vehicles[id].get('loaded')
                                       and vehicles[id].get('available_for_auto_job', True)
                                       and (id != 1 or current is None)), None)
                    if vehicle_id is None:
                        wait_for(row, '기본 차량 배정 대기')
                        continue
                vehicle = vehicles.get(vehicle_id)
                if vehicle_id in busy or not vehicle or vehicle.get('loaded') or not vehicle.get('available_for_auto_job', True):
                    wait_for(row, f'F-{vehicle_id:02d} 차량 상태 또는 기존 작업 완료 대기')
                    continue
                if vehicle.get('charging_state') in {'waiting', 'returning', 'connecting', 'charging', 'disconnecting'}:
                    wait_for(row, f'F-{vehicle_id:02d} 충전 상태 대기')
                    continue
                if vehicle_id == 1 and (current or not battery_available or self.charging_command or self.battery_test_command):
                    wait_for(row, 'F-01 수동 운반 또는 충전 상태 대기')
                    continue
                start = next((s for s in data.get('slots', []) if s['id'] == row['source']), None)
                finish = next((s for s in data.get('slots', []) if s['id'] == row['destination']), None)
                if not start or start.get('pallet') != row['pallet'] or not finish or finish.get('occupied') or finish.get('blocked'):
                    self.db.execute("UPDATE jobs SET status='failed',message='출발 또는 목적지 선반 상태가 변경됨',updated=? WHERE id=?", (self.seen, row['id']))
                    continue
                dispatch_order = self.db.execute('SELECT COALESCE(MAX(dispatch_order),0)+1 FROM jobs').fetchone()[0]
                self.db.execute("UPDATE jobs SET status='assigned',session=?,updated=?,transport_started=?,vehicle_id=?,dispatch_order=? WHERE id=?", (session, self.seen, self.seen, vehicle_id, dispatch_order, row['id']))
                busy.add(vehicle_id)
                self.next_auto_vehicle_id = vehicle_id % 3 + 1
                occupied_zones.update(job_zones)
            auto_jobs = [dict(row) for row in self.db.execute("SELECT COALESCE(request_order,rowid) AS enqueue_order,* FROM jobs WHERE mode='auto' AND session=? AND status IN ('assigned','picking','preparing_outbound','resuming_loaded','moving','unloading','withdrawing')", (session,))]
            self.db.commit()
            receipt = self.db.execute("SELECT * FROM receipts WHERE status='pending' AND session=? ORDER BY created LIMIT 1", (session,)).fetchone()
            queued_work_waiting = self.db.execute("SELECT 1 FROM jobs WHERE mode='auto' AND status='queued' AND pause_requested=0 LIMIT 1").fetchone() is not None
            cancellation = self.db.execute("SELECT id,pallet,CASE WHEN message='remove_failed_inbound' THEN 1 ELSE 0 END AS remove_physical FROM receipts WHERE status='cancelling' AND session=? ORDER BY created,rowid LIMIT 1", (session,)).fetchone()
            return {"inbound_command": dict(receipt) if receipt else None, "inbound_cancel": dict(cancellation) if cancellation else None, "job": dict(current) if current else None, "ack": report.get("id") if report else None, "charging_command": self.charging_command, "battery_test_command": self.battery_test_command, "fleet_count_command": self.fleet_count_command, "control_command": self.control_command, "auto_jobs": auto_jobs, "auto_ack": auto_ack, "queued_work_waiting": queued_work_waiting, "vehicle_reset": next(iter(self.vehicle_resets.values()), None)}


class Handler(BaseHTTPRequestHandler):
    def reply(self, status, data, content_type="application/json; charset=utf-8"):
        body = json.dumps(data, ensure_ascii=False).encode() if content_type.startswith("application/json") else data
        self.send_response(status)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        if self.path == "/":
            self.reply(200, Path(__file__).with_name("index.html").read_bytes(), "text/html; charset=utf-8")
        elif self.path == "/api/health":
            self.reply(200, {"service": "LiftforkTransport", "project_root": str(Path(__file__).resolve().parents[2]), "features": ["zone-storage", "outbound-by-id", "outbound-by-rack-pallet"]})
        elif self.path == "/api/state":
            self.reply(200, self.server.coordinator.state())
        else:
            self.reply(404, {"error": "not found"})

    def do_POST(self):
        try:
            size = int(self.headers.get("Content-Length", "0"))
            if size <= 0 or size > 2_000_000:
                raise ValueError("invalid body size")
            data = json.loads(self.rfile.read(size))
            if not isinstance(data, dict):
                raise ValueError("invalid body")
            if self.path == "/api/sync":
                result = self.server.coordinator.sync(data)
            elif self.path == "/api/battery-test":
                result = self.server.coordinator.battery_test(data)
            elif self.path == "/api/charging":
                result = self.server.coordinator.charging(data)
            elif self.path == "/api/outbound":
                result = self.server.coordinator.outbound(data)
            elif self.path == "/api/inbound":
                result = self.server.coordinator.inbound(data)
            elif self.path.startswith("/api/receipts/") and self.path.endswith("/cancel"):
                result = self.server.coordinator.cancel_waiting_receipt(self.path.split("/")[3])
            elif self.path.startswith("/api/receipts/") and self.path.endswith("/cleanup"):
                result = self.server.coordinator.cleanup_cancelled_inbound(self.path.split("/")[3])
            elif self.path == "/api/history":
                result = self.server.coordinator.archive(data)
            elif self.path == "/api/reset-dismiss":
                result = self.server.coordinator.dismiss_vehicle_reset(data)
            elif self.path == "/api/fleet-count":
                result = self.server.coordinator.set_fleet_count(data)
            elif self.path == "/api/auto-jobs":
                result = self.server.coordinator.create_auto(data)
            elif self.path == "/api/control":
                result = self.server.coordinator.control(data)
            elif self.path == "/api/jobs":
                result = self.server.coordinator.create(data)
            elif self.path.startswith("/api/jobs/") and self.path.endswith("/defer"):
                result = self.server.coordinator.defer_failed_pickup(self.path.split("/")[3])
            elif self.path.startswith("/api/jobs/") and self.path.endswith("/retry"):
                result = self.server.coordinator.retry_failed_job(self.path.split("/")[3])
            elif self.path.startswith("/api/jobs/") and self.path.endswith("/discard"):
                result = self.server.coordinator.discard_queued_outbound(self.path.split("/")[3])
            elif self.path.startswith("/api/jobs/") and self.path.endswith("/cancel"):
                result = self.server.coordinator.cancel(self.path.split("/")[3])
            elif self.path.startswith("/api/jobs/") and self.path.endswith("/pause"):
                result = self.server.coordinator.pause(self.path.split("/")[3])
            elif self.path.startswith("/api/jobs/") and self.path.endswith("/resume"):
                result = self.server.coordinator.pause(self.path.split("/")[3], resume=True)
            else:
                self.reply(404, {"error": "not found"})
                return
            self.reply(200, result)
        except (ValueError, KeyError, TypeError) as error:
            self.reply(400, {"error": str(error)})

    def log_message(self, *_):
        pass


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--port", type=int, default=8765)
    parser.add_argument("--database", default=str(Path(__file__).parents[2] / "Saved" / "transport.sqlite"))
    args = parser.parse_args()
    Path(args.database).parent.mkdir(parents=True, exist_ok=True)
    httpd = ThreadingHTTPServer(("127.0.0.1", args.port), Handler)
    httpd.coordinator = Coordinator(args.database)
    print(f"운반 작업 화면 http://127.0.0.1:{args.port}", flush=True)
    try:
        httpd.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        httpd.server_close()

