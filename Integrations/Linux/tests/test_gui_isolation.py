"""Test the environment used to launch GUI tests, without starting a GUI."""
import os
from pathlib import Path
import socket
import tempfile
import unittest

from run_isolated_gui import isolated_environment


class GuiIsolationTests(unittest.TestCase):
    def test_all_runtime_paths_are_private_before_bus_startup(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            parent = {'HOME': '/real/home', 'XDG_RUNTIME_DIR': '/run/user/1000',
                      'AT_SPI_BUS_ADDRESS': 'unix:path=/real/at-spi', 'GTK_MODULES': 'gail:atk-bridge',
                      'DBUS_SESSION_BUS_ADDRESS': 'unix:path=/real/bus', 'DISPLAY': ':1',
                      'SESSION_MANAGER': 'live-session', 'QT_ACCESSIBILITY': '1',
                      'CODEX_AUTH_FILE': 'auth-private.json'}
            original = dict(parent)
            child = isolated_environment(root, parent)
            self.assertEqual(parent, original)
            for key in ('HOME', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_STATE_HOME',
                        'XDG_CACHE_HOME', 'XDG_RUNTIME_DIR', 'TMPDIR', 'CODEX_HOME'):
                self.assertEqual(Path(child[key]).parent, root)
                self.assertEqual(os.stat(child[key]).st_mode & 0o777, 0o700)
            for key in ('AT_SPI_BUS_ADDRESS', 'DBUS_SESSION_BUS_ADDRESS', 'DISPLAY', 'CODEX_AUTH_FILE'):
                self.assertNotIn(key, child)
            self.assertEqual(child['GTK_MODULES'], '')
            self.assertEqual(child['SESSION_MANAGER'], '')
            self.assertEqual(child['QT_ACCESSIBILITY'], '0')
            self.assertEqual(child['CODEXBAR_TEST_RUNTIME_ROOT'], str(root))

    def test_test_socket_cleanup_cannot_unlink_parent_socket(self):
        with tempfile.TemporaryDirectory() as temporary:
            parent_runtime = Path(temporary)
            (parent_runtime / 'at-spi').mkdir()
            parent_socket = parent_runtime / 'at-spi/bus_1'
            with socket.socket(socket.AF_UNIX) as live:
                live.bind(str(parent_socket))
                inode = parent_socket.stat().st_ino
                with tempfile.TemporaryDirectory() as test_root:
                    env = isolated_environment(Path(test_root), {'XDG_RUNTIME_DIR': str(parent_runtime)})
                    child_dir = Path(env['XDG_RUNTIME_DIR']) / 'at-spi'
                    child_dir.mkdir()
                    with socket.socket(socket.AF_UNIX) as child:
                        child.bind(str(child_dir / 'bus_1'))
                self.assertEqual(parent_socket.stat().st_ino, inode)


if __name__ == '__main__':
    unittest.main()
