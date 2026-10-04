#!/usr/bin/env python3
"""Run GUI tests with private runtime paths BEFORE starting D-Bus or Qt.

A private session bus alone is insufficient: activated services inherit the
bus daemon's environment, not the test fixture's later HOME/XDG overrides.
Never let a test accessibility bus share the desktop's at-spi socket directory.
"""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def isolated_environment(root: Path, inherited: dict[str, str]) -> dict[str, str]:
    env = dict(inherited)
    paths = {
        'HOME': 'home', 'XDG_CONFIG_HOME': 'config', 'XDG_DATA_HOME': 'data',
        'XDG_STATE_HOME': 'state', 'XDG_CACHE_HOME': 'cache',
        'XDG_RUNTIME_DIR': 'runtime', 'TMPDIR': 'tmp', 'CODEX_HOME': 'codex',
    }
    for key, directory in paths.items():
        path = root / directory
        path.mkdir(mode=0o700)
        env[key] = str(path)
    for key in ('DBUS_SESSION_BUS_ADDRESS', 'DBUS_STARTER_ADDRESS', 'DBUS_STARTER_BUS_TYPE',
                'AT_SPI_BUS_ADDRESS', 'DISPLAY', 'WAYLAND_DISPLAY', 'XAUTHORITY',
                'CODEX_AUTH_FILE', 'QT_LINUX_ACCESSIBILITY_ALWAYS_ON'):
        env.pop(key, None)
    env.update({
        'CODEXBAR_TEST_RUNTIME_ROOT': str(root),
        'CODEXBAR_TEST_PRIVATE_BUS': '1', 'CODEXBAR_TEST_PRIVATE_DISPLAY': '1',
        'SESSION_MANAGER': '', 'GTK_MODULES': '', 'NO_AT_BRIDGE': '1',
        'QT_ACCESSIBILITY': '0', 'QT_QPA_PLATFORM': 'xcb', 'QT_QPA_PLATFORMTHEME': '',
        'QT_QUICK_BACKEND': 'software', 'GIO_USE_VFS': 'local', 'GSETTINGS_BACKEND': 'memory',
        'XDG_SESSION_TYPE': 'x11',
    })
    return env


def main(arguments: list[str]) -> int:
    if arguments[:1] == ['--']:
        arguments = arguments[1:]
    if not arguments:
        print('Usage: run_isolated_gui.py -- COMMAND [ARG ...]', file=sys.stderr)
        return 2
    for program in ('dbus-run-session', 'xvfb-run', 'Xvfb', 'xauth'):
        if shutil.which(program) is None:
            print(f'Missing GUI test dependency: {program}', file=sys.stderr)
            return 2
    with tempfile.TemporaryDirectory(prefix='codexbar-gui-tests-') as temporary:
        env = isolated_environment(Path(temporary), dict(os.environ))
        command = ['dbus-run-session', '--', 'xvfb-run', '-a', '-s', '-screen 0 1600x1200x24', *arguments]
        result = subprocess.run(command, env=env, check=False)
        return result.returncode if result.returncode >= 0 else 128 - result.returncode


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
