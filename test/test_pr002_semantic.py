#!/usr/bin/env python3
"""Run the course semantic fixtures using their filename validity labels."""
import argparse
from pathlib import Path
import re
import subprocess
import sys


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("compiler", type=Path)
    args = parser.parse_args()
    compiler = args.compiler.resolve()
    fixtures = Path(__file__).resolve().parent / "samples_semantic"
    cases = sorted(fixtures.glob("*.cact"))
    if not compiler.is_file() or not cases:
        parser.error("compiler or semantic fixtures not found")
    failures = []
    for case in cases:
        match = re.match(r"\d+_(true|false)_", case.name)
        if not match:
            raise ValueError(f"Missing validity label: {case.name}")
        result = subprocess.run([str(compiler), str(case)], capture_output=True,
                                text=True, timeout=15)
        expected = 0 if match.group(1) == "true" else 1
        if result.returncode != expected:
            failures.append(case.name)
            print(f"FAIL {case.name}: exit {result.returncode}")
    print(f"semantic: {len(cases) - len(failures)}/{len(cases)} passed")
    return bool(failures)


if __name__ == "__main__":
    sys.exit(main())
