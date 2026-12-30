"""Observe the existing commands. Only process exits determine command success."""

from collections import Counter
from contextlib import contextmanager, nullcontext
import json
import os
import subprocess
import tempfile
from time import monotonic


def label(value, limit=180):
    # One printable line, including inside Actions commands and indented Markdown.
    text = "".join(c if c.isprintable() else ascii(c)[1:-1] for c in str(value))
    text = text.replace("##[", "# #[")
    return text if len(text) <= limit else text[:limit] + "…"


def observations(receipt, engine):
    # slowest carries names, not choice IDs. Never guess between duplicate names.
    choices = receipt["choices"]
    names = Counter(c.get("name") for c in choices)
    samples = {}
    for row in receipt.get("slowest", []):
        name, ms = row["name"], row["elapsed_ms"]
        if type(ms) is not int or not 0 <= ms < 2**64:
            raise ValueError("invalid elapsed_ms")
        samples[name] = ms if name not in samples else None
    for index, choice in enumerate(choices, 1):
        name = choice.get("name")
        known = isinstance(name, str) and name.strip()
        unique = known and names[name] == 1
        if not unique:
            identity = choice.get("id") or choice.get("path") or f"choice {index}"
            name = f"[{label(identity, 80)}] {name if known else 'unnamed test'}"
        obs = choice.get("observation") or {}
        status = obs.get("stop", "Unrun")
        if choice.get("refusal"):
            status = "Refused"
        elif status == "Complete":
            complete = obs.get("ran") and obs["ran"] == choice.get("cases")
            status = "Pass" if complete and obs.get("engine") == engine else "Incomplete"
        ms = None
        if choice.get("cached"):
            status = "Cached " + status
        elif obs and unique:
            ms = samples.get(name)
        yield ms, status, name


def diagnostics(receipt, rows, diagnostic):
    # Show failures before verbose traces, and traces before captured output.
    entries = sorted(zip(rows, receipt["choices"]),
                     key=lambda pair: pair[0][1] not in ("Failed", "Crash", "Timeout"))
    for (_, status, name), choice in entries:
        obs = choice.get("observation") or {}
        if status not in ("Pass", "Cached Pass") or obs.get("detail"):
            diagnostic(f"Test: {status} {label(name)}")
            if choice.get("refusal"):
                diagnostic(choice["refusal"])
            for key in ("ran", "seed", "detail", "original", "confirmations", "probes",
                        "probe_limit", "reduced", "rerun"):
                if obs.get(key) or (key == "seed" and obs.get(key) == 0):
                    diagnostic(f"{key}: {obs[key]}")
    for notice in receipt.get("refusals", []) + receipt.get("exclusions", []):
        diagnostic(f"{notice['name']}: {notice['why']}")
    for (_, _, name), choice in entries:
        obs = choice.get("observation") or {}
        if obs.get("frames") or obs.get("history"):
            diagnostic(f"Trace: {label(name)}")
        for frame in obs.get("frames", []):
            diagnostic(f"  {frame['symbol']}")
            for local in frame.get("locals", []):
                value = local.get("value")
                diagnostic(f"    {local['name']}" + (f" = {value}" if value else ""))
        for step in obs.get("history", []):
            diagnostic(f"  {step['step']} {step['kind']} {step['symbol']}")
    for note in receipt.get("expect_notes", []):
        diagnostic(note)
    for (_, _, name), choice in entries:
        obs = choice.get("observation") or {}
        for stream in ("stdout", "stderr"):
            if obs.get(stream):
                diagnostic(f"{label(name)} {stream}: {obs[stream]}")


def read_tests(output, engine):
    # Keep receipt internals out of the log. Compiler warnings still go to stderr.
    remaining = 64 * 1024

    def diagnostic(text):
        nonlocal remaining
        for line in str(text).splitlines():
            if remaining <= 0:
                break
            message = label(line, 2048)
            print("  |", message)
            remaining -= len(message.encode()) + 5
            if remaining <= 0:
                print("Additional test diagnostics omitted.")

    output.seek(0)
    raw = output.read(16 * 1024 * 1024 + 1)
    try:
        receipt = json.loads(raw)
        if isinstance(receipt, dict) and "choices" not in receipt:
            diagnostic(receipt.get("message") or receipt.get("error") or "No test receipt.")
            return None
        rows = list(observations(receipt, engine))
        diagnostics(receipt, rows, diagnostic)
        counts = ("picked", "executed", "passed", "failed", "skipped", "refused", "cached")
        print(" ".join(f"{k}={int(receipt[k])}" for k in counts))
        return rows
    except (ValueError, TypeError, KeyError, AttributeError, RecursionError, OverflowError):
        print("Test timings unavailable: missing, malformed or oversized receipt.")
        if not raw.lstrip().startswith((b"{", b"[")):
            diagnostic(raw[:4096].decode(errors="replace"))
        return None


class Report:
    def __init__(self):
        self.packages = []
        self.failures = []
        self.engines = Counter()
        self.engine_tests = Counter()
        self.tests = []

    def __enter__(self):
        self.start = monotonic()
        return self

    @contextmanager
    def package(self, path):
        self.path = label(path)
        self.phases = []
        print("::group::" + self.path.replace("%", "%25"), flush=True)
        start = monotonic()
        status = "Interrupted"
        try:
            yield self.run
            status = "Pass"
        except (OSError, ValueError, subprocess.CalledProcessError) as error:
            status = "Failed"
            self.failures.append(self.path)
            message = label(f"{self.path}: {error}", 2048).replace("%", "%25")
            print(f"::error::{message}", flush=True)
        finally:
            line = f"{status} {self.path} {monotonic() - start:.3f}s  " + "  ".join(self.phases)
            self.packages.append(line)
            print(line, "\n::endgroup::", sep="", flush=True)

    def run(self, phase, command, *, engine=None, **options):
        with tempfile.TemporaryFile() if engine else nullcontext() as output:
            start = monotonic()
            status = " unfinished"
            try:
                result = subprocess.run(command, stdout=output, **options)
                status = "" if not result.returncode else f" exit={result.returncode}"
            finally:
                seconds = monotonic() - start
                self.phases.append(f"{phase}={seconds:.3f}s{status}")
                if engine:
                    self.engines[engine] += seconds
            if engine:
                rows = read_tests(output, engine)
                if rows is None:
                    self.phases[-1] += " (no receipt)"
                else:
                    self.engine_tests[engine] += len(rows)
                    for ms, verdict, name in rows:
                        self.tests.append((ms, f"{label(verdict)} {engine} {self.path} {label(name)}"))
            result.check_returncode()

    def __exit__(self, kind, error, traceback):
        status = "Interrupted" if kind else "Failed" if self.failures else "Pass"
        totals = "  ".join(f"{k}={v:.3f}s ({self.engine_tests[k]} reported)"
                           for k, v in self.engines.items())
        tests = sorted(self.tests, key=lambda t: -1 if t[0] is None else t[0], reverse=True)
        timed = sum(ms is not None for ms, _ in tests)
        lines = [f"{status} {monotonic() - self.start:.3f}s  {totals}  timed={timed}/{len(tests)}"]
        lines.append("Slowest tests (Blood wall ms; — = unavailable)")
        rows = [f"{ms if ms is not None else '—':>6}  {text}" for ms, text in tests]
        lines.extend(rows[:min(10, timed)])
        print("\n".join(lines), flush=True)
        if summary := os.environ.get("GITHUB_STEP_SUMMARY"):
            lines.extend(["", "Packages and examples (wall time; engine totals include compilation)",
                          *self.packages, "", "Tests by duration", *rows])
            try:
                with open(summary, "a", encoding="utf-8") as stream:
                    stream.write("## Blood CI timings\n\n")
                    remaining = 950_000
                    for line in lines:
                        remaining -= len(line.encode()) + 5
                        if remaining < 0:
                            stream.write("    Additional rows omitted.\n")
                            break
                        stream.write(f"    {line}\n")
            except OSError:
                print("Could not append timing summary.")
        if not kind and self.failures:
            raise SystemExit("Failed: " + ", ".join(self.failures))
