"""Isolated runtime tests: fake provider CLI, private IPC, offscreen Qt windows."""
import base64
import datetime
import json
import os
from pathlib import Path
import subprocess
import signal
import tempfile
import time
import unittest

APP = Path(os.environ.get('CODEXBAR_LINUX_BINARY', '.local/linux-build/codexbar-linux')).resolve()


class DesktopTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.root = Path(self.temporary.name)
        self.runtime = self.root / 'runtime'
        self.runtime.mkdir(mode=0o700)
        self.environment = dict(os.environ, HOME=str(self.root), XDG_CONFIG_HOME=str(self.root / 'config'),
                                XDG_DATA_HOME=str(self.root / 'data'), XDG_STATE_HOME=str(self.root / 'state'), XDG_CACHE_HOME=str(self.root / 'cache'), XDG_RUNTIME_DIR=str(self.runtime),
                                QT_QPA_PLATFORM=os.environ.get('CODEXBAR_TEST_PLATFORM', 'offscreen'), QT_QUICK_BACKEND='software', FIXTURE_HOME=str(self.root))
        self.environment['CODEX_HOME'] = str(self.root / 'codex')
        # Native agy auth now reads Secret Service. Synthetic homes alone must
        # never authorize reading the live desktop's keyring during these tests.
        self.environment['DBUS_SESSION_BUS_ADDRESS'] = 'unix:path=' + str(self.runtime / 'no-session-bus')
        self.environment.pop('CODEX_AUTH_FILE', None)
        self.environment.pop('AT_SPI_BUS_ADDRESS', None)
        self.environment.update(GTK_MODULES='', NO_AT_BRIDGE='1', QT_ACCESSIBILITY='0', QT_QPA_PLATFORMTHEME='')
        self.fake = self.root / 'fake-cli'
        self.fake.write_text('''#!/usr/bin/env python3
import datetime,json,os,pathlib,sys,time
root=pathlib.Path(os.environ['FIXTURE_HOME'])
state=json.loads((root/'state.json').read_text()) if (root/'state.json').exists() else {}
args=sys.argv[1:]
provider=args[args.index('--provider')+1] if '--provider' in args else 'codex'
if args[0]=='config':
 print(json.dumps([{'provider':'codex','displayName':'Codex'},{'provider':'claude','displayName':'Claude'}])); sys.exit(0)
with (root/'calls.jsonl').open('a') as log: log.write(json.dumps({'pid':os.getpid(),'args':args})+'\\n')
time.sleep(state.get('delay',0))
if state.get('invalid') or state.get('failProvider')==provider: print('broken'); sys.exit(1)
if args[0]=='cost':
 print(json.dumps([{'provider':provider,'historyCoverageIsEstablished':True,'last30DaysCostUSD':3,
 'last30DaysTokens':1200,'provenance':'listPriceEstimate',
 'daily':[{'date':datetime.date.today().isoformat(),'totalCost':3,'totalTokens':1200,
 'modelBreakdowns':[{'modelName':'fixture-known','cost':3,'totalTokens':1000},
 {'modelName':'fixture-unpriced','totalTokens':200}]}], 'totals':{'inputTokens':100}}]))
else:
 usage={'identity':{'accountEmail':'private@example.com'},
 'primary':{'usedPercent':40,'windowMinutes':300,'resetsAt':'2030-01-01T00:00:00Z'}}
 if provider=='antigravity':
  usage['extraRateWindows']=[
   {'id':'antigravity-quota-summary-gemini-5h','title':'Gemini 5-hour','window':{'usedPercent':25,'windowMinutes':300,'resetsAt':'2030-01-01T00:00:00Z'}},
   {'id':'antigravity-quota-summary-gemini-weekly','title':'Gemini weekly','window':{'usedPercent':50,'windowMinutes':10080,'resetsAt':'2030-01-02T00:00:00Z'}}]
 print(json.dumps([{'provider':provider,'usage':usage}]))
''')
        self.fake.chmod(0o755)
        self.log = (self.root / 'desktop.log').open('w+')
        self.process = subprocess.Popen([str(APP), '--background', '--no-tray', '--cli', str(self.fake)],
                                        env=self.environment, stdout=self.log, stderr=self.log)
        self.wait_for(lambda value: len(value.get('entries', [])) == 1)

    def tearDown(self):
        try:
            self.client('--quit', check=False)
            self.process.wait(timeout=4)
        except (subprocess.TimeoutExpired, OSError):
            self.process.kill()
            self.process.wait()
        self.log.flush(); self.log.seek(0)
        log = self.log.read()
        self.log.close()
        self.temporary.cleanup()
        for error in ['ReferenceError', 'TypeError', 'failed to load', 'Cannot assign', 'Unable to assign', 'Binding loop']:
            self.assertNotIn(error, log)

    def client(self, *args, check=True):
        result = subprocess.run([str(APP), *args], env=self.environment, capture_output=True, text=True, timeout=5)
        if check and result.returncode:
            self.fail(result.stderr + result.stdout)
        return json.loads(result.stdout) if result.stdout.strip() else {}

    def wait_for(self, predicate):
        end = time.monotonic() + 12
        last = {}
        while time.monotonic() < end:
            if self.process.poll() is not None:
                self.log.seek(0)
                self.fail(self.log.read())
            last = self.client('--snapshot', check=False)
            if predicate(last):
                return last
            time.sleep(0.05)
        self.log.seek(0)
        self.fail(f'Timed out: {last}\n{self.log.read()}')

    def test_single_instance_and_snapshot_privacy(self):
        first = self.client('--snapshot')
        for _ in range(3):
            self.assertEqual(self.client('--background')['pid'], first['pid'])
        self.assertEqual(first['summary'], 'CX 60%')
        self.assertNotIn('private@example.com', json.dumps(first))
        self.assertNotIn('executable', first)
        socket = self.runtime / 'codexbar-linux' / 'desktop.sock'
        self.assertEqual(socket.stat().st_mode & 0o077, 0)
        calls = (self.root / 'calls.jsonl').read_text().splitlines()
        self.assertEqual(len(calls), 1)

    def test_account_activity_is_opt_in_scoped_and_reaps_its_child(self):
        codex_home = self.root / 'codex'
        codex_home.mkdir(exist_ok=True)
        claims = base64.urlsafe_b64encode(json.dumps({'sub': 'fixture-subject'}).encode()).decode().rstrip('=')
        for name, account in [('auth.json', 'default-workspace'), ('auth-office.json', 'office-workspace')]:
            (codex_home / name).write_text(json.dumps({'tokens': {'account_id': account,
                'access_token': 'not-a-live-credential', 'id_token': 'e30.' + claims + '.fixture'}}))
        rpc = self.root / 'fake-activity-codex'
        rpc.write_text('''#!/usr/bin/python3
import hashlib,json,os,pathlib,sys,time
root=pathlib.Path(__file__).parent
def log(value):
 with (root/'activity-events.jsonl').open('a') as f: f.write(json.dumps(value)+'\\n')
def send(value): print(json.dumps(value),flush=True)
log({'event':'start','pid':os.getpid(),'auth':os.environ['CODEX_AUTH_FILE'],'home':os.environ['CODEX_HOME'],'cwd':os.getcwd(),'args':sys.argv[1:]})
for line in sys.stdin:
 r=json.loads(line); m=r['method']; log({'event':'request','method':m})
 if m=='initialized': continue
 if m=='initialize': send({'id':r['id'],'result':{'codexHome':os.environ['CODEX_HOME']}})
 elif m=='server/read':
  h=hashlib.sha256()
  for p in [b'codex-auth-profile-v1',b'linux',b'selected',b'file',os.fsencode(os.environ['CODEX_AUTH_FILE'])]:
   h.update(len(p).to_bytes(8,'little')); h.update(p)
  send({'id':r['id'],'result':{'authProfile':{'profileOpaqueId':h.hexdigest()}}})
 elif m=='account/usage/read':
  time.sleep(.1)
  send({'id':r['id'],'result':{'summary':{'lifetimeTokens':568876462,'peakDailyTokens':167036846,
     'currentStreakDays':4,'longestStreakDays':12,'longestRunningTurnSec':1234},
     'dailyUsageBuckets':[{'startDate':'2030-01-01','tokens':12345},{'startDate':'2030-01-03','tokens':67901}]}})
 else: sys.exit(2)
log({'event':'eof'})
''')
        rpc.chmod(0o700)
        self.client('--configure', json.dumps({'codexWarmupCLI': str(rpc), 'codexAuthFile': 'auth-office.json'}))
        self.wait_for(lambda value: not value['busy'])
        events = self.root / 'activity-events.jsonl'
        self.client('--usage')
        self.client('--spending')
        self.wait_for(lambda value: not value['costBusy'])
        self.assertFalse(events.exists(), 'Quota/local cost views must not start an activity server')
        self.client('--activity')
        self.wait_for(lambda value: value['activityBusy'])
        self.wait_for(lambda value: not value['activityBusy'])
        recorded = [json.loads(line) for line in events.read_text().splitlines()]
        self.assertEqual([row['method'] for row in recorded if row['event'] == 'request'],
                         ['initialize', 'initialized', 'server/read', 'account/usage/read'])
        self.assertEqual(recorded[-1]['event'], 'eof')
        start = recorded[0]
        self.assertEqual(start['auth'], str(codex_home / 'auth-office.json'))
        self.assertEqual(start['args'][-2:], ['app-server', '--stdio'])
        self.assertFalse(Path(start['cwd']).exists())
        with self.assertRaises(ProcessLookupError): os.kill(start['pid'], 0)
        settings = json.loads((self.root / 'config/codexbar/linux.json').read_text())
        self.assertEqual(settings['codexAuthFile'], 'auth-office.json')
        self.assertFalse((self.root / 'config/codexbar/warmup.json').exists())
        self.client('--activity')
        time.sleep(.15)
        self.assertEqual(len(events.read_text().splitlines()), len(recorded), 'A fresh reading should not launch again')
        cache = (self.root / 'cache/codexbar/codex-activity.json').read_text()
        self.assertIn('568876462', cache)
        self.assertNotIn('office-workspace', cache)
        self.assertNotIn('not-a-live-credential', cache)

    def test_popup_command_does_not_fetch_all_accounts(self):
        calls = len((self.root / 'calls.jsonl').read_text().splitlines())
        self.client('--popup')
        time.sleep(0.1)
        self.assertEqual(len((self.root / 'calls.jsonl').read_text().splitlines()), calls)
        self.client('--popup')

    def test_preferences_validation_and_atomic_save(self):
        self.assertFalse(self.client('--configure', '{"provider":"bad;command"}', check=False)['ok'])
        self.assertTrue(self.client('--configure', '{"provider":"claude","refreshSeconds":900,"showIdentity":true}')['ok'])
        value = self.wait_for(lambda value: value.get('entries') and value['entries'][0]['provider'] == 'claude')
        self.assertNotIn('private@example.com', json.dumps(value))
        settings = self.root / 'config/codexbar/linux.json'
        self.assertEqual(json.loads(settings.read_text())['refreshSeconds'], 900)
        self.assertEqual(settings.stat().st_mode & 0o077, 0)

    def test_antigravity_warmup_settings_do_not_enable_or_query_accounts(self):
        self.wait_for(lambda value: not value['busy'])
        before = (self.root / 'calls.jsonl').read_text()
        self.assertTrue(self.client('--configure', '{}')['ok'])
        defaults = json.loads((self.root / 'config/codexbar/linux.json').read_text())
        self.assertEqual(defaults['antigravityWarmupThirdPartyModel'], 'claude-sonnet-5-5-low')
        self.assertTrue(self.client('--configure', json.dumps({
            'antigravityWarmupCLI': str(self.root / 'agy-not-running'),
            'antigravityWarmupGeminiModel': 'gemini-fixture',
            'antigravityWarmupThirdPartyModel': 'claude-fixture'}))['ok'])
        self.client('--settings')
        time.sleep(.15)
        self.assertEqual((self.root / 'calls.jsonl').read_text(), before)
        self.assertFalse((self.root / 'config/codexbar/antigravity-warmup.json').exists())
        self.assertFalse(self.client('--configure', '{"antigravityWarmupGeminiModel":"claude-fixture"}', check=False)['ok'])
        self.assertFalse(self.client('--configure', '{"antigravityWarmupThirdPartyModel":"gemini-fixture"}', check=False)['ok'])
        self.assertFalse(self.client('--configure', '{"antigravityWarmupCLI":""}', check=False)['ok'])
        self.assertFalse(self.client('--configure', '{"antigravityWarmupArgonModel":"gemini-fixture"}', check=False)['ok'])
        self.assertFalse(self.client('--configure', '{"antigravityWarmupGeminiModel":"gemini-4-argon-low"}', check=False)['ok'])
        self.assertTrue(self.client('--configure', '{"antigravityWarmupArgonModel":"gemini-4-argon-medium"}')['ok'])
        settings = json.loads((self.root / 'config/codexbar/linux.json').read_text())
        self.assertEqual(settings['antigravityWarmupGeminiModel'], 'gemini-fixture')

    def test_invalid_config_is_not_overwritten(self):
        self.client('--quit')
        self.process.wait(timeout=4)
        settings = self.root / 'config/codexbar/linux.json'
        settings.parent.mkdir(parents=True, exist_ok=True)
        settings.write_text('{broken')
        self.process = subprocess.Popen([str(APP), '--background', '--no-tray', '--cli', str(self.fake)],
                                        env=self.environment, stdout=self.log, stderr=self.log)
        self.wait_for(lambda value: bool(value.get('entries')))
        self.assertFalse(self.client('--configure', '{"provider":"claude"}', check=False)['ok'])
        self.assertEqual(settings.read_text(), '{broken')

    def test_warmup_defaults_and_saved_blank_resolve_to_luna(self):
        settings = self.root / 'config/codexbar/linux.json'
        self.client('--configure', '{"showPace":false}')
        self.assertEqual(json.loads(settings.read_text())['codexWarmupModel'], 'gpt-5.6-luna')
        self.client('--quit')
        self.process.wait(timeout=4)
        values = json.loads(settings.read_text())
        values['codexWarmupModel'] = ''  # Older builds persisted a blank default.
        settings.write_text(json.dumps(values))
        self.process = subprocess.Popen([str(APP), '--background', '--no-tray', '--cli', str(self.fake)],
                                        env=self.environment, stdout=self.log, stderr=self.log)
        self.wait_for(lambda value: bool(value.get('entries')) and not value['busy'])
        self.client('--configure', '{"showPace":true}')
        self.assertEqual(json.loads(settings.read_text())['codexWarmupModel'], 'gpt-5.6-luna')
        self.client('--configure', '{"codexWarmupModel":"   "}')
        self.assertEqual(json.loads(settings.read_text())['codexWarmupModel'], 'gpt-5.6-luna')
        self.assertFalse((settings.parent / 'warmup.json').exists())
        calls = [json.loads(line) for line in (self.root / 'calls.jsonl').read_text().splitlines()]
        self.assertTrue(all(call['args'][0] == 'usage' for call in calls))

    def test_old_response_cannot_replace_new_selection(self):
        (self.root / 'state.json').write_text('{"delay":0.5}')
        self.client('--refresh')
        self.wait_for(lambda value: value['busy'])
        self.client('--configure', '{"provider":"claude"}')
        self.assertEqual(self.client('--snapshot')['entries'], [])
        value = self.wait_for(lambda value: value.get('entries') and not value['busy'])
        self.assertEqual(value['entries'][0]['provider'], 'claude')

    def test_failed_refresh_preserves_previous_usage(self):
        (self.root / 'state.json').write_text('{"invalid":true}')
        self.client('--refresh')
        value = self.wait_for(lambda value: bool(value.get('error')))
        self.assertTrue(value['stale'])
        self.assertEqual(value['summary'], 'CX 60%')

    def test_refresh_on_open_is_optional_and_does_not_scan_spending(self):
        calls = self.root / 'calls.jsonl'
        self.client('--usage')
        time.sleep(0.15)
        self.assertEqual(len(calls.read_text().splitlines()), 1)
        self.client('--configure', '{"refreshOnOpen":true}')
        self.wait_for(lambda value: bool(value.get('entries')) and not value['busy'])
        previous = len(calls.read_text().splitlines())
        self.client('--usage')
        end = time.monotonic() + 4
        while len(calls.read_text().splitlines()) == previous and time.monotonic() < end:
            time.sleep(0.05)
        self.assertEqual(len(calls.read_text().splitlines()), previous + 1)
        for line in calls.read_text().splitlines():
            self.assertEqual(json.loads(line)['args'][0], 'usage')

    def test_failed_spending_preserves_previous_scan(self):
        self.client('--spending')
        self.wait_for(lambda value: value.get('costProviders') == 1 and not value['costBusy'])
        (self.root / 'state.json').write_text('{"invalid":true}')
        self.client('--refresh')
        value = self.wait_for(lambda value: bool(value.get('costError')))
        self.assertEqual(value['costProviders'], 1)

    def test_spending_fetches_only_configured_history_providers(self):
        self.client('--configure', '{"provider":"custom","providerOrder":["codex","antigravity"]}')
        self.wait_for(lambda value: not value['busy'] and len(value['entries']) == 2)
        self.client('--spending')
        self.wait_for(lambda value: value['costProviders'] == 2 and not value['costBusy'])
        calls = [json.loads(line)['args'] for line in (self.root / 'calls.jsonl').read_text().splitlines()]
        cost_providers = [args[args.index('--provider') + 1] for args in calls if args[0] == 'cost']
        self.assertCountEqual(cost_providers, ['codex', 'antigravity'])
        self.assertTrue(all('--breakdown' in args for args in calls if args[0] == 'cost'))

    def test_custom_provider_order_and_selection(self):
        self.client('--configure', '{"provider":"custom","providerOrder":["claude","codex"]}')
        value = self.wait_for(lambda value: len(value.get('entries', [])) == 2 and not value['busy'])
        self.assertEqual([row['provider'] for row in value['entries']], ['claude', 'codex'])
        self.client('--settings')
        self.client('--usage')
        calls = [json.loads(line) for line in (self.root / 'calls.jsonl').read_text().splitlines()]
        # Display order is asserted above. Independent subprocesses may reach the
        # fixture in either order; a scheduling race is not a provider-order bug.
        self.assertCountEqual([call['args'][call['args'].index('--provider') + 1] for call in calls[-2:]], ['claude', 'codex'])
        self.assertFalse(self.client('--configure', '{"providerOrder":["codex","codex"]}', check=False)['ok'])
        self.assertFalse(self.client('--configure', '{"providerOrder":[]}', check=False)['ok'])

    def test_antigravity_uses_named_quota_summary_windows(self):
        self.client('--configure', '{"provider":"antigravity"}')
        value = self.wait_for(lambda value: value.get('entries') and value['entries'][0]['provider'] == 'antigravity')
        self.assertEqual([window['label'] for window in value['entries'][0]['windows']], ['Gemini 5-hour', 'Gemini weekly'])
        self.assertEqual([window['displayValue'] for window in value['entries'][0]['windows']], [75, 50])

    def test_custom_provider_partial_failure_keeps_other_results(self):
        self.client('--configure', '{"provider":"custom","providerOrder":["claude","codex"]}')
        self.wait_for(lambda value: len(value.get('entries', [])) == 2 and not value['busy'])
        (self.root / 'state.json').write_text('{"failProvider":"claude"}')
        self.client('--refresh')
        value = self.wait_for(lambda value: bool(value.get('error')) and not value['busy'])
        self.assertEqual([row['provider'] for row in value['entries']], ['claude', 'codex'])
        self.assertTrue(value['stale'])

    def test_selection_change_during_custom_batch(self):
        (self.root / 'state.json').write_text('{"delay":0.3}')
        self.client('--configure', '{"provider":"custom","providerOrder":["claude","codex"]}')
        self.wait_for(lambda value: value['busy'])
        self.client('--configure', '{"provider":"gemini"}')
        value = self.wait_for(lambda value: bool(value.get('entries')) and not value['busy'])
        self.assertEqual([row['provider'] for row in value['entries']], ['gemini'])

    def test_autostart_toggle_is_independent_of_preferences(self):
        self.assertFalse(self.client('--autostart', 'status')['enabled'])
        self.assertTrue(self.client('--autostart', 'enable')['enabled'])
        path = self.root / 'config/autostart/com.steipete.CodexBar.desktop'
        self.assertIn('--background', path.read_text())
        self.assertFalse(self.client('--autostart', 'disable')['enabled'])
        self.assertIn('Hidden=true', path.read_text())
        self.assertFalse(self.client('--autostart', 'invalid', check=False)['ok'])

    def test_service_login_toggle_does_not_create_a_second_autostart(self):
        unit = self.root / 'config/systemd/user/codexbar.service'
        unit.parent.mkdir(parents=True)
        unit.write_text('# synthetic installed service\n')
        tools = self.root / 'tools'; tools.mkdir()
        control = tools / 'systemctl'
        control.write_text('''#!/usr/bin/python3
import json,os,pathlib,sys
root=pathlib.Path(os.environ['FIXTURE_HOME']); args=sys.argv[1:]
with (root/'service-calls').open('a') as log: log.write(json.dumps(args)+'\\n')
assert args[0]=='--user' and args[-1]=='codexbar.service'
enabled=root/'enabled'
if args[1]=='is-enabled': sys.exit(0 if enabled.exists() else 1)
if args[1]=='enable': enabled.touch()
elif args[1]=='disable': enabled.unlink(missing_ok=True)
else: sys.exit(2)
''')
        control.chmod(0o755)
        # Restart the synthetic owner with the stub control executable on PATH.
        # --service bypasses launcher delegation; this test never touches systemd.
        self.client('--quit'); self.process.wait(timeout=4)
        self.environment['PATH'] = str(tools) + os.pathsep + self.environment['PATH']
        self.process = subprocess.Popen([str(APP), '--background', '--service', '--no-tray', '--cli', str(self.fake)],
                                        env=self.environment, stdout=self.log, stderr=self.log)
        self.wait_for(lambda value: not value.get('busy', True))
        self.assertFalse(self.client('--autostart', 'status')['enabled'])
        self.assertTrue(self.client('--autostart', 'enable')['enabled'])
        self.assertFalse(self.client('--autostart', 'disable')['enabled'])
        self.assertFalse((self.root / 'config/autostart/com.steipete.CodexBar.desktop').exists())
        self.assertIsNone(self.process.poll())  # Disabling login does not stop the current app.
        calls = [json.loads(line)[1] for line in (self.root/'service-calls').read_text().splitlines()]
        self.assertIn('enable', calls); self.assertIn('disable', calls)
        self.assertNotIn('stop', calls)

    def test_service_owner_cannot_report_success_by_forwarding_to_another_instance(self):
        result = subprocess.run([str(APP), '--background', '--service'], env=self.environment,
                                capture_output=True, text=True, timeout=5)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('already running', result.stderr)
        self.assertEqual(self.client('--snapshot')['pid'], self.process.pid)

    def test_failed_service_start_does_not_fall_back_to_unmanaged_launch(self):
        self.client('--quit'); self.process.wait(timeout=4)
        unit = self.root / 'config/systemd/user/codexbar.service'; unit.parent.mkdir(parents=True)
        unit.write_text('# synthetic installed service\n')
        tools = self.root / 'tools'; tools.mkdir()
        control = tools / 'systemctl'; control.write_text('#!/bin/sh\nexit 1\n'); control.chmod(0o755)
        self.environment['PATH'] = str(tools) + os.pathsep + self.environment['PATH']
        before = (self.root/'calls.jsonl').read_text()
        result = subprocess.run([str(APP), '--background'], env=self.environment, capture_output=True,
                                text=True, timeout=5)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('Cannot start codexbar.service', result.stderr)
        self.assertEqual((self.root/'calls.jsonl').read_text(), before)
        self.assertFalse((self.runtime/'codexbar-linux/desktop.lock').exists())

    def test_sigterm_gracefully_exits_and_cleans_owned_provider_jobs(self):
        (self.root/'state.json').write_text('{"delay":3}')
        self.client('--refresh')
        self.wait_for(lambda value: value.get('busy', False))
        self.process.send_signal(signal.SIGTERM)
        self.assertEqual(self.process.wait(timeout=5), 0)
        self.assertFalse((self.runtime/'codexbar-linux/desktop.lock').exists())
        self.assertFalse((self.runtime/'codexbar-linux/desktop.sock').exists())

    def test_display_changes_preserve_usage_without_a_provider_query(self):
        count = len((self.root / 'calls.jsonl').read_text().splitlines())
        self.client('--configure', '{"quotaDisplay":"used","resetDisplay":"absolute"}')
        value = self.client('--snapshot')
        self.assertEqual(value['summary'], 'CX 40%')
        self.assertEqual(value['entries'][0]['windows'][0]['displayValue'], 40)
        self.assertEqual(value['entries'][0]['windows'][0]['displaySuffix'], 'used')
        self.assertFalse(value['busy'])
        self.assertEqual(len((self.root / 'calls.jsonl').read_text().splitlines()), count)

    def test_display_settings_validation(self):
        self.assertTrue(self.client('--configure', '{"quotaDisplay":"used","resetDisplay":"both","showPace":false,"trayStyle":"icon","followOmarchyTheme":true}')['ok'])
        self.assertFalse(self.client('--configure', '{"resetDisplay":"nonsense"}', check=False)['ok'])

    def test_windows_and_cost_scan_use_existing_backend(self):
        pid = self.client('--snapshot')['pid']
        self.client('--settings')
        self.client('--spending')
        value = self.wait_for(lambda value: value.get('costProviders') == 1)
        self.assertEqual(value['pid'], pid)
        self.log.flush(); self.log.seek(0)
        log = self.log.read()
        for error in ['ReferenceError', 'TypeError', 'failed to load', 'Cannot assign', 'Unable to assign', 'Binding loop']:
            self.assertNotIn(error, log)


if __name__ == '__main__':
    unittest.main()
