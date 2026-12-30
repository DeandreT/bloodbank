import io
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from contextlib import redirect_stdout
from unittest.mock import patch

import check
from timing import Report, observations


def choice(name, stop="Complete", engine="native"):
    return {"name": name, "cases": 1, "observation": {"engine": engine, "ran": 1, "stop": stop}}


class TimingTests(unittest.TestCase):
    def test_only_unique_observations_receive_samples(self):
        receipt = {
            "choices": [dict(choice("a"), id="one"), dict(choice("a"), id="two"),
                        choice("b"), choice("c", "Skipped"), dict(choice("d"), cached=True),
                        {"name": "e"}, dict(choice("f"), cases=2), dict(choice(""), path="src/test.blood"),
                        {"name": None}],
            "slowest": [{"name": name, "elapsed_ms": 1} for name in ["a", "a", "b", "b", "d", "e", ""]],
        }
        self.assertEqual(list(observations(receipt, "native")), [
            (None, "Pass", "[one] a"), (None, "Pass", "[two] a"), (None, "Pass", "b"),
            (None, "Skipped", "c"), (None, "Cached Pass", "d"), (None, "Unrun", "e"),
            (None, "Incomplete", "f"), (None, "Pass", "[src/test.blood] unnamed test"),
            (None, "Unrun", "[choice 9] unnamed test"),
        ])

    def test_vm_receipts_prioritize_failure_and_preserve_stack_and_history(self):
        passed = choice("sweep", engine="vm")
        passed["cases"] = passed["observation"]["ran"] = 8
        noisy = choice("noisy", engine="vm")
        noisy["observation"]["stdout"] = ("x" * 1000 + "\n") * 70
        failed = choice("broken", "Failed", "vm")
        failed["observation"].update(
            detail="assertion failed", seed=0, rerun="blood test -k broken",
            frames=[{"symbol": f"call_{i}", "locals": [{"name": "index", "value": str(i)}]}
                    for i in range(50)],
            history=[{"step": i, "kind": "enter", "symbol": f"call_{i}"} for i in range(50)],
        )
        reports = [
            {"choices": [passed], "slowest": [{"name": "sweep", "elapsed_ms": 12}]},
            {"choices": [noisy, failed], "slowest": [{"name": "broken", "elapsed_ms": 4},
                                                     {"name": "noisy", "elapsed_ms": 1}]},
        ]
        tests = []

        def execute(command, *, stdout, **kwargs):
            if stdout is None:
                return subprocess.CompletedProcess(command, 0)
            code = len(tests)
            tests.append(command)
            receipt = reports[code]
            receipt.update(picked=1 + code, executed=1 + code, passed=1, failed=code,
                           skipped=0, refused=0, cached=0, ok=not code, exit_code=code, requested_engine="vm")
            stdout.write(json.dumps(receipt).encode())
            return subprocess.CompletedProcess(command, code)

        log = io.StringIO()
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            summary = root / "summary"
            with (patch.dict(os.environ, GITHUB_STEP_SUMMARY=str(summary)), redirect_stdout(log),
                  patch("timing.subprocess.run", execute), self.assertRaisesRegex(SystemExit, "Failed: second"),
                  Report() as report):
                for package in ("first", "second"):
                    with report.package(package) as run:
                        check.verify(root, root, [("vm", ["tasks_tests.blood"])], run)
            text = summary.read_text()
        self.assertEqual(tests, [["blood", "test", "--frozen", "--read-only-store", "--engine", "vm",
                                  "tasks_tests.blood", "--json", "--slowest", "10000"]] * 2)
        self.assertIn("12  Pass vm first sweep", text)
        self.assertIn("4  Failed vm second broken", text)
        self.assertIn("timed=3/3", text)
        output = log.getvalue()
        self.assertLess(output.index("assertion failed"), output.index("noisy stdout"))
        self.assertIn("seed: 0", output)
        self.assertIn("rerun: blood test -k broken", output)
        self.assertIn("call_49\n  |     index = 49", output)
        self.assertIn("49 enter call_49", output)
        self.assertIn("Additional test diagnostics omitted.", output)

    def test_failure_keeps_diagnostics_timings_and_later_packages(self):
        name = "π | `</details>`\n::error::injected\r##[warning]x"
        failed = choice(name, "Failed")
        failed["observation"]["detail"] = "assertion failed"
        receipt = {
            "picked": 2, "executed": 2, "passed": 1, "failed": 1, "skipped": 0, "refused": 0,
            "cached": 0, "choices": [choice("fast"), failed],
            "slowest": [{"name": name, "elapsed_ms": 43}, {"name": "fast", "elapsed_ms": 0}],
        }
        commands = []

        def execute(command, *, stdout, **kwargs):
            commands.append(command)
            if stdout is not None:
                stdout.write(json.dumps(receipt).encode())
                return subprocess.CompletedProcess(command, 1)
            return subprocess.CompletedProcess(command, 0)

        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            summary = root / "summary"
            log = io.StringIO()
            with (patch.dict(os.environ, GITHUB_STEP_SUMMARY=str(summary)),
                  patch("timing.subprocess.run", execute), patch("timing.monotonic", side_effect=range(30)),
                  redirect_stdout(log), self.assertRaisesRegex(SystemExit, "Failed: first"), Report() as report):
                with report.package("first") as run:
                    check.verify(root, root, [("native", ["file.blood"]), ("vm", [])], run, lock=True)
                with report.package("later") as run:
                    run("run", ["demo"])
            text = summary.read_text()
        self.assertEqual([cmd[1] for cmd in commands[:-1]], ["pkg", "check", "check", "lint", "test"])
        self.assertEqual(commands[-2], ["blood", "test", "--frozen", "--read-only-store",
                                        "--engine", "native", "file.blood", "--json", "--slowest", "10000"])
        self.assertIn("assertion failed", log.getvalue())
        self.assertNotIn("assertion failed", text)
        self.assertIn("43  Failed native first π", text)
        self.assertIn("0  Pass native first fast", text)
        self.assertIn("native=1.000s exit=1", text)
        self.assertIn("Pass later", text)
        self.assertTrue(all(not line or line.startswith("    ") for line in text.splitlines()[1:]))
        self.assertNotIn("\n::error::injected", log.getvalue())
        self.assertNotIn("##[warning]", log.getvalue())

    def test_signal_without_receipt_and_interrupt(self):
        log = io.StringIO()
        with (patch.dict(os.environ, GITHUB_STEP_SUMMARY=""), redirect_stdout(log),
              patch("timing.subprocess.run", side_effect=[subprocess.CompletedProcess(["blood"], -15),
                                                         KeyboardInterrupt()]),
              self.assertRaises(KeyboardInterrupt), Report() as report):
            with report.package("first") as run:
                run("vm", ["blood"], engine="vm")
            with report.package("second") as run:
                run("lint", ["blood"])
        self.assertIn("exit=-15", log.getvalue())
        self.assertIn("Interrupted second", log.getvalue())
        self.assertIn("timed=0/0", log.getvalue())

    def test_unavailable_telemetry_does_not_change_success(self):
        log = io.StringIO()
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            with (patch.dict(os.environ, GITHUB_STEP_SUMMARY=directory), redirect_stdout(log),
                  patch("timing.subprocess.run", return_value=subprocess.CompletedProcess([], 0)) as run,
                  Report() as report, report.package("example") as command):
                check.verify(root, root, [("native", []), ("vm", [])], command, "demo.main")
            self.assertEqual(run.call_count, 7)
        self.assertIn("Pass example", log.getvalue())
        self.assertIn("build=", log.getvalue())
        self.assertIn("run=", log.getvalue())
        self.assertIn("(no receipt)", log.getvalue())
        self.assertIn("Could not append timing summary", log.getvalue())


if __name__ == "__main__":
    unittest.main()
