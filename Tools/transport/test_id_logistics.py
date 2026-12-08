import copy
import tempfile
import unittest
from pathlib import Path
from server import Coordinator


class IdLogisticsTests(unittest.TestCase):
    def setUp(self):
        self.c = Coordinator(':memory:')
        self.data = dict(session='test', ready=False, loaded='', pallets=[],
                         simulation={'fleet': [{'id': 1, 'loaded': ''}]}, slots=[])
        for zone, letter in enumerate('ABCDEF', 1):
            self.data['slots'] += [dict(id=f'INBOUND-{zone:02d}-{cell:02d}', kind='inbound', occupied=False, pallet='') for cell in range(1, 3)]
            self.data['slots'] += [dict(id=f'{letter}-{cell:02d}', occupied=False, pallet='') for cell in range(1, 5)]
        self.data['slots'] += [dict(id=f'OUTBOUND-{n:02d}', kind='outbound', occupied=False, pallet='') for n in (1, 2)]
        self.sync()

    def tearDown(self):
        self.c.db.close()

    def test_outbound_by_live_pallet_or_rack_without_receipt(self):
        for request in ({'pallet': 'P-071'}, {'source': 'a-01'}):
            with self.subTest(request=request):
                self.c.db.execute('DELETE FROM jobs')
                self.slot('A-01').update(occupied=True, pallet='P-071')
                self.sync()
                result = self.c.outbound(request)
                self.assertEqual(result['source'], 'A-01')
                self.assertEqual(result['pallet'], 'P-071')
                response = self.sync()
                job = next(j for j in response['auto_jobs'] if j['id'] == result['id'])
                self.assertEqual(job['vehicle_id'], 1)
                self.assertEqual(job['status'], 'assigned')

    def test_outbound_preparation_remains_assigned_and_visible(self):
        self.slot('A-01').update(occupied=True, pallet='P-071')
        self.sync()
        job = self.c.outbound({'source': 'A-01'})['id']
        self.sync()
        self.data['auto_reports'] = [dict(id=job, status='preparing_outbound', message='withdrawing')]
        response = self.sync()
        self.assertEqual(response['auto_jobs'][0]['status'], 'preparing_outbound')
        self.assertEqual(next(j for j in self.c.state()['jobs'] if j['id'] == job)['status'], 'preparing_outbound')
        self.assertEqual(self.c.state()['slots'][-2]['reserved_by'], job)

    def test_loaded_outbound_failure_can_resume_same_vehicle(self):
        self.slot('A-01').update(occupied=True, pallet='P-071')
        self.sync()
        job = self.c.outbound({'source': 'A-01'})['id']
        self.sync()
        self.data['auto_reports'] = [dict(id=job, status='failed')]
        self.data['simulation']['fleet'][0].update(loaded='P-071', speed_cm_s=0, available_for_auto_job=False)
        self.slot('A-01').update(occupied=False, pallet='')
        self.sync()
        del self.data['auto_reports']
        resumed = self.c.defer_failed_pickup(job)['id']
        work = next(j for j in self.sync()['auto_jobs'] if j['id'] == resumed)
        self.assertEqual((work['vehicle_id'], work['status'], work['pallet']), (1, 'preparing_outbound', 'P-071'))

    def test_inbound_and_outbound_alternate_when_both_wait(self):
        self.data['battery'] = {'percent': 10}
        self.slot('C-01').update(occupied=True, pallet='OUT-1')
        self.sync()
        first = self.receive(1)
        second = self.receive(2)
        out = self.c.outbound({'source': 'C-01'})
        self.data['battery'] = {'percent': 100}
        self.sync()
        assigned = next(j for j in self.c.rows() if j['status'] == 'assigned')
        self.assertEqual(assigned['pallet'], first['pallet'])
        self.c.db.execute("UPDATE jobs SET status='completed' WHERE id=?", (assigned['id'],))
        self.c.db.commit()
        self.sync()
        assigned = next(j for j in self.c.rows() if j['status'] == 'assigned')
        self.assertEqual(assigned['id'], out['id'])
        self.assertEqual(next(j for j in self.c.rows() if j['pallet'] == second['pallet'])['status'], 'queued')

    def test_outbound_rejects_empty_or_stale_rack(self):
        self.slot('A-01').update(occupied=True, pallet='P-071')
        self.sync()
        with self.assertRaises(ValueError):
            self.c.outbound({'source': 'A-02'})
        self.slot('A-01').update(occupied=False, pallet='')
        self.sync()
        with self.assertRaises(ValueError):
            self.c.outbound({'pallet': 'P-071'})

    def sync(self):
        return self.c.sync(copy.deepcopy(self.data))

    def slot(self, key):
        return next(s for s in self.data['slots'] if s['id'] == key)

    def receive(self, zone, priority=1):
        r = self.c.inbound(dict(item='test cargo', mass_kg=100, zone=zone, priority=priority))
        self.data['pallets'].append(dict(id=r['pallet']))
        self.slot(r['bay']).update(occupied=True, pallet=r['pallet'])
        self.data['inbound_ack'] = dict(id=r['id'], status='spawned')
        self.sync()
        return r

    def test_six_mappings_reserve_unique_slots_and_one_vehicle(self):
        receipts = [self.receive(zone) for zone in range(1, 7)]
        jobs = {j['pallet']: j for j in self.c.rows()}
        for r, letter in zip(receipts, 'ABCDEF'):
            self.assertTrue(jobs[r['pallet']]['destination'].startswith(letter + '-'))
        self.assertEqual(len(self.sync()['auto_jobs']), 1)
        self.assertEqual(sum(j['status'] == 'queued' for j in self.c.rows()), 5)
        self.sync()
        self.assertEqual(len(self.c.rows()), 6)

    def test_selected_zone_has_two_positions_no_spillover(self):
        for _ in range(2):
            self.assertTrue(self.c.inbound(dict(item='cargo', mass_kg=10, zone=2))['bay'].startswith('INBOUND-02-'))
        with self.assertRaises(ValueError):
            self.c.inbound(dict(item='cargo', mass_kg=10, zone=2))
        for zone in [0, 7, True, 'A']:
            with self.assertRaises(ValueError):
                self.c.inbound(dict(item='cargo', mass_kg=10, zone=zone))

    def test_full_row_waits_then_retries_without_duplicate_or_other_row(self):
        for s in self.data['slots']:
            if s['id'].startswith('B-'):
                s.update(occupied=True, pallet='existing')
        self.sync()
        r = self.receive(2)
        self.assertEqual(self.c.rows(), [])
        self.assertIn('빈칸 대기', self.c.state()['receipts'][0]['message'])
        self.slot('B-02').update(occupied=False, pallet='')
        self.sync(); self.sync()
        self.assertEqual(len(self.c.rows()), 1)
        self.assertEqual(self.c.rows()[0]['destination'], 'B-02')
        self.assertEqual(self.c.rows()[0]['pallet'], r['pallet'])

    def test_same_row_multiple_receipts_get_distinct_destinations(self):
        for _ in range(2):
            self.receive(1)
        self.assertEqual(len({j['destination'] for j in self.c.rows()}), 2)
        self.assertEqual(len(self.sync()['auto_jobs']), 1)

    def test_inbound_chooses_lowest_available_unreserved_rack(self):
        self.slot('A-01').update(occupied=True, pallet='existing')
        self.data['slots'].reverse()
        self.sync()
        receipt = self.receive(1)
        job = next(j for j in self.c.rows() if j['pallet'] == receipt['pallet'])
        self.assertEqual(job['destination'], 'A-02')

    def test_three_vehicles_dispatch_inbound_and_outbound_without_overbooking(self):
        self.data['simulation']['fleet'] = [{'id': n, 'loaded': ''} for n in (1, 2, 3)]
        self.sync()
        first = self.receive(1)
        second = self.receive(2)
        self.slot('C-01').update(occupied=True, pallet='STORED-01')
        self.data['pallets'].append(dict(id='STORED-01'))
        self.c.db.execute("INSERT INTO receipts(id,pallet,item,mass,bay,session,status,created) VALUES(?,?,?,?,?,?,?,?)",
                          ('receipt-stored', 'STORED-01', 'stored cargo', 100, 'INBOUND-03-01', 'test', 'spawned', 1))
        self.c.db.commit()
        self.sync()
        self.c.outbound(dict(receipt_id='receipt-stored', priority=2))
        jobs = self.sync()['auto_jobs']
        self.assertEqual({j['vehicle_id'] for j in jobs}, {1, 2, 3})
        self.assertEqual({j['pallet'] for j in jobs}, {first['pallet'], second['pallet'], 'STORED-01'})
        self.assertEqual(len({j['destination'] for j in jobs}), 3)

    def test_priority_orders_waiting_jobs_before_vehicle_assignment(self):
        self.data['simulation']['fleet'] = [{'id': n, 'loaded': ''} for n in (1, 2, 3)]
        self.data['battery'] = {'percent': 10}
        self.sync()
        normal = self.receive(1)
        low = self.receive(2, priority=0)
        high = self.receive(3, priority=2)
        self.data['battery']['percent'] = 100
        jobs = self.sync()['auto_jobs']
        self.assertEqual({j['pallet']: j['vehicle_id'] for j in jobs},
                         {high['pallet']: 1, normal['pallet']: 2, low['pallet']: 3})

    def test_id_roundtrip_and_physical_completion_verification(self):
        receipt = self.receive(3)
        job = self.c.rows()[0]
        self.slot(receipt['bay']).update(occupied=False, pallet='')
        self.slot(job['destination']).update(occupied=True, pallet=receipt['pallet'])
        self.data['auto_reports'] = [dict(id=job['id'], status='completed')]
        self.sync()
        request = self.c.outbound(dict(receipt_id=receipt['id']))
        with self.assertRaises(ValueError):
            self.c.outbound(dict(receipt_id=receipt['id']))
        self.assertEqual(request['destination'], 'OUTBOUND-01')
        assigned = self.sync()['auto_jobs']
        self.assertEqual(len(assigned), 1)
        self.assertEqual(assigned[0]['source'], job['destination'])
        self.slot(job['destination']).update(occupied=False, pallet='')
        self.slot(request['destination']).update(occupied=True, pallet=receipt['pallet'])
        self.data['auto_reports'] = [dict(id=request['id'], status='completed')]
        self.sync()
        self.assertEqual(next(j for j in self.c.rows() if j['id']==request['id'])['status'], 'completed')

    def test_outbound_full_blocked_unknown_and_offline(self):
        self.slot('A-01').update(occupied=True, pallet='P-001')
        self.slot('OUTBOUND-01')['blocked'] = True
        self.slot('OUTBOUND-02')['occupied'] = True
        self.sync()
        for key in ['P-001', 'unknown']:
            with self.assertRaises(ValueError): self.c.outbound(dict(receipt_id=key))
        self.c.seen = 0
        with self.assertRaises(ValueError): self.c.outbound(dict(receipt_id='P-001'))

    def test_receipt_id_and_job_survive_server_restart(self):
        with tempfile.TemporaryDirectory() as directory:
            path = str(Path(directory) / 'logistics.sqlite')
            saved = Coordinator(path)
            saved.sync(copy.deepcopy(self.data))
            receipt = saved.inbound(dict(item='cargo', mass_kg=20, zone=6))
            saved.db.close()
            restored = Coordinator(path)
            try:
                self.assertEqual(restored.state()['receipts'][0]['pallet'], receipt['pallet'])
                self.assertEqual(restored.state()['receipts'][0]['bay'], 'INBOUND-06-01')
            finally:
                restored.db.close()


if __name__ == '__main__':
    unittest.main()
