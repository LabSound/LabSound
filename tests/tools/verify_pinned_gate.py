#!/usr/bin/env python3
"""Verify pinned-commit upgrade gate metadata.

The production baseline is intentionally pinned:
  - libnyquist and miniaudio dependency commits in cmake/*.cmake are full
    40-character git hashes (reproducible fetch, deliberate upgrades);
  - the golden corpus manifest records a valid LabSound baseline commit that
    exists in the checked-out git history (and is normally an ancestor of
    HEAD) plus complete tolerance policy and scenario artifacts.

Upgrade criteria and review steps live in docs/CI_AND_RELEASE_CHECKS.md.
Run from anywhere: python3 tests/tools/verify_pinned_gate.py
"""
from __future__ import annotations

import json
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
HEX40 = re.compile(r"^[0-9a-f]{40}$")


def fail(message: str) -> None:
    print(f"FAIL: {message}", file=sys.stderr)


def run_git(*args: str) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        ["git", "-C", str(ROOT), *args],
        check=False,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )


def read_cmake_pin(relative: str, variable: str) -> str | None:
    path = ROOT / relative
    if not path.is_file():
        fail(f"missing pin file: {relative}")
        return None
    text = path.read_text(encoding="utf-8")
    match = re.search(
        rf"set\({re.escape(variable)}\s+\"([^\"]+)\"", text, re.MULTILINE
    )
    if not match:
        fail(f"{relative}: missing pinned variable {variable}")
        return None
    value = match.group(1)
    if not HEX40.match(value):
        fail(f"{relative}: {variable} must be a full 40-char lowercase git hash, got {value!r}")
        return None
    return value


def main() -> int:
    failures = 0

    dep_pins = [
        ("cmake/libnyquist.cmake", "LABSOUND_LIBNYQUIST_GIT_TAG"),
        ("cmake/miniaudio.cmake", "LABSOUND_MINIAUDIO_GIT_TAG"),
    ]
    pins: dict[str, str] = {}
    for relative, variable in dep_pins:
        value = read_cmake_pin(relative, variable)
        if value:
            pins[variable] = value
            print(f"pinned {variable} = {value}")
            if variable == "LABSOUND_LIBNYQUIST_GIT_TAG":
                patch = ROOT / "cmake/patch_libnyquist.cmake"
                if not patch.is_file():
                    fail("missing cmake/patch_libnyquist.cmake for pinned libnyquist")
                    failures += 1
            if variable == "LABSOUND_MINIAUDIO_GIT_TAG":
                # miniaudio's full source is compiled by the backend; the
                # FetchContent pin must not silently follow 'master'.
                text = (ROOT / relative).read_text(encoding="utf-8")
                if re.search(r"GIT_TAG\s+master\b", text):
                    fail("cmake/miniaudio.cmake still follows master instead of the pinned hash")
                    failures += 1
        else:
            failures += 1

    # Golden corpus baseline pin and tolerance/scenario completeness.
    manifest_path = ROOT / "tests/golden/v1/manifest.json"
    if not manifest_path.is_file():
        fail("missing tests/golden/v1/manifest.json")
        failures += 1
        manifest = None
    else:
        try:
            manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
        except Exception as exc:  # noqa: BLE001 - diagnostic
            fail(f"invalid golden manifest JSON: {exc}")
            manifest = None
            failures += 1

    if isinstance(manifest, dict):
        commit = manifest.get("labsound_commit", "")
        if not isinstance(commit, str) or not HEX40.match(commit):
            fail(f"golden manifest labsound_commit is not a 40-char git hash: {commit!r}")
            failures += 1
        else:
            print(f"pinned golden baseline commit = {commit}")
            exists = run_git("cat-file", "-e", f"{commit}^{{commit}}")
            if exists.returncode != 0:
                fail(f"golden baseline commit {commit} is not present in git history")
                failures += 1
            else:
                ancestor = run_git("merge-base", "--is-ancestor", commit, "HEAD")
                if ancestor.returncode != 0:
                    fail(
                        f"golden baseline commit {commit} is not an ancestor of HEAD; "
                        "refresh/upgrade the golden baseline deliberately"
                    )
                    failures += 1
                else:
                    print("golden baseline commit is an ancestor of HEAD")

        if manifest.get("corpus_version") != 1:
            fail(f"unexpected golden corpus_version: {manifest.get('corpus_version')!r}")
            failures += 1
        if manifest.get("sample_rate") != 48000:
            fail(f"unexpected golden sample_rate: {manifest.get('sample_rate')!r}")
            failures += 1
        policy = manifest.get("tolerance_policy")
        required_policy = [
            "audio_max_abs_error",
            "audio_rms_error",
            "spectral_cosine_min",
            "amplitude_abs_tolerance",
            "amplitude_rel_tolerance",
            "dominant_hz_abs_tolerance",
            "centroid_abs_tolerance",
            "centroid_rel_tolerance",
            "spectral_flatness_abs_tolerance",
            "band_energy_abs_tolerance",
        ]
        if not isinstance(policy, dict):
            fail("golden manifest missing tolerance_policy")
            failures += 1
        else:
            for key in required_policy:
                value = policy.get(key)
                if not isinstance(value, (int, float)) or value <= 0:
                    fail(f"golden tolerance_policy.{key} must be positive, got {value!r}")
                    failures += 1
        scenarios = manifest.get("scenarios")
        if not isinstance(scenarios, list) or len(scenarios) < 17:
            fail("golden manifest must list at least the 17 stable node scenarios")
            failures += 1
        else:
            golden_dir = manifest_path.parent
            for scenario in scenarios:
                wav = scenario.get("wav") if isinstance(scenario, dict) else None
                if not wav or not (golden_dir / wav).is_file():
                    fail(f"golden scenario WAV missing: {wav!r}")
                    failures += 1
            metrics_path = golden_dir / "metrics.json"
            if not metrics_path.is_file():
                fail("golden metrics.json missing")
                failures += 1

    # Support matrix guardrail: published matrix must remain present and list
    # every stable v1 node plus an explicit not-claimed boundary.
    matrix_path = ROOT / "docs/SUPPORT_MATRIX.md"
    stable_nodes = [
        "AudioDestination",
        "Gain",
        "BiquadFilter",
        "Delay",
        "DynamicsCompressor",
        "Oscillator",
        "Noise",
        "SampledAudio",
        "StereoPanner",
        "Panner",
        "Convolver",
        "ADSR",
        "PolyBLEP",
        "SuperSaw",
        "SFXR",
        "PWM",
        "PeakComp",
    ]
    if not matrix_path.is_file():
        fail("missing docs/SUPPORT_MATRIX.md")
        failures += 1
    else:
        matrix_text = matrix_path.read_text(encoding="utf-8")
        for node in stable_nodes:
            if f"`{node}`" not in matrix_text:
                fail(f"docs/SUPPORT_MATRIX.md missing stable node {node}")
                failures += 1
        for required in ("Not claimed", "Upgrade gate criteria"):
            if required.lower() not in matrix_text.lower():
                fail(f"docs/SUPPORT_MATRIX.md missing required section: {required}")
                failures += 1

    # CI configuration guardrails for the required production matrix.
    workflow_expectations = [
        (".github/workflows/cmake-macos.yml", r"build_type:\s*\[\s*Debug,\s*Release\s*\]"),
        (".github/workflows/cmake-ubuntu.yml", r"build_type:\s*\[\s*Debug,\s*Release\s*\]"),
        (".github/workflows/pinned-upgrade-gate.yml", r"verify_pinned_gate\.py"),
    ]
    for relative, pattern in workflow_expectations:
        path = ROOT / relative
        if not path.is_file():
            fail(f"missing required workflow: {relative}")
            failures += 1
        elif not re.search(pattern, path.read_text(encoding="utf-8")):
            fail(f"workflow {relative} is missing expected matrix/gate pattern")
            failures += 1

    if failures:
        print(f"pinned upgrade gate: {failures} failure(s)", file=sys.stderr)
        return 1
    print("pinned upgrade gate: OK")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
