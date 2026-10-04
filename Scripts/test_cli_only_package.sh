#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
TEMP_DIR="$(mktemp -d "${TMPDIR:-/tmp}/codexbar-cli-only.XXXXXX")"
trap 'rm -rf "$TEMP_DIR"' EXIT
cd "$ROOT"

CODEXBAR_CLI_ONLY=0 swift package dump-package > "$TEMP_DIR/default.json"
CODEXBAR_CLI_ONLY=1 swift package dump-package > "$TEMP_DIR/cli.json"

python3 - "$TEMP_DIR" <<'PY'
import json
from pathlib import Path
import sys

root = Path(sys.argv[1])
normal = json.loads((root / "default.json").read_text())
headless = json.loads((root / "cli.json").read_text())

def names(package, key):
    return {item["name"] for item in package[key]}

portable_products = {"CodexBarCore", "CodexBarCLI", "AdaptiveReplayCLI"}
portable_tests = {
    "CodexBarLinuxTests", "CodexBarPluginTests",
    "AdaptiveReplayCLITests", "AdaptiveReplayKitTests",
}
assert names(headless, "products") == portable_products
assert portable_tests <= names(headless, "targets")
assert names(headless, "targets") <= names(normal, "targets")
assert normal["dependencies"] == headless["dependencies"]
assert normal["platforms"] == headless["platforms"]
for target in headless["targets"]:
    assert target in normal["targets"], target["name"]

if sys.platform == "darwin":
    app_products = {"CodexBar", "CodexBarWidget", "CodexBarClaudeWatchdog", "CodexBarClaudeWebProbe"}
    assert names(normal, "products") == portable_products | app_products
    assert names(normal, "targets") - names(headless, "targets") == app_products | {"CodexBarTests"}
else:
    assert headless == normal

print("CLI-only package tests passed; default products and shared target definitions are preserved.")
PY
