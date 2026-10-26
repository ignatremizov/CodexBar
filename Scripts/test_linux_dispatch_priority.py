#!/usr/bin/env python3
"""Test the app-local Linux priority fallback without providers or host settings."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "Sources/CDispatchPriority/DispatchPriority.c"
INCLUDE = ROOT / "Sources/CDispatchPriority/include"
FIXTURES = ROOT / "Scripts/fixtures"


@unittest.skipUnless(sys.platform == "linux", "Linux-only dispatch fallback")
class DispatchPriorityTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temporary = tempfile.TemporaryDirectory(prefix="codexbar-priority-")
        cls.addClassCleanup(cls.temporary.cleanup)
        cls.directory = Path(cls.temporary.name)
        cls.probe = cls.directory / "probe"
        cls.compiler = shutil.which("clang") or shutil.which("cc")
        if not cls.compiler:
            raise unittest.SkipTest("C compiler unavailable")
        common = [
            cls.compiler, "-std=c11", "-D_GNU_SOURCE", "-Wall", "-Wextra", "-Werror",
            "-pthread", "-I", str(INCLUDE), str(SOURCE),
        ]
        subprocess.run([
            *common, str(FIXTURES / "dispatch_priority_probe.c"),
            "-Wl,--wrap=syscall", "-Wl,--wrap=getpriority", "-Wl,--wrap=dladdr", "-ldl",
            "-o", str(cls.probe),
        ], check=True, capture_output=True, text=True)

    def test_permission_cache_and_passthrough(self):
        for case in (
            "denied", "eperm", "allowed", "other-error", "unrelated",
            "read-error", "negative-nice", "concurrent", "unknown-caller",
        ):
            with self.subTest(case=case):
                result = subprocess.run(
                    [str(self.probe), case], capture_output=True, text=True, timeout=10, check=True,
                )
                self.assertEqual(result.stdout.strip(), "priority fallback OK")

    def test_fresh_process_rechecks_permissions(self):
        for _ in range(2):
            # Each process must make exactly one real refused request, not inherit
            # a stale decision from a persistent machine/account cache.
            subprocess.run([str(self.probe), "denied"], timeout=10, check=True, capture_output=True)

    def test_real_swift_dispatch_and_syscalls(self):
        swiftc, strace = shutil.which("swiftc"), shutil.which("strace")
        if not swiftc or not strace:
            self.skipTest("Swift compiler and strace required for runtime proof")
        obj = self.directory / "priority.o"
        subprocess.run([
            self.compiler, "-std=c11", "-D_GNU_SOURCE", "-pthread", "-I", str(INCLUDE),
            "-c", str(SOURCE), "-o", str(obj),
        ], check=True, capture_output=True, text=True)
        executable = self.directory / "dispatch-smoke"
        subprocess.run([
            swiftc, "-parse-as-library", str(FIXTURES / "dispatch_priority_smoke.swift"), str(obj),
            "-Xlinker", "--export-dynamic-symbol=setpriority", "-o", str(executable),
        ], check=True, capture_output=True, text=True, timeout=120)
        environment = {
            **os.environ, "HOME": str(self.directory), "XDG_CONFIG_HOME": str(self.directory),
            "XDG_CACHE_HOME": str(self.directory),
        }
        for _ in range(2):
            result = subprocess.run([
                strace, "-f", "-e", "trace=setpriority", str(executable),
            ], env=environment, check=True, capture_output=True, text=True, timeout=30)
            self.assertIn("dispatch work completed", result.stdout)
            self.assertNotIn("Failed to set thread priority", result.stderr)
            refusals = [
                line for line in result.stderr.splitlines()
                if "setpriority(" in line and ("EACCES" in line or "EPERM" in line)
            ]
            # A privileged host may grant every request; an ordinary user gets
            # one refusal, then no further denied worker boosts.
            self.assertLessEqual(len(refusals), 1, result.stderr)


if __name__ == "__main__":
    unittest.main()
