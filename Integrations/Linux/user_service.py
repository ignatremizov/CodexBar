"""Systemd user-service installation helpers. Never import a shell's whole environment."""
import json
import os
from pathlib import Path
import subprocess
import time

UNIT = 'codexbar.service'
MARKER = '# Managed by the CodexBar Linux installer.'


def control(*args, check=True):
    return subprocess.run(['systemctl', '--user', *args], check=check, capture_output=True,
                          text=True, timeout=30)


def quote(value, *, command=False):
    value = str(value)
    if any(ord(c) < 32 for c in value):
        raise ValueError('Control characters are not allowed in service paths or environment')
    value = value.replace('\\', '\\\\').replace('"', '\\"').replace('%', '%%')
    if command:
        value = value.replace('$', '$$')
    return '"' + value + '"'


def unit_text(binary, environment):
    # DISPLAY, XAUTHORITY, the session bus, and the runtime directory belong to
    # the graphical-session manager, not a captured terminal or yesterday's login.
    keys = ('PATH', 'CODEX_HOME', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_STATE_HOME', 'XDG_CACHE_HOME')
    variables = ''.join('Environment=' + quote(key + '=' + environment[key]) + '\n'
                        for key in keys if environment.get(key))
    return f'''{MARKER}
[Unit]
Description=CodexBar quota indicator and scheduled warm-ups
PartOf=graphical-session.target
After=graphical-session-pre.target
# Qt reads the initial X11 DPI when constructing QApplication. At GNOME login
# the graphical target can start us before gsd-xsettings publishes the UI scale.
# Ordering only: do not pull GNOME services into other desktop sessions.
After=org.gnome.SettingsDaemon.XSettings.service
StartLimitIntervalSec=60
StartLimitBurst=5

[Service]
Type=exec
ExecStart={quote(binary, command=True)} --background --service
WorkingDirectory=%h
Restart=on-failure
RestartSec=5
TimeoutStopSec=20
KillMode=control-group
UMask=0077
{variables}
[Install]
WantedBy=graphical-session.target
'''


def inspect(config, no_autostart):
    """Validate manager/ownership and preserve a previous disabled preference."""
    unit = config / 'systemd/user' / UNIT
    if unit.is_symlink() or (unit.exists() and MARKER not in unit.read_text()):
        raise ValueError(f'Refusing to replace a custom or masked unit: {unit}')
    manager = control('show-environment')
    env = dict(line.split('=', 1) for line in manager.stdout.splitlines() if '=' in line)
    graphical = control('is-active', '--quiet', 'graphical-session.target', check=False).returncode == 0
    if graphical and not (env.get('DISPLAY') or env.get('WAYLAND_DISPLAY')):
        raise ValueError('The graphical user manager has no display environment; install from the desktop session')
    startup = config / 'autostart/com.steipete.CodexBar.desktop'
    if unit.exists():
        enabled = control('is-enabled', '--quiet', UNIT, check=False).returncode == 0
    else:
        enabled = not (startup.exists() and 'Hidden=true' in startup.read_text())
    return unit, enabled and not no_autostart, graphical


def snapshot(binary):
    result = subprocess.run([str(binary), '--snapshot'], capture_output=True, text=True, timeout=8)
    if result.returncode:
        if 'CodexBar desktop is not running' in result.stderr:
            return None
        raise RuntimeError('Could not inspect the running CodexBar instance; installation stopped')
    value = json.loads(result.stdout)
    if not isinstance(value, dict) or not isinstance(value.get('pid'), int):
        raise ValueError('Invalid CodexBar instance response')
    return value


def process_exists(pid):
    try:
        # A shell may not yet have reaped a terminated child. A zombie no longer
        # owns the socket, lock, or display and is safe to replace.
        return '\nState:\tZ' not in Path(f'/proc/{pid}/status').read_text()
    except FileNotFoundError:
        return False


def stop_for_install(binary):
    """Drain ongoing work; never kill an unrelated process or retry a paid turn."""
    deadline = time.monotonic() + 120
    current = snapshot(binary)
    while current and any(current.get(key) for key in ('busy', 'costBusy', 'activityBusy')):
        if time.monotonic() >= deadline:
            raise RuntimeError('CodexBar is still checking/pinging; installation left it running. Try again when idle')
        time.sleep(1)
        current = snapshot(binary)
    if current:
        pid = current['pid']
        proc = Path(f'/proc/{pid}')
        name = (proc / 'exe').resolve().name.removesuffix(' (deleted)')
        if proc.stat().st_uid != os.getuid() or name != 'codexbar-linux':
            raise RuntimeError('The IPC endpoint is not owned by the expected CodexBar process')
    # Stop supervision first so a handover cannot race automatic recovery.
    if control('is-active', '--quiet', UNIT, check=False).returncode == 0:
        control('stop', UNIT)
    elif current:
        subprocess.run([str(binary), '--quit'], check=True, capture_output=True, timeout=8)
    if current:
        deadline = time.monotonic() + 25
        while process_exists(pid):
            if time.monotonic() >= deadline:
                raise RuntimeError('CodexBar did not stop cleanly; no replacement instance was started')
            time.sleep(0.1)


def activate(binary, enabled, graphical):
    control('daemon-reload')
    control('enable' if enabled else 'disable', UNIT)
    if not graphical:
        return False
    control('reset-failed', UNIT, check=False)
    control('start', UNIT)
    deadline = time.monotonic() + 20
    while time.monotonic() < deadline:
        current = snapshot(binary)
        pid = control('show', '--property=MainPID', '--value', UNIT).stdout.strip()
        if current and str(current['pid']) == pid:
            return True
        time.sleep(0.2)
    raise RuntimeError('codexbar.service started but its owned IPC endpoint did not become ready')
