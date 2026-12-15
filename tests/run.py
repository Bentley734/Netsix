"""Run local mocks against the generated SDK contract, without a Plex login or console."""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--cc", default="clang")
parser.add_argument("--fruitbasket", type=Path, required=True)
args = parser.parse_args()

with tempfile.TemporaryDirectory(dir=ROOT / "build") as folder:
    build = Path(folder)
    shared = ROOT / "shared/tests"
    appearance = build / "appearance.exe"
    subprocess.run([args.cc, "-O2", "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-static",
                    "-I", shared, "-Ibuild", shared / "appearance.c", "-o", appearance], cwd=ROOT, check=True)
    subprocess.run([appearance], check=True, timeout=25)
    for name, sources, fixtures in [
        ("tv_output", [], 0),
        ("app_pacing", ["resume_store.c"], 1),
        ("resume_store", ["resume_store.c"], 1),
        ("plex_video", ["plex_video.c"], 3),
        ("plex_timeline", ["net/net.c", "plex_video.c", "plex_timeline.c"], 0),
    ]:
        exe = build / (name + ".exe")
        subprocess.run([args.cc, "-O2", "-std=gnu11", "-Wall", "-Wextra", "-pthread", "-static",
                        "-DPLEXVIDEO_UPSTREAM=1", "-Itests/mocks", "-Ishared", "-Ibuild",
                        "-I", args.fruitbasket.resolve() / "sdk/runtime", "-I.", "-Inet",
                        f"tests/{name}_test.c", *sources, "-o", exe], cwd=ROOT, check=True)
        subprocess.run([exe, *(build / f"{name}-{i}.tmp" for i in range(fixtures))],
                       cwd=build, timeout=40, check=True)

subprocess.run([sys.executable, ROOT / "tests/frame_test.py", "--cc", args.cc,
                "--fruitbasket", args.fruitbasket.resolve()], check=True)
