#!/usr/bin/env python3
"""Check the real product's renderer-free help and capture capabilities.

Usage: python3 tests/app_help_contract.py PATH_TO_MDOJOXR
"""

import pathlib
import subprocess
import sys


def main() -> None:
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    binary = str(pathlib.Path(sys.argv[1]).resolve(strict=True))
    # Supplying percent directives as argv[0] also checks that the executable
    # name is printed as data, rather than interpreted as a printf format.
    name = "mdojoxr-%s-%n"
    for flag in ("--help", "-h"):
        result = subprocess.run(
            [name, flag], executable=binary, capture_output=True, text=True,
            timeout=10, check=True,
        )
        lines = result.stdout.splitlines()
        # The product may announce rehoming to its shader directory first.
        assert f"Usage: {name} [options]" in lines, result.stdout
        assert "test protocol: mdojoxr.renderTest.v1" in lines
        assert "inspection view preset: birdseye-v1" in lines
        for text in (
            "desktop-timed-capture-v1", "desktop-inspection-view-v1",
            "--test-window=quiet|visible|playable", "--max-frames=N",
            "--screenshot=N", "--screenshot-path=PATH",
            "--test-duration-seconds=N", "--test-capture-after-seconds=N",
            "--test-view=front|oblique-left|oblique-right|near|birdseye",
            "--room=NAME|URI|PATH", "--preflight-assets",
        ):
            assert text in result.stdout, text
        assert not result.stderr, result.stderr
    print("product help contract passed")


if __name__ == "__main__":
    main()
