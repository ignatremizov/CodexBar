#!/usr/bin/env python3
"""Build this checkout, then install/restart the managed Linux app after success."""
import argparse
import fcntl
import os
from pathlib import Path
import shutil
import subprocess
import sys

REPO = Path(__file__).resolve().parents[2]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--jobs', type=int, default=4)
    args = parser.parse_args()
    if not 1 <= args.jobs <= 64:
        parser.error('--jobs must be between 1 and 64')
    swift = shutil.which('swift') or str(Path.home() / '.local/share/swiftly/bin/swift')
    if not os.access(swift, os.X_OK):
        parser.error('Swift is required; select the installed toolchain first')
    build = REPO / '.local/linux-build'
    build.mkdir(parents=True, exist_ok=True)
    with (REPO / '.local/install-linux.lock').open('w') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        # Failure leaves the installed desktop and its service untouched.
        subprocess.run([swift, 'build', '--product', 'CodexBarCLI', '--jobs', str(args.jobs)], cwd=REPO, check=True)
        subprocess.run(['qmake6', str(REPO / 'Integrations/Linux/codexbar-linux.pro')], cwd=build, check=True)
        subprocess.run(['make', '-j' + str(args.jobs)], cwd=build, check=True)
        subprocess.run([sys.executable, str(REPO / 'Integrations/Linux/install.py'), '--user-service',
                        '--binary', str(build / 'codexbar-linux'), '--cli', str(REPO / '.build/debug/CodexBarCLI')],
                       cwd=REPO, check=True)


if __name__ == '__main__':
    main()
