"""Check the native 256px encoder against the FruitBasket SDK's BC7 decoder."""
import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--cc", default="clang")
parser.add_argument("--fruitbasket", type=Path, required=True)
args = parser.parse_args()
sys.path.insert(0, str(args.fruitbasket.resolve() / "sdk/layout"))
from phonekit.picture import decode_bc7_mode6

SIDE = 256
BLOCKS = SIDE // 4
block_y, block_x = np.indices((BLOCKS, BLOCKS))
# Unique colors at every block position exercise both the 16 tiles and
# the coordinate ordering of blocks within each tile.
block_colors = np.stack((block_x * 4 + 1, block_y * 4 + 1,
                         ((block_x + block_y) % BLOCKS) * 4 + 1,
                         np.full_like(block_x, 255)), axis=-1).astype(np.uint8)
pixels = block_colors.repeat(4, axis=0).repeat(4, axis=1)
# A two-color block also exercises the endpoint and index path.
pixels[-4:-2, -4:, :3] = (5, 5, 5)
pixels[-2:, -4:, :3] = (201, 201, 201)

with tempfile.TemporaryDirectory() as temp:
    folder = Path(temp)
    driver = folder / "check.c"
    driver.write_text(r'''
#include "frame.h"
#include <stdio.h>
int main(int argc, char **argv) {
    if (argc != 3) return 1;
    uint8_t rgba[VIDEO_RGBA_BYTES], bc7[VIDEO_BC7_BYTES];
    FILE *input = fopen(argv[1], "rb");
    if (!input) return 1;
    size_t bytes = fread(rgba, 1, sizeof rgba, input);
    fclose(input);
    if (bytes != sizeof rgba) return 1;
    encode_video_frame(rgba, bc7);
    FILE *output = fopen(argv[2], "wb");
    if (!output) return 1;
    bytes = fwrite(bc7, 1, sizeof bc7, output);
    return fclose(output) || bytes != sizeof bc7;
}
''', encoding="ascii")
    exe = folder / ("frame_test.exe" if os.name == "nt" else "frame_test")
    raw, bc7 = folder / "image.rgba", folder / "image.bc7"
    raw.write_bytes(pixels.tobytes())
    subprocess.run([args.cc, "-O2", "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-I", str(ROOT), str(driver), str(ROOT / "frame.c"), "-lm",
                    "-o", str(exe)], check=True)
    subprocess.run([str(exe), str(raw), str(bc7)], check=True)
    compressed = bc7.read_bytes()
    assert len(compressed) == 65536
    reconstructed = decode_bc7_mode6(compressed, BLOCKS, BLOCKS)
    assert np.array_equal(reconstructed, pixels)
    print("Verified 256px BC7 output, all 16 tiles, block order, and opaque alpha")
