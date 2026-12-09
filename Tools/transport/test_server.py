import copy
import tempfile
import time
import unittest
from pathlib import Path
from server import Coordinator


class TransportTests(unittest.TestCase):
    def setUp(self):
        self.c = Coordinator(':memory:')
        self.data = dict(session='truck1', ready=False, loaded='',
                         pallets=[dict(id='P-001'), dict(id='P-002')],
                         slots=[dict(id='D-20', occupied=False, pallet=''),
                                dict(id='A-01', occupied=False, pallet='')])
        self.c.sync(copy.deepcopy(self.data))

    def tearDown(self):
        self.c.db.close()

    def job(self):
        return self.c.create(dict(pallet='P-001', destination='D-20'))['id']

    def assign(self):
        job = self.job()
        self.data.update(ready=True, loaded='P-001')
        self.assertEqual(self.c.sync(copy.deepcopy(self.data))['job']['id'], job)
        return job

    def test_duplicate_pallet_and_destination(self):
        self.job()
        for payload in [dict(pallet='P-001', destination='A-01'),
                        dict(pallet='P-002', destination='D-20')]:
            with self.assertRaises(ValueError):
                self.c.create(payload)

    def test_dispatch_requires_correct_load(self):
        self.job()
        self.data.update(ready=True, loaded='P-002')
        self.assertIsNone(self.c.sync(copy.deepcopy(self.data))['job'])

    def test_general_order_at_inbound_dispatches_automatic_pickup(self):
        data = dict(self.data)
        data['slots'] = [dict(id='INBOUND-01-01', kind='inbound', occupied=True, pallet='P-001'),
                         dict(id='A-01', occupied=False, pallet=''),
                         dict(id='B-01', occupied=True, pallet='P-002'), dict(id='B-02', occupied=False, pallet='')]
        data['simulation'] = dict(fleet=[dict(id=1, loaded='')])
        self.c.sync(copy.deepcopy(data))
        job = self.c.create(dict(pallet='P-001', destination='A-01'))['id']
        row = next(j for j in self.c.rows() if j['id'] == job)
        self.assertEqual((row['mode'], row['source'], row['vehicle_id']), ('auto', 'INBOUND-01-01', 0))
        response = self.c.sync(copy.deepcopy(data))
        self.assertEqual(response['auto_jobs'][0]['id'], job)
        self.assertEqual(response['auto_jobs'][0]['vehicle_id'], 1)

    def test_general_order_already_loaded_keeps_delivery_path(self):
        data = dict(self.data, loaded='P-001', ready=True)
        self.c.sync(copy.deepcopy(data))
        job = self.c.create(dict(pallet='P-001', destination='D-20'))['id']
        row = next(j for j in self.c.rows() if j['id'] == job)
        self.assertEqual(row['mode'], 'manual')
        self.assertEqual(self.c.sync(copy.deepcopy(data))['job']['id'], job)

    def test_auto_order_waits_for_vehicle_not_in_another_operation(self):
        data = dict(self.data)
        data['slots'] = [dict(id='INBOUND-01-01', kind='inbound', occupied=True, pallet='P-001'),
                         dict(id='A-01', occupied=False, pallet='')]
        data['simulation'] = dict(fleet=[dict(id=1, loaded='', available_for_auto_job=False)])
        self.c.sync(copy.deepcopy(data))
        job = self.c.create(dict(pallet='P-001', destination='A-01'))['id']
        self.assertEqual(self.c.sync(copy.deepcopy(data))['auto_jobs'], [])
        data['simulation']['fleet'][0]['available_for_auto_job'] = True
        self.assertEqual(self.c.sync(copy.deepcopy(data))['auto_jobs'][0]['id'], job)

    def test_unassigned_job_does_not_dispatch_parked_vehicles(self):
        data = dict(self.data)
        data['slots'] = [dict(id='INBOUND-01-01', kind='inbound', occupied=True, pallet='P-001'),
                         dict(id='A-01', occupied=False, pallet='')]
        data['simulation'] = dict(fleet=[dict(id=1, loaded='', available_for_auto_job=False),
                                         dict(id=2, loaded='', available_for_auto_job=True),
                                         dict(id=3, loaded='', available_for_auto_job=True)])
        self.c.sync(copy.deepcopy(data))
        job = self.c.create(dict(pallet='P-001', destination='A-01'))['id']
        self.assertEqual(self.c.sync(copy.deepcopy(data))['auto_jobs'], [])
        data['simulation']['fleet'][0]['available_for_auto_job'] = True
        assigned = self.c.sync(copy.deepcopy(data))['auto_jobs'][0]
        self.assertEqual((assigned['id'], assigned['vehicle_id']), (job, 1))

    def test_single_failed_pickup_is_removed_on_recovery(self):
        data = dict(self.data)
        data['slots'] = [dict(id='INBOUND-01-01', kind='inbound', occupied=True, pallet='P-001'),
                         dict(id='A-01', occupied=False, pallet='')]
        data['simulation'] = dict(fleet=[dict(id=3, loaded='', available_for_auto_job=True)])
        self.c.sync(copy.deepcopy(data))
        job = self.c.create(dict(pallet='P-001', destination='A-01'))['id']
        self.c.db.execute('UPDATE jobs SET vehicle_id=3 WHERE id=?', (job,))
        self.c.db.commit()
        self.assertEqual(self.c.sync(copy.deepcopy(data))['auto_jobs'][0]['vehicle_id'], 3)
        data['auto_reports'] = [dict(id=job, status='failed', message='opening missing')]
        self.c.sync(copy.deepcopy(data))
        data.pop('auto_reports')
        result = self.c.defer_failed_pickup(job)
        self.assertEqual(result['action'], 'removed')
        self.assertIsNone(result['id'])
        response = self.c.sync(copy.deepcopy(data))
        self.assertEqual(response['auto_jobs'], [])
        self.assertEqual(response['vehicle_reset']['vehicle_id'], 3)
        self.assertTrue(response['vehicle_reset']['return_home'])
        self.assertEqual(self.c.state()['resetting_vehicles'], [3])
        data['vehicle_reset_ack'] = response['vehicle_reset']['id']
        self.assertIsNone(self.c.sync(copy.deepcopy(data))['vehicle_reset'])
        self.assertEqual(self.c.state()['resetting_vehicles'], [])

    def test_reset_can_be_dismissed_only_when_vehicle_is_safely_idle(self):
        data = dict(self.data)
        data['simulation'] = dict(fleet=[dict(id=2, loaded='', speed_cm_s=0, available_for_auto_job=False)])
        self.c.sync(copy.deepcopy(data))
        self.c.vehicle_resets[2] = {'id': 'reset', 'vehicle_id': 2}
        with self.assertRaises(ValueError): self.c.dismiss_vehicle_reset({'vehicle_id': 2})
        data['simulation']['fleet'][0]['available_for_auto_job'] = True
        self.c.sync(copy.deepcopy(data))
        self.c.dismiss_vehicle_reset({'vehicle_id': 2})
        self.assertNotIn(2, self.c.state()['resetting_vehicles'])

    def test_failed_pickup_waits_for_other_vehicle_job(self):
        data = dict(self.data)
        data['slots'] = [dict(id='INBOUND-01-01', kind='inbound', occupied=True, pallet='P-001'),
                         dict(id='A-01', occupied=False, pallet=''),
                         dict(id='B-01', occupied=True, pallet='P-002'), dict(id='B-02', occupied=False, pallet='')]
        data['simulation'] = dict(fleet=[dict(id=1, loaded='', available_for_auto_job=True)])
        self.c.sync(copy.deepcopy(data))
        job = self.c.create(dict(pallet='P-001', destination='A-01'))['id']
        self.c.sync(copy.deepcopy(data))
        data['auto_reports'] = [dict(id=job, status='failed')]
        self.c.sync(copy.deepcopy(data)); data.pop('auto_reports')
        self.c.db.execute("INSERT INTO jobs(id,pallet,source,destination,status,created,updated,mode,vehicle_id) VALUES('other','P-002','B-01','B-02','queued',1,1,'auto',1)")
        self.c.db.commit()
        result = self.c.defer_failed_pickup(job)
        self.assertEqual(result['action'], 'deferred')
        retry = next(j for j in self.c.rows() if j['id'] == result['id'])
        self.assertEqual((retry['deferred'], retry['pause_requested']), (1, 0))
        self.c.sync(copy.deepcopy(data))
        self.assertEqual(next(j for j in self.c.rows() if j['id'] == retry['id'])['status'], 'queued')

    def test_defer_rejects_loaded_vehicle(self):
        data = dict(self.data)
        data['slots'] = [dict(id='INBOUND-01-01', kind='inbound', occupied=True, pallet='P-001'),
                         dict(id='A-01', occupied=False, pallet='')]
        data['simulation'] = dict(fleet=[dict(id=1, loaded='', available_for_auto_job=True)])
        self.c.sync(copy.deepcopy(data))
        job = self.c.create(dict(pallet='P-001', destination='A-01'))['id']
        self.c.sync(copy.deepcopy(data))
        data['auto_reports'] = [dict(id=job, status='failed')]
        data['simulation']['fleet'][0]['loaded'] = 'P-001'
        self.c.sync(copy.deepcopy(data))
        with self.assertRaises(ValueError):
            self.c.defer_failed_pickup(job)

    def test_occupied_destination(self):
        self.data['slots'][0]['occupied'] = True
        self.c.sync(copy.deepcopy(self.data))
        with self.assertRaises(ValueError):
            self.job()

    def test_verified_completion(self):
        job = self.assign()
        self.data.update(ready=False, loaded='', report=dict(id=job, status='completed'))
        self.data['slots'][0].update(occupied=True, pallet='P-001')
        result = self.c.sync(copy.deepcopy(self.data))
        self.assertEqual(result['ack'], job)
        self.assertEqual(self.c.rows()[0]['status'], 'completed')

    def test_false_completion_rejected(self):
        job = self.assign()
        self.data['report'] = dict(id=job, status='completed')
        self.c.sync(copy.deepcopy(self.data))
        self.assertEqual(self.c.rows()[0]['status'], 'failed')

    def test_active_cancel_keeps_reservation_until_ack(self):
        job = self.assign()
        self.c.cancel(job)
        self.assertEqual(self.c.state()['slots'][0]['reserved_by'], job)
        self.assertEqual(self.c.sync(copy.deepcopy(self.data))['job']['cancel_requested'], 1)
        self.data['report'] = dict(id=job, status='cancelled')
        self.c.sync(copy.deepcopy(self.data))
        self.assertIsNone(self.c.state()['slots'][0]['reserved_by'])

    def test_auto_job_pause_resume_and_drop_guard(self):
        self.c.db.execute("INSERT INTO jobs(id,pallet,destination,status,created,updated,mode,source,vehicle_id) "
                          "VALUES('auto-1','P-001','D-20','picking',0,0,'auto','A-01',1)")
        self.c.db.commit()
        self.c.pause('auto-1')
        self.assertEqual(self.c.state()['jobs'][0]['pause_requested'], 1)
        self.c.pause('auto-1', resume=True)
        self.assertEqual(self.c.state()['jobs'][0]['pause_requested'], 0)
        self.c.db.execute("UPDATE jobs SET status='unloading' WHERE id='auto-1'")
        with self.assertRaises(ValueError):
            self.c.pause('auto-1')

    def test_monitor_control_ack(self):
        command = self.c.control({'action': 'map'})
        self.assertEqual(self.c.sync(copy.deepcopy(self.data))['control_command']['id'], command['id'])
        with self.assertRaises(ValueError):
            self.c.control({'action': 'pickup'})
        self.data['control_ack'] = command['id']
        self.assertIsNone(self.c.sync(copy.deepcopy(self.data))['control_command'])

    def test_offline_blocks_creation(self):
        self.c.seen = time.time() - 6
        with self.assertRaises(ValueError):
            self.job()

    def test_second_live_session_rejected(self):
        self.data['session'] = 'truck2'
        with self.assertRaises(ValueError):
            self.c.sync(copy.deepcopy(self.data))

    def test_charge_command_ack_and_delivery(self):
        command = self.c.charging(dict(action='request'))
        result = self.c.sync(copy.deepcopy(self.data))
        self.assertEqual(result['charging_command']['id'], command['id'])
        self.assertEqual(self.c.sync(copy.deepcopy(self.data))['charging_command']['id'], command['id'])
        self.data['charge_ack'] = command['id']
        self.assertIsNone(self.c.sync(copy.deepcopy(self.data))['charging_command'])

    def test_pending_charge_blocks_dispatch(self):
        self.job()
        self.c.charging(dict(action='request'))
        self.data.update(ready=True, loaded='P-001')
        self.assertIsNone(self.c.sync(copy.deepcopy(self.data))['job'])

    def test_queued_auto_job_signals_charge_resumption(self):
        self.c.db.execute("INSERT INTO jobs(id,pallet,destination,status,created,updated,mode,source,vehicle_id) "
                          "VALUES('auto-charge','P-001','D-20','queued',0,0,'auto','A-01',0)")
        self.c.db.commit()
        self.data['battery'] = dict(percent=80, low_threshold=20, state='charging')
        self.assertTrue(self.c.sync(copy.deepcopy(self.data))['queued_work_waiting'])
        self.c.db.execute("UPDATE jobs SET pause_requested=1 WHERE id='auto-charge'")
        self.c.db.commit()
        self.assertFalse(self.c.sync(copy.deepcopy(self.data))['queued_work_waiting'])

    def test_low_battery_blocks_dispatch(self):
        self.job()
        self.data.update(ready=True, loaded='P-001', battery=dict(percent=19,low_threshold=20,state='idle'))
        self.assertIsNone(self.c.sync(copy.deepcopy(self.data))['job'])

    def test_charge_cancel_and_validation(self):
        self.c.charging(dict(action='request'))
        self.c.charging(dict(action='cancel'))
        self.assertEqual(self.c.sync(copy.deepcopy(self.data))['charging_command']['action'], 'cancel')
        with self.assertRaises(ValueError): self.c.charging(dict(action='drive'))
        self.c.seen=time.time()-6
        with self.assertRaises(ValueError): self.c.charging(dict(action='request'))

    def test_contact_transition_states_block_dispatch(self):
        self.job()
        for phase in ['connecting','charging','disconnecting']:
            self.data.update(ready=True,loaded='P-001',battery=dict(percent=80,low_threshold=20,state=phase))
            self.assertIsNone(self.c.sync(copy.deepcopy(self.data))['job'])
    def battery_snapshot(self):
        self.data['battery'] = dict(percent=80,state='idle',test_adjustment_allowed=True)
        self.c.sync(copy.deepcopy(self.data))

    def test_battery_test_command_ack(self):
        self.battery_snapshot()
        command=self.c.battery_test(dict(percent=19))
        for _ in range(2):
            result=self.c.sync(copy.deepcopy(self.data))
            self.assertEqual(result['battery_test_command']['id'],command['id'])
            self.assertEqual(result['battery_test_command']['percent'],19)
        with self.assertRaises(ValueError): self.c.battery_test(dict(percent=18))
        self.data['battery_test_ack']=command['id']
        self.data['battery']['percent']=19
        self.assertIsNone(self.c.sync(copy.deepcopy(self.data))['battery_test_command'])
        self.assertFalse(self.c.state()['battery_test_pending'])

    def test_battery_test_rejects_invalid_values(self):
        self.battery_snapshot()
        for value in [None,True,'19',-1,101,float('nan'),float('inf')]:
            with self.subTest(value=value):
                with self.assertRaises(ValueError): self.c.battery_test(dict(percent=value))

    def test_battery_test_accepts_full_range_and_increases(self):
        self.battery_snapshot()
        for percent in [0, 19, 81, 100]:
            command=self.c.battery_test(dict(percent=percent))
            self.assertEqual(self.c.sync(copy.deepcopy(self.data))['battery_test_command']['percent'],percent)
            self.data['battery_test_ack']=command['id']
            self.c.sync(copy.deepcopy(self.data))

    def test_archive_jobs_keeps_active_and_audit_rows(self):
        job=self.job()
        with self.assertRaises(ValueError): self.c.archive(dict(kind='jobs',id=job))
        self.assertEqual(self.c.archive(dict(kind='jobs'))['removed'],0)
        self.c.cancel(job)
        self.assertEqual(self.c.archive(dict(kind='jobs',id=job))['removed'],1)
        self.assertEqual(self.c.state()['jobs'],[])
        self.assertEqual(self.c.db.execute('SELECT status FROM jobs WHERE id=?',(job,)).fetchone()[0],'cancelled')
        self.assertEqual(self.c.archive(dict(kind='jobs'))['removed'],0)

    def test_archive_receipts_does_not_remove_cargo_or_pending(self):
        self.floor_data(); receipt=self.c.inbound(dict(item='상자',mass_kg=150))
        self.data['pallets'].append(dict(id=receipt['pallet']))
        next(s for s in self.data['slots'] if s['id']==receipt['bay']).update(occupied=True,pallet=receipt['pallet'])
        self.data['inbound_ack']=dict(id=receipt['id'],status='spawned')
        self.c.sync(copy.deepcopy(self.data))
        job=next(j['id'] for j in self.c.rows() if j['pallet']==receipt['pallet'])
        self.assertEqual(self.c.archive(dict(kind='receipts',id=receipt['id']))['removed'],1)
        self.assertEqual(next(j for j in self.c.rows() if j['id']==job)['status'], 'cancelled')
        self.assertEqual(self.c.state()['receipts'],[])
        self.assertTrue(any(p['id']==receipt['pallet'] for p in self.c.state()['snapshot']['pallets']))
        with self.assertRaises(ValueError): self.c.archive(dict(kind='unknown'))

    def test_battery_test_rejects_connected_charger(self):
        self.battery_snapshot()
        for phase in ['connecting','charging','disconnecting']:
            self.data['battery']['state']=phase
            self.c.sync(copy.deepcopy(self.data))
            with self.assertRaises(ValueError): self.c.battery_test(dict(percent=19))
        self.data['battery'].update(state='idle',contacts_connected=True)
        self.c.sync(copy.deepcopy(self.data))
        with self.assertRaises(ValueError): self.c.battery_test(dict(percent=19))

    def test_battery_test_requires_live_telemetry(self):
        with self.assertRaises(ValueError): self.c.battery_test(dict(percent=19))
        self.battery_snapshot()
        self.c.seen=time.time()-6
        with self.assertRaises(ValueError): self.c.battery_test(dict(percent=19))

    def test_pending_battery_test_blocks_dispatch(self):
        self.battery_snapshot()
        self.job()
        self.c.battery_test(dict(percent=19))
        self.data.update(ready=True,loaded='P-001')
        self.assertIsNone(self.c.sync(copy.deepcopy(self.data))['job'])

    def test_battery_test_not_replayed_into_new_session(self):
        self.battery_snapshot()
        self.c.battery_test(dict(percent=19))
        self.c.seen=time.time()-6
        self.data['session']='truck2'
        self.assertIsNone(self.c.sync(copy.deepcopy(self.data))['battery_test_command'])

    def floor_data(self):
        self.data['slots'] += [dict(id='INBOUND-01-01',kind='inbound',occupied=False,pallet='',blocked=False),
                               dict(id='INBOUND-02-01',kind='inbound',occupied=False,pallet='',blocked=False),
                               dict(id='OUTBOUND-01',kind='outbound',occupied=False,pallet='',blocked=False)]
        self.c.sync(copy.deepcopy(self.data))

    def test_inbound_capacity_ack_and_no_replay(self):
        self.floor_data()
        first=self.c.inbound(dict(item='부품',mass_kg=150))
        second=self.c.inbound(dict(item='완제품',mass_kg=100))
        self.assertNotEqual(first['bay'],second['bay'])
        waiting=self.c.inbound(dict(item='초과',mass_kg=150))
        self.assertEqual(waiting['status'], 'waiting')
        command=self.c.sync(copy.deepcopy(self.data))['inbound_command']
        self.assertEqual(command['id'],first['id'])
        self.assertEqual(self.c.sync(copy.deepcopy(self.data))['inbound_command']['id'],first['id'])
        self.data['pallets'].append(dict(id=first['pallet']))
        next(s for s in self.data['slots'] if s['id'] == first['bay']).update(occupied=True, pallet=first['pallet'])
        self.data['inbound_ack']=dict(id=first['id'],status='spawned',message='생성 완료')
        self.assertEqual(self.c.sync(copy.deepcopy(self.data))['inbound_command']['id'],second['id'])

        self.assertEqual(next(x for x in self.c.state()['receipts'] if x['id']==first['id'])['status'],'spawned')
        self.assertEqual(self.c.sync(copy.deepcopy(self.data))['inbound_command']['id'],second['id'])
    def test_two_pallet_positions_per_inbound_bay(self):
        self.floor_data()
        self.data['slots'] = [slot for slot in self.data['slots'] if slot['id'] != 'INBOUND-02-01']
        self.data['slots'] += [dict(id=f'INBOUND-01-{cell:02d}', kind='inbound',
                                    occupied=False, pallet='', blocked=False) for cell in range(2, 5)]
        self.data['slots'].append(dict(id='INBOUND-02-01', kind='inbound',
                                       occupied=False, pallet='', blocked=False))
        self.c.sync(copy.deepcopy(self.data))
        receipts = [self.c.inbound(dict(item='load', mass_kg=150)) for _ in range(3)]
        self.assertEqual([receipt['bay'] for receipt in receipts[:2]],
                         [f'INBOUND-01-{cell:02d}' for cell in range(1, 3)])
        self.assertEqual(receipts[2]['bay'], 'INBOUND-02-01')

    def test_inbound_validation_and_false_spawn(self):
        self.floor_data()
        for mass in [-1,0,1001,True,float('nan')]:
            with self.assertRaises(ValueError): self.c.inbound(dict(item='화물',mass_kg=mass))
        with self.assertRaises(ValueError): self.c.inbound(dict(item='',mass_kg=150))
        receipt=self.c.inbound(dict(item='화물',mass_kg=150))
        self.data['inbound_ack']=dict(id=receipt['id'],status='spawned')
        self.c.sync(copy.deepcopy(self.data))
        self.assertEqual(self.c.state()['receipts'][0]['status'],'failed')

    def test_inbound_session_restart_interrupts(self):
        self.floor_data(); self.c.inbound(dict(item='화물',mass_kg=150))
        self.c.seen=time.time()-6; self.data['session']='new'
        self.assertIsNone(self.c.sync(copy.deepcopy(self.data))['inbound_command'])
        self.assertEqual(self.c.state()['receipts'][0]['status'],'interrupted')

    def test_outbound_reservation_dispatch_and_completion(self):
        self.floor_data()
        job=self.c.create(dict(pallet='P-001',destination='OUTBOUND-01'))['id']
        with self.assertRaises(ValueError): self.c.create(dict(pallet='P-002',destination='OUTBOUND-01'))
        with self.assertRaises(ValueError): self.c.create(dict(pallet='P-002',destination='INBOUND-01-01'))
        self.data.update(loaded='P-001',ready=True)
        self.assertEqual(self.c.sync(copy.deepcopy(self.data))['job']['id'],job)
        self.data.update(loaded='',ready=False,report=dict(id=job,status='completed'))
        self.data['slots'][-1].update(occupied=True,pallet='P-001')
        self.c.sync(copy.deepcopy(self.data))
        self.assertEqual(self.c.rows()[0]['status'],'completed')

    def test_outbound_blocked_and_false_completion(self):
        self.floor_data();self.data['slots'][-1]['blocked']=True;self.c.sync(copy.deepcopy(self.data))
        with self.assertRaises(ValueError): self.c.create(dict(pallet='P-001',destination='OUTBOUND-01'))
        self.data['slots'][-1]['blocked']=False;self.c.sync(copy.deepcopy(self.data))
        job=self.c.create(dict(pallet='P-001',destination='OUTBOUND-01'))['id']
        self.data.update(loaded='P-001',ready=True);self.c.sync(copy.deepcopy(self.data))
        self.data.update(loaded='',ready=False,report=dict(id=job,status='completed'));self.c.sync(copy.deepcopy(self.data))
        self.assertEqual(self.c.rows()[0]['status'],'failed')

    def test_restart_interrupts_active(self):
        with tempfile.TemporaryDirectory() as directory:
            path = str(Path(directory)/'jobs.sqlite')
            first = Coordinator(path)
            first.sync(copy.deepcopy(self.data))
            first.create(dict(pallet='P-001', destination='D-20'))
            first.sync(dict(self.data, loaded='P-001', ready=True))
            first.db.close()
            second = Coordinator(path)
            self.assertEqual(second.rows()[0]['status'], 'interrupted')
            second.db.close()


    def auto_fixture(self):
        self.data['slots'][1].update(occupied=True, pallet='P-001')
        self.data['simulation'] = {'fleet': [{'id': 1, 'loaded': ''}, {'id': 2, 'loaded': ''}]}
        self.c.sync(copy.deepcopy(self.data))

    def test_total_vehicle_count_command_and_ack(self):
        self.auto_fixture()
        for bad in (0, 4, 5, True, 2.5):
            with self.assertRaises(ValueError):
                self.c.set_fleet_count({'total': bad})
        command = self.c.set_fleet_count({'total': 3})
        self.assertTrue(self.c.state()['fleet_count_pending'])
        self.assertEqual(self.c.sync(copy.deepcopy(self.data))['fleet_count_command']['id'], command['id'])
        self.data['fleet_count_ack'] = command['id']
        self.assertIsNone(self.c.sync(copy.deepcopy(self.data))['fleet_count_command'])

    def test_one_two_or_three_vehicles_can_be_requested(self):
        for count in (1, 2, 3):
            command = self.c.set_fleet_count({'total': count})
            self.assertEqual(self.c.sync(copy.deepcopy(self.data))['fleet_count_command']['total'], count)
            self.data['fleet_count_ack'] = command['id']
            self.c.sync(copy.deepcopy(self.data))

    def test_vehicle_three_outbound_first_even_if_lead_charging(self):
        self.auto_fixture()
        self.data['slots'].append(dict(id='OUTBOUND-01', kind='outbound', occupied=False, pallet=''))
        self.data['simulation']['fleet'].append(dict(id=3, loaded='', available_for_auto_job=True))
        self.data['battery'] = dict(percent=10, low_threshold=20, state='charging')
        self.c.sync(copy.deepcopy(self.data))
        job = self.c.create_auto({'source': 'A-01', 'destination': 'OUTBOUND-01', 'vehicle_id': 3})['id']
        self.assertEqual(self.c.sync(copy.deepcopy(self.data))['auto_jobs'][0]['id'], job)

    def test_equal_priority_dispatch_uses_fifo_not_direction(self):
        self.data['slots'] = [dict(id='A-01', occupied=True, pallet='P-001'),
            dict(id='B-01', occupied=True, pallet='P-002'),
            dict(id='OUTBOUND-01', kind='outbound', occupied=False, pallet=''),
            dict(id='C-01', occupied=False, pallet='')]
        self.data['simulation'] = {'fleet': [dict(id=3, loaded='', available_for_auto_job=True)]}
        self.c.sync(copy.deepcopy(self.data))
        self.c.db.execute("INSERT INTO jobs(id,pallet,source,destination,status,created,updated,mode,vehicle_id,priority,transport_started,dispatch_order) VALUES('previous','P-000','A-02','OUTBOUND-02','completed',1,1,'auto',3,1,1,1)")
        self.c.db.execute("INSERT INTO jobs(id,pallet,source,destination,status,created,updated,mode,vehicle_id,priority) VALUES('first','P-001','A-01','OUTBOUND-01','queued',2,2,'auto',3,1)")
        self.c.db.execute("INSERT INTO jobs(id,pallet,source,destination,status,created,updated,mode,vehicle_id,priority) VALUES('second','P-002','B-01','C-01','queued',3,3,'auto',3,1)")
        self.c.db.commit()
        self.assertEqual(self.c.sync(copy.deepcopy(self.data))['auto_jobs'][0]['id'], 'first')

    def test_queued_outbound_delete_is_atomic_and_preserves_cargo(self):
        self.auto_fixture()
        self.data['slots'].append(dict(id='OUTBOUND-01', kind='outbound', occupied=False, pallet=''))
        self.c.sync(copy.deepcopy(self.data))
        job = self.c.create_auto({'source': 'A-01', 'destination': 'OUTBOUND-01', 'vehicle_id': 2})['id']
        self.c.discard_queued_outbound(job)
        row = self.c.db.execute('SELECT status,archived FROM jobs WHERE id=?', (job,)).fetchone()
        self.assertEqual((row['status'], row['archived']), ('cancelled', 1))
        self.assertEqual(self.data['slots'][1]['pallet'], 'P-001')
        with self.assertRaises(ValueError): self.c.discard_queued_outbound(job)

    def test_discard_rejects_dispatched_outbound(self):
        self.auto_fixture()
        self.data['slots'].append(dict(id='OUTBOUND-01', kind='outbound', occupied=False, pallet=''))
        self.c.sync(copy.deepcopy(self.data))
        job = self.c.create_auto({'source': 'A-01', 'destination': 'OUTBOUND-01', 'vehicle_id': 2})['id']
        self.c.sync(copy.deepcopy(self.data))
        with self.assertRaises(ValueError): self.c.discard_queued_outbound(job)

    def test_auto_rack_job_dispatch_and_verified_completion(self):
        self.auto_fixture()
        job = self.c.create_auto({'source': 'A-01', 'destination': 'D-20', 'vehicle_id': 2})['id']
        response = self.c.sync(copy.deepcopy(self.data))
        self.assertEqual(response['auto_jobs'][0]['id'], job)
        self.assertIsNone(response['job'])
        self.data['auto_reports'] = [{'id': job, 'status': 'picking', 'message': 'RGB-D'}]
        self.c.sync(copy.deepcopy(self.data))
        self.assertEqual(self.c.rows()[0]['status'], 'picking')
        with self.assertRaises(ValueError):
            self.c.set_fleet_count({'total': 1})
        self.data['auto_reports'] = [{'id': job, 'status': 'completed', 'message': '하역'}]
        self.data['slots'][0].update(occupied=True, pallet='P-001')
        self.data['slots'][1].update(occupied=False, pallet='')
        self.assertIn(job, self.c.sync(copy.deepcopy(self.data))['auto_ack'])
        self.assertEqual(self.c.rows()[0]['status'], 'completed')

    def test_retry_failed_unloaded_job_keeps_cargo_and_destination(self):
        self.auto_fixture()
        job = self.c.create_auto({'source': 'A-01', 'destination': 'D-20', 'vehicle_id': 2})['id']
        self.c.sync(copy.deepcopy(self.data))
        self.data['auto_reports'] = [dict(id=job, status='failed', message='navigation stopped')]
        self.c.sync(copy.deepcopy(self.data))
        self.data.pop('auto_reports')
        original_created = next(j for j in self.c.rows() if j['id'] == job)['created']
        original_order = self.c.db.execute('SELECT rowid FROM jobs WHERE id=?', (job,)).fetchone()[0]
        result = self.c.retry_failed_job(job)
        self.assertEqual(result['action'], 'retry_pickup')
        self.assertNotIn(2, self.c.vehicle_resets)
        retried = next(j for j in self.c.sync(copy.deepcopy(self.data))['auto_jobs'] if j['id'] == result['id'])
        self.assertEqual((retried['pallet'], retried['source'], retried['destination'], retried['vehicle_id']),
                         ('P-001', 'A-01', 'D-20', 2))
        self.assertEqual(retried['created'], original_created)
        self.assertEqual(retried['enqueue_order'], original_order)

    def test_active_jobs_include_priority_and_request_order(self):
        self.data['slots'] = [dict(id='A-01', occupied=True, pallet='P-001'),
                              dict(id='B-01', occupied=True, pallet='P-002'),
                              dict(id='C-01', occupied=False, pallet=''),
                              dict(id='D-01', occupied=False, pallet='')]
        self.data['simulation'] = {'fleet': [dict(id=1, loaded=''), dict(id=2, loaded='')]}
        self.c.sync(copy.deepcopy(self.data))
        self.c.db.execute("INSERT INTO jobs(id,pallet,source,destination,status,created,updated,mode,vehicle_id,priority) VALUES('earlier','P-001','A-01','C-01','queued',100,100,'auto',1,1)")
        self.c.db.execute("INSERT INTO jobs(id,pallet,source,destination,status,created,updated,mode,vehicle_id,priority) VALUES('later','P-002','B-01','D-01','queued',100,100,'auto',2,2)")
        self.c.db.commit()
        jobs = {j['id']: j for j in self.c.sync(copy.deepcopy(self.data))['auto_jobs']}
        self.assertEqual((jobs['earlier']['priority'], jobs['later']['priority']), (1, 2))
        self.assertEqual(jobs['earlier']['created'], jobs['later']['created'])
        self.assertLess(jobs['earlier']['enqueue_order'], jobs['later']['enqueue_order'])

    def test_auto_order_keeps_requested_priority(self):
        self.auto_fixture()
        job = self.c.create_auto({'source': 'A-01', 'destination': 'D-20', 'vehicle_id': 2, 'priority': 2})['id']
        assigned = next(j for j in self.c.sync(copy.deepcopy(self.data))['auto_jobs'] if j['id'] == job)
        self.assertEqual(assigned['priority'], 2)

    def test_retry_failed_loaded_job_preserves_transport(self):
        self.auto_fixture()
        job = self.c.create_auto({'source': 'A-01', 'destination': 'D-20', 'vehicle_id': 2})['id']
        self.c.sync(copy.deepcopy(self.data))
        self.data['auto_reports'] = [dict(id=job, status='failed', message='navigation stopped')]
        self.data['simulation']['fleet'][1]['loaded'] = 'P-001'
        self.c.sync(copy.deepcopy(self.data))
        self.data.pop('auto_reports')
        result = self.c.retry_failed_job(job)
        self.assertEqual(result['action'], 'retry_loaded')
        self.assertEqual(self.c.sync(copy.deepcopy(self.data))['auto_jobs'][0]['status'], 'resuming_loaded')
        self.assertNotIn(2, self.c.vehicle_resets)

    def test_retry_refuses_missing_pallet(self):
        self.auto_fixture()
        job = self.c.create_auto({'source': 'A-01', 'destination': 'D-20', 'vehicle_id': 2})['id']
        self.c.sync(copy.deepcopy(self.data))
        self.data['auto_reports'] = [dict(id=job, status='failed')]
        self.data['slots'][1].update(occupied=False, pallet='')
        self.c.sync(copy.deepcopy(self.data))
        with self.assertRaises(ValueError): self.c.retry_failed_job(job)

    def test_auto_rack_job_rejects_false_completion_and_duplicate_vehicle(self):
        self.auto_fixture()
        job = self.c.create_auto({'source': 'A-01', 'destination': 'D-20', 'vehicle_id': 2})['id']
        with self.assertRaises(ValueError):
            self.c.create_auto({'source': 'A-01', 'destination': 'D-20', 'vehicle_id': 2})
        self.c.sync(copy.deepcopy(self.data))
        self.data['auto_reports'] = [{'id': job, 'status': 'completed', 'message': '잘못된 완료 보고'}]
        self.c.sync(copy.deepcopy(self.data))
        self.assertEqual(self.c.rows()[0]['status'], 'failed')


if __name__ == '__main__':
    unittest.main(verbosity=2)
