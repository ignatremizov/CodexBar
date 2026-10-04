#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
python3 - "$ROOT/Scripts/package_app.sh" <<'PY'
from pathlib import Path
import subprocess
import sys

source = Path(sys.argv[1]).read_text()
block = source.split('CONF=${1:-release}\n', 1)[1].split('ALLOW_LLDB=', 1)[0]
assert 'swift build -c "$CONF" --arch "${ARCH_LIST[0]}" "${BUILD_JOB_ARGS[@]}"' in source
assert 'swift build -c "$CONF" --arch "$ARCH" "${BUILD_JOB_ARGS[@]}"' in source
assert 'xcodebuild \\\n    "${XCODE_JOB_ARGS[@]}"' in source
probe = block + '''
printf 'swift:%d' "${#BUILD_JOB_ARGS[@]}"
printf '|%s' "${BUILD_JOB_ARGS[@]}"
printf '\\nxcode:%d' "${#XCODE_JOB_ARGS[@]}"
printf '|%s' "${XCODE_JOB_ARGS[@]}"
'''
for value in ("", "2", "7", "0", "-1", "2.5", "two", "2; exit 0"):
    env = {"PATH": "/usr/bin:/bin", "CODEXBAR_BUILD_JOBS": value}
    result = subprocess.run(["/bin/bash", "-c", probe], env=env, capture_output=True, text=True)
    if value in ("2", "7"):
        assert result.returncode == 0, result.stderr
        assert result.stdout == f"swift:2|--jobs|{value}\nxcode:2|-jobs|{value}"
    elif value == "":
        assert result.returncode == 0, result.stderr
        assert result.stdout == "swift:0|\nxcode:0|"
    else:
        assert result.returncode != 0, value
        assert "positive integer" in result.stderr, result.stderr
print("Package job-limit tests passed (SwiftPM and widget Xcode build).")
PY
