"""Installer/unit contract tests. All systemctl calls are stubbed or offline."""
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location('codexbar_user_service', ROOT / 'user_service.py')
service = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(service)


class UserServiceTests(unittest.TestCase):
    def test_unit_is_graphical_and_contains_no_terminal_credentials(self):
        unit = service.unit_text('/home/user/.local/bin/codexbar-linux', {
            'PATH': '/safe/bin:/usr/bin', 'CODEX_HOME': '/home/user/.codex',
            'DISPLAY': ':99', 'XAUTHORITY': '/stale/auth', 'DBUS_SESSION_BUS_ADDRESS': 'private-bus',
            'OPENAI_API_KEY': 'PRIVATE-CREDENTIAL', 'CODEX_AUTH_FILE': 'auth-do-not-capture.json'})
        for text in ['PartOf=graphical-session.target', 'After=graphical-session-pre.target',
                     'After=org.gnome.SettingsDaemon.XSettings.service',
                     'WantedBy=graphical-session.target', '--background --service', 'Restart=on-failure',
                     'KillMode=control-group', 'TimeoutStopSec=20', 'RestartSec=5']:
            self.assertIn(text, unit)
        for text in ['PRIVATE-CREDENTIAL', ':99', '/stale/auth', 'private-bus', 'auth-do-not-capture',
                     'After=graphical-session.target', 'WantedBy=default.target', 'ExecStop=', 'Restart=always']:
            self.assertNotIn(text, unit)

    def test_desktop_scaling_order_does_not_start_gnome_or_force_a_scale(self):
        unit = service.unit_text('/home/user/.local/bin/codexbar-linux', {})
        self.assertIn('After=org.gnome.SettingsDaemon.XSettings.service', unit)
        for line in unit.splitlines():
            if line.startswith(('Wants=', 'Requires=', 'BindsTo=')):
                self.assertNotIn('org.gnome.SettingsDaemon', line)
        self.assertNotIn('QT_SCALE_FACTOR', unit)
        self.assertNotIn('QT_FONT_DPI', unit)

    def test_paths_are_escaped_for_systemd_not_shell(self):
        self.assertEqual(service.quote('/tmp/a b%$"\\', command=True), '"/tmp/a b%%$$\\"\\\\"')
        for bad in ['a\nb', 'a\rb', 'a\x00b', 'a\tb']:
            with self.assertRaises(ValueError):
                service.quote(bad)

    def test_systemd_offline_verification(self):
        with tempfile.TemporaryDirectory() as directory:
            unit = Path(directory) / service.UNIT
            unit.write_text(service.unit_text('/usr/bin/true', {}))
            result = subprocess.run(['systemd-analyze', '--user', 'verify', str(unit)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)

    def test_custom_or_masked_unit_not_overwritten(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            unit = root / 'systemd/user/codexbar.service'
            unit.parent.mkdir(parents=True)
            for masked in (False, True):
                if masked:
                    unit.unlink(); unit.symlink_to('/dev/null')
                else:
                    unit.write_text('[Service]\nExecStart=/other-app\n')
                with patch.object(service, 'control') as control, self.assertRaises(ValueError):
                    service.inspect(root, False)
                control.assert_not_called()

    def test_existing_disabled_preference_survives_upgrade(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            unit = root / 'systemd/user/codexbar.service'; unit.parent.mkdir(parents=True)
            unit.write_text(service.unit_text('/usr/bin/true', {}))
            def control(*args, **kwargs):
                return subprocess.CompletedProcess(args, 1 if args[0] == 'is-enabled' else 0,
                                                   'DISPLAY=:1\n', '')
            with patch.object(service, 'control', side_effect=control):
                _, enabled, graphical = service.inspect(root, False)
            self.assertFalse(enabled); self.assertTrue(graphical)

    def test_legacy_disabled_autostart_is_preserved(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory); startup = root / 'autostart/com.steipete.CodexBar.desktop'
            startup.parent.mkdir(); startup.write_text('[Desktop Entry]\nHidden=true\n')
            with patch.object(service, 'control', return_value=subprocess.CompletedProcess([], 0, 'DISPLAY=:1\n', '')):
                self.assertFalse(service.inspect(root, False)[1])

    def test_busy_work_refuses_install_without_stop(self):
        with patch.object(service, 'snapshot', return_value={'pid': 999, 'busy': True}), \
                patch.object(service.time, 'monotonic', side_effect=[0, 121]), \
                patch.object(service, 'control') as control:
            with self.assertRaisesRegex(RuntimeError, 'still checking/pinging'):
                service.stop_for_install('/test/binary')
            control.assert_not_called()

    def test_installer_service_handover_and_upgrade_preserve_preferences(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory); home = root / 'home'; home.mkdir(); tools = root / 'bin'; tools.mkdir()
            events = root / 'events'
            sysctl = tools / 'systemctl'
            sysctl.write_text('''#!/usr/bin/python3
import json,os,pathlib,sys
r=pathlib.Path(os.environ['FIXTURE_ROOT']); args=sys.argv[1:]
with (r/'events').open('a') as f: f.write(json.dumps(args)+'\\n')
cmd=args[1]
if cmd=='show-environment': print('DISPLAY=:99'); sys.exit(0)
if cmd=='is-active': sys.exit(0 if args[-1]=='graphical-session.target' else 3)
if cmd=='is-enabled': sys.exit(0 if (r/'enabled').exists() else 1)
if cmd=='enable': (r/'enabled').touch()
if cmd=='disable': (r/'enabled').unlink(missing_ok=True)
if cmd=='start': (r/'started').touch()
if cmd=='show': print('424242')
''')
            sysctl.chmod(0o755)
            binary = root / 'codexbar-linux'
            binary.write_text('''#!/usr/bin/python3
import json,os,pathlib,sys
r=pathlib.Path(os.environ['FIXTURE_ROOT'])
if sys.argv[1:]!=['--snapshot']: sys.exit(4)
if not (r/'started').exists(): print('CodexBar desktop is not running',file=sys.stderr);sys.exit(1)
print(json.dumps({'pid':424242,'busy':False}))
''')
            binary.chmod(0o755)
            config = home / 'config'; prefs = config / 'codexbar/linux.json'; prefs.parent.mkdir(parents=True)
            prefs.write_text(json.dumps({'provider': 'custom', 'codexAuthFile': 'auth-office.json', 'executable': '/usr/bin/true'}))
            schedule = prefs.with_name('antigravity-warmup.json'); schedule.write_text('{"preserve":"exactly"}')
            env = dict(os.environ, HOME=str(home), XDG_CONFIG_HOME=str(config), XDG_DATA_HOME=str(home/'data'),
                       PATH=str(tools)+':/usr/bin:/bin', FIXTURE_ROOT=str(root), OPENAI_API_KEY='DO-NOT-STORE')
            command = ['/usr/bin/python3', str(ROOT/'install.py'), '--binary', str(binary), '--cli', '/usr/bin/true']
            subprocess.run(command+['--user-service'], env=env, capture_output=True, check=True, text=True)
            self.assertTrue((root/'started').exists()); self.assertTrue((root/'enabled').exists())
            self.assertIn('Hidden=true', (config/'autostart/com.steipete.CodexBar.desktop').read_text())
            self.assertNotIn('DO-NOT-STORE', (config/'systemd/user/codexbar.service').read_text())
            self.assertEqual(json.loads(prefs.read_text())['codexAuthFile'], 'auth-office.json')
            self.assertEqual(schedule.read_text(), '{"preserve":"exactly"}')
            # An ordinary subsequent installation retains service mode and a
            # user-disabled login preference. Pretend the app is already stopped.
            (root/'started').unlink(); (root/'enabled').unlink()
            subprocess.run(command, env=env, capture_output=True, check=True, text=True)
            self.assertFalse((root/'enabled').exists()); self.assertTrue((root/'started').exists())
            self.assertTrue(list(prefs.parent.glob('linux.json.backup-*')))
            actions = [json.loads(line)[1] for line in events.read_text().splitlines()]
            self.assertEqual(actions.count('start'), 2)
            self.assertEqual(actions.count('daemon-reload'), 2)
            self.assertNotIn('import-environment', actions)


if __name__ == '__main__':
    unittest.main()
