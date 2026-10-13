"""CPU-only protocol, process identity, isolated session and sampling regression checks."""
from __future__ import annotations

import copy
import ctypes
import importlib
import hashlib
import json
import math
import os
from pathlib import Path
import secrets
import socket
import sys
import tempfile
import threading
import time
import unittest
from unittest.mock import patch
import uuid

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'workspace/tools'))
sys.path.insert(0, str(ROOT / 'workspace/benchmark'))
sys.path.insert(0, str(ROOT / 'tools'))
import aime
import AIMePaths
import WorkerControl as control


class Peer:
    def __init__(self, identity, token):
        self.identity, self.token = identity, token
        self.requests = []
        self.mutate = None
        self.business = {}
        self.raw = None
        self.socket = socket.socket()
        self.socket.bind(('127.0.0.1', 0))
        self.socket.listen()
        self.socket.settimeout(0.1)
        self.port = self.socket.getsockname()[1]
        self.stop = threading.Event()
        self.error = None
        self.thread = threading.Thread(target=self.run)
        self.thread.start()

    def run(self):
        try:
            while not self.stop.is_set():
                try:
                    stream, _ = self.socket.accept()
                except socket.timeout:
                    continue
                with stream:
                    stream.settimeout(2)
                    data = bytearray()
                    while not data.endswith(b'\n'):
                        chunk = stream.recv(8192)
                        if not chunk:
                            break
                        data.extend(chunk)
                    request = json.loads(data)
                    self.requests.append(request)
                    if request['auth_token'] != self.token:
                        raise AssertionError('Wrong test authentication')
                    response = {'ok': True, 'protocol_schema': control.PROTOCOL,
                                'instance_id': self.identity['instance_id'], 'request_id': request['request_id']}
                    if request['command'] == 'get_identity':
                        response['identity'] = self.identity
                    else:
                        response['revision'] = (1 << 63) - 1
                        response.update(self.business.get(request['command'], {}))
                    if self.mutate:
                        response = self.mutate(response)
                    try:
                        stream.sendall(self.raw if self.raw is not None else (json.dumps(response) + '\n').encode())
                    except ConnectionError:
                        pass  # The client deliberately closes oversized test responses.
        except (OSError, ValueError, AssertionError, KeyError) as error:
            if not self.stop.is_set():
                self.error = error

    def close(self):
        self.stop.set()
        self.thread.join(timeout=3)
        self.socket.close()
        if self.thread.is_alive():
            raise AssertionError('Fake peer did not stop')
        if self.error:
            raise self.error


class WorkerControlTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix='a25-', dir=ROOT / 'build')
        self.root = Path(self.temporary.name)
        self.saved_paths = dict(AIMePaths.__dict__)
        self.modules = {key: sys.modules.get(key) for key in ('BenchmarkSession', 'AIMeBenchmark')}
        for key in self.modules:
            sys.modules.pop(key, None)
        own = control.own_identity()
        self.creation = own['process_creation_filetime']
        self.instance_id, self.session_id = str(uuid.uuid4()), str(uuid.uuid4())
        snapshot = {'components': {'desktop': 'd' * 64, 'core': 'c' * 64, 'benchmark': 'b' * 64},
                    'contracts': {'model': '1' * 64, 'parameters': '2' * 64, 'settings': '3' * 64},
                    'runtime_lock_sha256': '4' * 64, 'model_sha256': '5' * 64}
        data = self.root / 'data'
        state = data / 'state/instances' / self.instance_id
        self.context = {'mode': 'dev', 'artifact_origin': 'dev', 'application_id': 'AIMe2', 'app_version': 'v2.1',
                        'runtime_id': 'r2', 'workspace_id': str(uuid.uuid4()), 'dev_channel': 'a25',
                        'release_id': None, 'test_run_id': None, 'instance_id': self.instance_id,
                        'namespace_id': 'dev:test:a25', 'settings_schema': 'aime.v2.desktop-settings.v1',
                        'build_id': '6' * 64, 'build_snapshot': snapshot, 'package_root': str(self.root / 'package'),
                        'manifest_file': str(self.root / 'package/dev-manifest.json'),
                        'paths': {'data_root': str(data), 'state_root': str(state), 'core_exe': sys.executable,
                                  'credentials_file': str(state / 'credentials.json'), 'benchmark_root': str(data / 'benchmarks')}}
        self.context['paths']['cache_root'] = str(data / 'cache')
        self.identity = {key: value if value is not None else '' for key, value in self.context.items()
                         if key not in ('build_snapshot', 'paths', 'manifest_file')}
        self.identity.update(schema='aime.v2.instance.v1', protocol_schema=control.PROTOCOL,
                             ready=True, stage='ready', control_host='127.0.0.1', core_pid=os.getpid(),
                             process_creation_filetime=self.creation, core_exe=sys.executable,
                             component_ids=snapshot['components'], core_artifact_sha256='7' * 64,
                             model_sha256=snapshot['model_sha256'], model_contract_sha256=snapshot['contracts']['model'],
                             parameter_manifest_sha256=snapshot['contracts']['parameters'])
        self.token = secrets.token_urlsafe(32)
        self.peer = Peer(self.identity, self.token)
        self.identity['control_port'] = self.peer.port
        descriptor = {'runtime_id': 'r2', 'model_sha256': '5' * 64}
        cache_id = hashlib.sha256(json.dumps(descriptor, sort_keys=True, separators=(',', ':')).encode()).hexdigest()
        cache_slot = data / 'cache' / cache_id
        aime.write(cache_slot / 'descriptor.json', {'schema': 'aime.v2.cache-record.v1',
                   'cache_compatibility_id': cache_id, 'descriptor': descriptor})
        aime.write(cache_slot / 'status.json', {'schema': 'aime.v2.cache-status.v1',
                   'cache_compatibility_id': cache_id, 'generation': self.instance_id,
                   'initialized': False, 'artifact_count': 0})
        self.peer.business['get_status'] = {'cache_compatibility_id': cache_id,
            'model_runtime_cache_path': str(cache_slot / 'generations' / self.instance_id / 'rtx')}
        self.manifest = {'components': {'core': {'component_id': 'c' * 64, 'artifact_sha256': '7' * 64}}}
        aime.write(self.context['manifest_file'], self.manifest)
        aime.write(self.context['paths']['credentials_file'], {'schema': 'aime.v2.credentials.v1',
                   'namespace_id': self.context['namespace_id'], 'instance_id': self.instance_id, 'auth_token': self.token})
        self.session_root = data / 'state/benchmarks' / self.session_id
        self.launch_file = self.session_root / 'worker-context.json'
        self.launch = {'schema': 'aime.v2.worker-context.v1', 'session_id': self.session_id, 'owner': 'control_panel',
                       'namespace_id': self.context['namespace_id'], 'instance_id': self.instance_id,
                       'producer_id': 'b' * 64, 'core_identity': self.identity,
                       'output_dir': str(data / 'benchmarks' / self.session_id)}
        aime.write(self.launch_file, self.launch)

    def tearDown(self):
        session = sys.modules.get('BenchmarkSession')
        if session and getattr(session, '_active_runtime', None):
            runtime = session._active_runtime
            if not runtime._finished:
                runtime.finish('interrupted')
        control.close_launch()
        self.peer.close()
        AIMePaths.__dict__.clear()
        AIMePaths.__dict__.update(self.saved_paths)
        for key, value in self.modules.items():
            sys.modules.pop(key, None)
            if value is not None:
                sys.modules[key] = value
        self.assertTrue(self.root.resolve().is_relative_to((ROOT / 'build').resolve()))
        self.temporary.cleanup()

    def activate(self):
        value = control.load_launch(self.launch_file, self.context, 'b' * 64)
        AIMePaths.WORKER_LAUNCH = value
        AIMePaths.DATA_DIR = self.session_root
        AIMePaths.BENCHMARK_ROOT = value['output_dir']
        return value

    def test_protocol_envelope_and_int64_roundtrip(self):
        value = self.activate()
        response = control.ControlClient(value).request('get_status')
        self.assertEqual(response['revision'], (1 << 63) - 1)
        request = self.peer.requests[-1]
        self.assertEqual(request['instance_id'], self.instance_id)
        self.assertEqual(request['protocol_schema'], control.PROTOCOL)
        self.assertEqual(request['auth_token'], self.token)
        self.assertEqual(str(uuid.UUID(request['request_id'])), request['request_id'])
        self.assertNotIn('auth_token', response)
        with self.assertRaisesRegex(control.WorkerControlError, 'WORKER_REQUEST_ROUTING'):
            control.ControlClient(value).request_payload({'command': 'get_status', 'auth_token': self.token})

    def test_key_tracking_status_retains_core_permission_revision(self):
        client = control.ControlClient(self.activate())
        for enabled, held, allowed, revision in (
            (False, False, True, 1), (True, True, True, (1 << 63) - 2),
            (True, False, False, (1 << 63) - 1),
        ):
            permission = {'backend_available': True, 'preview_safe': True,
                          'key_tracking_enabled': enabled, 'trigger_held': held, 'allowed': allowed}
            self.peer.business['get_status'].update(
                output_permission=permission, output_permission_revision=revision,
                hotkey_tracking_trigger='Ctrl+Mouse4' if enabled else 'none',
                trigger_monitor_available=True, trigger_monitor_error='')
            response = client.request('get_status')
            self.assertEqual(response['output_permission'], permission)
            self.assertEqual(response['output_permission_revision'], revision)
            self.assertEqual(response['hotkey_tracking_trigger'], 'Ctrl+Mouse4' if enabled else 'none')
            self.assertTrue(response['trigger_monitor_available'])
            self.assertEqual(response['trigger_monitor_error'], '')

    def test_key_tracking_transaction_preserves_both_fields(self):
        client = control.ControlClient(self.activate())
        self.peer.business['configure_key_tracking'] = {
            'ok': True, 'output_permission': {'key_tracking_enabled': True, 'phase': 'waiting_release'},
            'hotkey_tracking_trigger': 'Ctrl+Mouse4', 'output_permission_revision': (1 << 63) - 1}
        response = client.request_payload({'command': 'configure_key_tracking',
                                           'enabled': True, 'trigger': 'Ctrl+Mouse4'})
        request = self.peer.requests[-1]
        self.assertIs(request['enabled'], True)
        self.assertEqual(request['trigger'], 'Ctrl+Mouse4')
        self.assertEqual(response['output_permission']['phase'], 'waiting_release')
        self.assertEqual(response['output_permission_revision'], (1 << 63) - 1)

    def test_stale_responses_and_credentials_are_rejected(self):
        value = self.activate()
        for key, wrong in [('request_id', str(uuid.uuid4())), ('instance_id', str(uuid.uuid4())),
                           ('protocol_schema', 'aimer.v1.23'), ('auth_token', self.token)]:
            self.peer.mutate = lambda response, k=key, v=wrong: dict(response, **{k: v})
            with self.assertRaisesRegex(control.WorkerControlError, 'WORKER_RESPONSE_IDENTITY'):
                control.ControlClient(value).request('get_status')
        self.peer.mutate = None
        control.close_launch()
        credentials = json.loads(Path(self.context['paths']['credentials_file']).read_text(encoding='utf-8'))
        credentials['namespace_id'] = 'wrong'
        aime.write(self.context['paths']['credentials_file'], credentials)
        with self.assertRaisesRegex(control.WorkerControlError, 'WORKER_CREDENTIALS'):
            self.activate()

    def test_port_instance_process_creation_and_output_guards(self):
        original = copy.deepcopy(self.launch)
        for key, wrong, code in [('control_port', 0, 'WORKER_CORE_PORT'),
                                 ('control_port', 47639, 'WORKER_CORE_PORT'),
                                 ('instance_id', str(uuid.uuid4()), 'WORKER_CORE_IDENTITY'),
                                 ('process_creation_filetime', str(int(self.creation) + 1), 'WORKER_CORE_PID_REUSED')]:
            changed = copy.deepcopy(original)
            changed['core_identity'][key] = wrong
            aime.write(self.launch_file, changed)
            with self.assertRaisesRegex(control.WorkerControlError, code):
                self.activate()
        changed = copy.deepcopy(original)
        changed['output_dir'] = str(self.root / 'foreign')
        aime.write(self.launch_file, changed)
        with self.assertRaisesRegex(control.WorkerControlError, 'WORKER_OUTPUT_LOCATION'):
            self.activate()
        self.assertEqual(self.peer.requests, [])

    def test_real_handle_resources_and_closed_process_guard(self):
        process = control.NativeProcess(self.identity, sample_resources=True)
        cpu, memory = process.resource_values()
        self.assertGreaterEqual(cpu, 0)
        self.assertGreater(memory, 0)
        process.close()
        with self.assertRaisesRegex(control.WorkerControlError, 'WORKER_CORE_PROCESS_EXITED'):
            process.verify()
        self.assertTrue(control.is_image_running(Path(sys.executable).name))
        self.assertFalse(control.is_image_running('a25-absent-' + uuid.uuid4().hex + '.exe'))

    def test_gpu_source_failure_is_unknown_with_reason(self):
        with patch.object(control, 'verify_nvidia_signature', side_effect=control.WorkerControlError('GPU_TOOL_SIGNATURE')):
            values = control.sample_gpu()
        self.assertEqual(values, {'gpu_util_percent': '', 'gpu_memory_mb': '', 'resource_sample_error': 'GPU_TOOL_SIGNATURE'})

    def test_process_log_redacts_tokens_across_writes(self):
        records = []
        class Logger:
            handlers = []
            def log(self, level, text): records.append(text)
        stream = control.LogStream(Logger(), 20, self.token)
        stream.write('x' * 16360 + self.token[:20])
        stream.write(self.token[20:] + '\n')
        stream.flush()
        text = ''.join(records)
        self.assertNotIn(self.token, text)
        self.assertIn('[redacted]', text)
        records.clear()
        stream.write('before ' + self.token[:20])
        stream.flush()
        stream.write(self.token[20:] + ' after')
        stream.finish()
        self.assertEqual(''.join(records), 'before [redacted] after')
        stream.write('x' * 1_000_000)
        self.assertLessEqual(len(stream.buffer), 16384)

    def test_log_rotation_and_write_failure(self):
        import logging
        file = self.root / 'process.log'
        handler = control.LogHandler(file, maxBytes=512, backupCount=4, encoding='utf-8')
        logger = logging.Logger('rotation-test')
        logger.addHandler(handler)
        stream = control.LogStream(logger, logging.INFO, self.token)
        try:
            for _ in range(40):
                stream.write('line ' + self.token + ' x' * 40 + '\n')
            stream.finish()
            files = list(self.root.glob('process.log*'))
            self.assertEqual(len(files), 5)
            self.assertTrue(all(f.stat().st_size <= 512 for f in files))
            self.assertTrue(all(self.token not in f.read_text(encoding='utf-8') for f in files))
            with patch.object(handler, 'doRollover', side_effect=OSError('disk full')):
                with self.assertRaisesRegex(control.WorkerControlError, 'WORKER_LOG_IO'):
                    logger.info('x' * 600)
        finally:
            handler.close()

    def test_detached_failure_is_logged_and_redacted(self):
        self.activate()
        benchmark = importlib.import_module('AIMeBenchmark')
        with patch.object(benchmark, 'main', side_effect=AttributeError('failure ' + self.token)):
            with self.assertRaises(AttributeError):
                control.run_benchmark([])
        log = (self.session_root / 'process.log').read_text(encoding='utf-8')
        self.assertIn('AttributeError', log)
        self.assertIn('[redacted]', log)
        self.assertNotIn(self.token, log)

    def test_response_limits_framing_and_json_types(self):
        value = self.activate()
        client = control.ControlClient(value)
        for raw in (b'{"x":1,"x":2}\n', b'{"x":NaN}\n', b'{}', b'{}\n{}\n',
                    b'{"x":"\xff"}\n', b'{"x":1e999}\n', b'[]\n'):
            self.peer.raw = raw
            with self.assertRaises((ValueError, control.WorkerControlError)):
                client.request('get_status')
        self.peer.raw = None
        for value_, code in [(1 << 64, 'INTEGER'), (-(1 << 63) - 1, 'INTEGER'),
                             ('\ud800', 'UTF8')]:
            self.peer.mutate = lambda response, v=value_: dict(response, data=v)
            with self.assertRaisesRegex(control.WorkerControlError, 'WORKER_JSON_' + code):
                client.request('get_status')
        deep = 0
        for _ in range(34):
            deep = [deep]
        self.peer.mutate = lambda response: dict(response, data=deep)
        with self.assertRaisesRegex(control.WorkerControlError, 'WORKER_JSON_DEPTH'):
            client.request('get_status')
        self.peer.mutate = lambda response: dict(response, data='x' * control.INTERACTIVE_LIMIT)
        with self.assertRaisesRegex(control.WorkerControlError, 'WORKER_RESPONSE_SIZE'):
            client.request('get_status')
        self.assertGreater(len(client.request('drain_tracking_trace')['data']), 1_000_000)
        self.peer.mutate = lambda response: dict(response, data='x' * control.RESPONSE_LIMIT)
        with self.assertRaisesRegex(control.WorkerControlError, 'WORKER_RESPONSE_SIZE'):
            client.request('drain_raw_input_trace', timeout=3)
        self.peer.mutate = None
        for payload in ({'command': 'get_status', 'data': math.nan},
                        {'command': 'get_status', 'data': 1 << 64},
                        {'command': 'get_status', 'data': deep},
                        {'command': 'get_status', 'data': 'x' * control.REQUEST_LIMIT}):
            with self.assertRaises(control.WorkerControlError):
                client.request_payload(payload)

    def test_cache_record_and_generation_rejection(self):
        status = self.peer.business['get_status']
        cache = Path(status['model_runtime_cache_path']).parents[2]
        with self.assertRaisesRegex(control.WorkerControlError, 'WORKER_CACHE_PATH'):
            control.verify_runtime_cache(dict(status, model_runtime_cache_path=str(self.root / 'wrong')), self.context)
        record = aime.read(cache / 'descriptor.json')
        record['descriptor']['model_sha256'] = '6' * 64
        aime.write(cache / 'descriptor.json', record)
        with self.assertRaisesRegex(control.WorkerControlError, 'WORKER_CACHE_DESCRIPTOR'):
            self.activate()

    def test_lease_timeout_and_owner_change(self):
        self.activate()
        benchmark = importlib.import_module('AIMeBenchmark')
        from TrackingProfile import load_tracking_manifest, build_default_tracking_profile
        manifest = load_tracking_manifest(ROOT / 'workspace/TRACKING_PARAMETERS.json')
        profile = build_default_tracking_profile(manifest)
        lock = {'session_id': self.session_id, 'owner_pid': os.getpid(), 'revision': 1,
                'manifest_sha256': manifest.sha256, 'profile_sha256': profile.profile_sha256}
        response = {'locked': True, 'lock': lock, 'revision': 1, 'parameters': profile.document()['parameters'],
                    'manifest_sha256': manifest.sha256, 'profile_sha256': profile.profile_sha256}
        for command in ('lock_tracking_parameters', 'get_tracking_parameters', 'heartbeat_tracking_parameters_lock'):
            self.peer.business[command] = dict(response)
        self.peer.business['unlock_tracking_parameters'] = {'locked': False}
        lease = benchmark.TrackingParameterLease(benchmark.ControlClient(self.peer.port), self.session_id, manifest)
        lease.acquire()
        self.peer.business['heartbeat_tracking_parameters_lock'] = {'ok': False, 'error': 'lease_expired'}
        with self.assertRaisesRegex(RuntimeError, 'lock request failed'):
            lease.heartbeat_if_due(force=True)
        self.peer.business['heartbeat_tracking_parameters_lock'] = dict(response, lock=dict(lock, owner_pid=os.getpid()+1))
        with self.assertRaisesRegex(RuntimeError, 'owner changed'):
            lease.heartbeat_if_due(force=True)
        lease.release()
        self.assertFalse(lease.acquired)

    def test_isolated_session_authorization_stop_and_mutex(self):
        self.activate()
        session = importlib.import_module('BenchmarkSession')
        self.assertEqual(session.SESSION_SCHEMA, 'aime.v2.benchmark-session.v1')
        self.assertTrue(session.SESSION_MUTEX_NAME.startswith('Local\\AIMe2.Benchmark.'))
        self.assertNotIn('V123', session.SESSION_MUTEX_NAME)
        runtime = session.BenchmarkSessionRuntime(owner='control_panel', session_id=self.session_id,
                                                  update_interval_sec=0.1)
        with self.assertRaisesRegex(session.BenchmarkSessionError, 'WORKER_SESSION_AUTHORIZATION'):
            runtime.start()
        session.write_panel_authorization(self.session_id)
        runtime = session.BenchmarkSessionRuntime(owner='control_panel', session_id=self.session_id,
                                                  update_interval_sec=0.1)
        legacy = session._NamedMutex(r'Local\AIMeV123BenchmarkSession')
        self.assertEqual(runtime.process_log_path, self.session_root / 'process.log')
        legacy.acquire()
        try:
            runtime.start()
        finally:
            legacy.release()
        runtime._stop_thread.set()
        runtime._wake_thread.set()
        runtime._thread.join(timeout=2)
        self.assertEqual(runtime.snapshot()['namespace_id'], self.context['namespace_id'])
        self.assertEqual(runtime.snapshot()['process_creation_filetime'], self.creation)
        another = session.BenchmarkSessionRuntime(owner='control_panel', session_id=self.session_id)
        with self.assertRaises(session.BenchmarkSessionError):
            another.start()
        with self.assertRaisesRegex(session.BenchmarkSessionError, 'WORKER_STOP_OWNER'):
            session.request_stop(self.session_id, requested_by='external')
        command = session.request_stop(self.session_id)
        command['namespace_id'] = 'wrong'
        aime.write(runtime.command_path, command)
        runtime._poll_command()
        self.assertFalse(runtime.stop_requested)
        command = session.request_stop(self.session_id)
        for key, wrong in [('created_epoch_ms', 'invalid'), ('created_epoch_ms', True),
                           ('pid', str(os.getpid())), ('process_creation_filetime', str(int(self.creation) + 1)),
                           ('instance_id', str(uuid.uuid4())), ('owner', 'external')]:
            changed = dict(command, command_id=str(uuid.uuid4()))
            changed[key] = wrong
            aime.write(runtime.command_path, changed)
            runtime._poll_command()
            self.assertFalse(runtime.stop_requested)
        stale = runtime.snapshot()
        stale['process_creation_filetime'] = str(int(self.creation) + 1)
        with self.assertRaisesRegex(control.WorkerControlError, 'WORKER_CORE_PID_REUSED'):
            session.validate_session_snapshot(stale)
        command['command_id'] = str(uuid.uuid4())
        aime.write(runtime.command_path, command)
        runtime._poll_command()
        self.assertTrue(runtime.stop_requested)
        runtime.finish('interrupted')
        with self.assertRaisesRegex(session.BenchmarkSessionError, 'not active'):
            session.request_stop(self.session_id)

    def test_cli_attach_only_and_sampler_formula(self):
        value = self.activate()
        benchmark = importlib.import_module('AIMeBenchmark')
        with patch.object(sys, 'argv', ['worker', '--duration-sec', '1', '--warmup-sec', '0']):
            args = benchmark.parse_args()
        self.assertTrue(args.attach_only)
        self.assertTrue(args.leave_running)
        self.assertEqual(args.control_port, self.peer.port)
        self.assertEqual(args.benchmark_session_id, self.session_id)
        with patch.object(sys, 'argv', ['worker', '--control-port', '47639']):
            with self.assertRaises(SystemExit):
                benchmark.parse_args()
        class Samples:
            def __init__(self): self.values = iter([(1.0, 64.0), (3.0, 96.0)])
            def resource_values(self): return next(self.values)
        with patch.dict(value, process=Samples()):
            sampler = benchmark.ProcessSampler(os.getpid())
            sampler.cpu_count = 4
            with patch.object(benchmark.time, 'monotonic', side_effect=[10.0, 12.0]):
                first, second = sampler.sample(), sampler.sample()
        self.assertEqual(first['process_cpu_percent'], '')
        self.assertEqual(second, {'process_alive': True, 'process_cpu_percent': 25.0, 'process_ram_mb': 96.0})


if __name__ == '__main__':
    unittest.main()
