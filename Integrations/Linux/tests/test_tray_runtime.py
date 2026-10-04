"""Full-binary SNI -> popup smoke test. Launch via run_isolated_gui.py."""
import ctypes
import json
import os
from pathlib import Path
import subprocess
import tempfile
import time
import unittest

APP = Path(os.environ.get('CODEXBAR_LINUX_BINARY', '.local/linux-build/codexbar-linux')).resolve()
ISOLATION_ROOT = os.environ.get('CODEXBAR_TEST_RUNTIME_ROOT', '')
ISOLATED = (bool(ISOLATION_ROOT) and
            Path(os.environ.get('XDG_RUNTIME_DIR', '')).resolve() == (Path(ISOLATION_ROOT) / 'runtime').resolve() and
            os.environ.get('CODEXBAR_TEST_PRIVATE_BUS') == '1' and os.environ.get('CODEXBAR_TEST_PRIVATE_DISPLAY') == '1')


class XKeyEvent(ctypes.Structure):
    _fields_ = [('type', ctypes.c_int), ('serial', ctypes.c_ulong), ('send_event', ctypes.c_int),
                ('display', ctypes.c_void_p), ('window', ctypes.c_ulong), ('root', ctypes.c_ulong),
                ('subwindow', ctypes.c_ulong), ('time', ctypes.c_ulong),
                ('x', ctypes.c_int), ('y', ctypes.c_int), ('x_root', ctypes.c_int), ('y_root', ctypes.c_int),
                ('state', ctypes.c_uint), ('keycode', ctypes.c_uint), ('same_screen', ctypes.c_int)]


class XEvent(ctypes.Union):
    _fields_ = [('type', ctypes.c_int), ('key', XKeyEvent), ('pad', ctypes.c_long * 24)]


class DesktopInputProbe:
    """Independent X client simulating a desktop shortcut owner/capture tool.

    No live input, configured keybindings, or credentials are accessed. Only use
    on this suite's private Xvfb display; release every grab on exit.
    """
    def __init__(self):
        if not ISOLATED:
            raise RuntimeError('Input tests require a private Xvfb/D-Bus session')
        self.x = ctypes.CDLL('libX11.so.6')
        self.xtst = ctypes.CDLL('libXtst.so.6')
        pointer, number, flag = ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int
        signatures = {
            'XOpenDisplay': ([ctypes.c_char_p], pointer),
            'XCloseDisplay': ([pointer], flag),
            'XDefaultRootWindow': ([pointer], number),
            'XStringToKeysym': ([ctypes.c_char_p], number),
            'XKeysymToKeycode': ([pointer, number], ctypes.c_ubyte),
            'XSelectInput': ([pointer, number, ctypes.c_long], flag),
            'XGrabKey': ([pointer, flag, ctypes.c_uint, number, flag, flag, flag], flag),
            'XSetInputFocus': ([pointer, number, flag, number], flag),
            'XGrabKeyboard': ([pointer, number, flag, flag, flag, number], flag),
            'XGrabPointer': ([pointer, number, flag, ctypes.c_uint, flag, flag, number, number, number], flag),
            'XUngrabKeyboard': ([pointer, number], flag),
            'XUngrabPointer': ([pointer, number], flag),
            'XPending': ([pointer], flag),
            'XNextEvent': ([pointer, ctypes.POINTER(XEvent)], flag),
            'XSync': ([pointer, flag], flag),
        }
        for name, (args, result) in signatures.items():
            getattr(self.x, name).argtypes = args
            getattr(self.x, name).restype = result
        self.xtst.XTestFakeKeyEvent.argtypes = [pointer, ctypes.c_uint, flag, number]
        self.xtst.XTestFakeKeyEvent.restype = flag
        self.display = self.x.XOpenDisplay(None)
        if not self.display:
            raise RuntimeError('Cannot open private Xvfb display')
        self.root = self.x.XDefaultRootWindow(self.display)
        self.x.XSelectInput(self.display, self.root, (1 << 0) | (1 << 1))

    def close(self):
        if self.display:
            self.x.XUngrabKeyboard(self.display, 0)
            self.x.XUngrabPointer(self.display, 0)
            self.x.XSync(self.display, 0)
            self.x.XCloseDisplay(self.display)
            self.display = None

    def keycode(self, name):
        code = self.x.XKeysymToKeycode(self.display, self.x.XStringToKeysym(name.encode()))
        if not code:
            raise RuntimeError(f'Unknown key: {name}')
        return code

    def install_shortcut(self, key, modifiers):
        code = self.keycode(key)
        self.x.XGrabKey(self.display, code, modifiers, self.root, 0, 1, 1)
        self.x.XSync(self.display, 0)
        return code

    def press(self, keys):
        codes = [self.keycode(key) for key in keys]
        try:
            for code in codes:
                self.xtst.XTestFakeKeyEvent(self.display, code, 1, 0)
        finally:
            for code in reversed(codes):
                self.xtst.XTestFakeKeyEvent(self.display, code, 0, 0)
            self.x.XSync(self.display, 0)

    def take_keypresses(self):
        presses = []
        while self.x.XPending(self.display):
            event = XEvent()
            self.x.XNextEvent(self.display, ctypes.byref(event))
            if event.type == 2:
                presses.append((event.key.keycode, event.key.state))
        return presses


@unittest.skipUnless(ISOLATED, 'Run via run_isolated_gui.py, not on the live desktop')
class NativePopupRuntimeTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix='codexbar-native-popup-')
        self.root = Path(self.temporary.name)
        runtime = self.root / 'runtime'
        runtime.mkdir(mode=0o700)
        config = self.root / 'config/codexbar'
        config.mkdir(parents=True)
        (config / 'linux.json').write_text(json.dumps({
            'provider': 'custom', 'providerOrder': ['codex', 'antigravity'], 'showStatus': False,
        }))
        codex = self.root / 'codex'
        codex.mkdir()
        for name in ['auth.json', 'auth-office.json']:
            (codex / name).write_text('{}')
        self.env = dict(os.environ, HOME=str(self.root), CODEX_HOME=str(codex),
                        XDG_CONFIG_HOME=str(self.root / 'config'), XDG_DATA_HOME=str(self.root / 'data'),
                        XDG_STATE_HOME=str(self.root / 'state'), XDG_RUNTIME_DIR=str(runtime),
                        QT_QPA_PLATFORM='xcb', QT_QPA_PLATFORMTHEME='', CODEXBAR_TRAY_MODE='popup',
                        SESSION_MANAGER='', GIO_USE_VFS='local', NO_AT_BRIDGE='1', QT_ACCESSIBILITY='0',
                        QT_QUICK_BACKEND='software')
        self.env.pop('CODEX_AUTH_FILE', None)
        cli = self.root / 'fake-cli'
        cli.write_text('''#!/usr/bin/python3
import json,sys,time
args=sys.argv[1:]
if args[0]=='config':
 print(json.dumps([{'provider':p,'displayName':p.title()} for p in ['codex','antigravity']]))
 sys.exit(0)
provider=args[args.index('--provider')+1]
time.sleep(0.2)
print(json.dumps([{'provider':provider,'usage':{'primary':{'usedPercent':32,'windowMinutes':300,'resetsAt':'2030-01-01T00:00:00Z'}}}]))
''')
        cli.chmod(0o700)
        self.log = (self.root / 'app.log').open('w+')
        self.process = subprocess.Popen([str(APP), '--background', '--cli', str(cli)], env=self.env,
                                        stdout=self.log, stderr=self.log)
        self.service = f'org.kde.StatusNotifierItem-{self.process.pid}-1'
        self.events = None
        self.wait(lambda: self.snapshot().get('entries') and not self.snapshot().get('busy'))

    def tearDown(self):
        if self.events is not None:
            self.events.terminate()
            self.events.wait(timeout=3)
        try:
            self.command([str(APP), '--quit'])
            self.process.wait(timeout=4)
        except (subprocess.SubprocessError, OSError):
            self.process.kill()
            self.process.wait(timeout=3)
        self.log.flush()
        self.log.seek(0)
        log = self.log.read()
        self.log.close()
        self.temporary.cleanup()
        for error in ['ReferenceError', 'TypeError', 'Polish loop', 'Binding loop', 'Cannot assign']:
            self.assertNotIn(error, log)

    def command(self, args, check=True):
        return subprocess.run(args, env=self.env, capture_output=True, text=True, timeout=5, check=check)

    def snapshot(self):
        result = self.command([str(APP), '--snapshot'], check=False)
        return json.loads(result.stdout) if result.returncode == 0 and result.stdout.strip() else {}

    def wait(self, predicate):
        until = time.monotonic() + 8
        while time.monotonic() < until:
            if predicate():
                return
            if self.process.poll() is not None:
                self.log.seek(0)
                self.fail(self.log.read())
            time.sleep(0.04)
        self.fail('Timed out waiting for popup state')

    def windows(self):
        return self.command(['xdotool', 'search', '--onlyvisible', '--name', '^CodexBar Quotas$'], check=False).stdout.split()

    def activate(self):
        self.command(['xdotool', 'mousemove', '400', '20'])
        self.command(['busctl', '--user', 'call', self.service, '/StatusNotifierItem',
                      'org.kde.StatusNotifierItem', 'Activate', 'ii', '400', '20'])

    def test_native_activation_and_refresh_do_not_remap_popup(self):
        icon = self.command(['busctl', '--user', 'get-property', self.service, '/StatusNotifierItem',
                             'org.kde.StatusNotifierItem', 'IconName']).stdout
        self.assertIn('"codexbar"', icon)
        self.activate()
        self.wait(lambda: len(self.windows()) == 1)
        window = self.windows()[0]
        with (self.root / 'events.log').open('w+') as log:
            self.events = subprocess.Popen(['stdbuf', '-oL', 'xev', '-id', window, '-event', 'structure'],
                                           env=self.env, stdout=log, stderr=log)
            time.sleep(0.1)
            for used in [True, False, True, False]:
                self.command([str(APP), '--configure', json.dumps({'quotaDisplay': 'used' if used else 'remaining'})])
            self.command([str(APP), '--refresh'])
            self.wait(lambda: not self.snapshot().get('busy'))
            self.assertEqual(self.windows(), [window])
            log.flush()
            log.seek(0)
            events = log.read()
            self.assertNotIn('UnmapNotify', events)
            self.assertNotIn('DestroyNotify', events)
            self.events.terminate()
            self.events.wait(timeout=3)
            self.events = None
        self.command(['xdotool', 'mousemove', '20', '1000', 'click', '1'])
        self.wait(lambda: not self.windows())
        self.activate()
        self.wait(lambda: self.windows() == [window])
        # Xvfb has no window manager to honor activateWindow().
        self.command(['xdotool', 'windowfocus', '--sync', window])
        self.command(['xdotool', 'key', 'Escape'])
        self.wait(lambda: not self.windows())

    def test_screenshot_shortcuts_and_capture_grabs_are_available(self):
        probe = DesktopInputProbe()
        try:
            shortcuts = [(['Print'], 'Print', 0), (['Super_L', 'Alt_L', 'p'], 'p', (1 << 6) | (1 << 3))]
            for keys, key, modifiers in shortcuts:
                probe.install_shortcut(key, modifiers)
            self.activate()
            self.wait(lambda: len(self.windows()) == 1)
            window = self.windows()[0]
            for keys, key, modifiers in shortcuts:
                # The popup really owns normal focus; root passive shortcuts
                # must still win. Calling QTest::keyClick alone cannot prove it.
                self.command(['xdotool', 'windowfocus', '--sync', window])
                probe.take_keypresses()
                probe.press(keys)
                received = []
                def shortcut_received():
                    received.extend(probe.take_keypresses())
                    return any(code == probe.keycode(key) and state & modifiers == modifiers for code, state in received)
                self.wait(shortcut_received)
                self.assertEqual(self.windows(), [window])

            # Region-capture tools need BOTH grabs. A Qt::Popup makes these
            # return AlreadyGrabbed (1), even with an empty keyboardGrabber().
            self.assertEqual(probe.x.XGrabKeyboard(probe.display, probe.root, 0, 1, 1, 0), 0)
            self.assertEqual(probe.x.XGrabPointer(probe.display, probe.root, 0, (1 << 2) | (1 << 3), 1, 1, 0, 0, 0), 0)
            probe.x.XSync(probe.display, 0)
            self.command(['xdotool', 'mousemove', '20', '1000', 'click', '1'])
            time.sleep(0.15)
            self.assertEqual(self.windows(), [window], 'Screenshot overlay must not dismiss the panel it is capturing')
            probe.close()
            self.command(['xdotool', 'mousemove', '20', '1000', 'click', '1'])
            self.wait(lambda: not self.windows())
        finally:
            probe.close()


if __name__ == '__main__':
    unittest.main()
