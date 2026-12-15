# SPDX-License-Identifier: GPL-3.0-or-later
"""Extract this app's three FTP files from a FruitBasket installer without running it."""
import argparse
import hashlib
import json
from pathlib import Path
import sys

SLUG = "plexvideo"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("installer", type=Path, help="Installer ELF from the GitHub release")
    parser.add_argument("--fruitbasket", type=Path, required=True, help="FruitBasket 0.2.9 SDK root")
    parser.add_argument("--output", type=Path, default=Path("FTP"), help="Parent of the data folder")
    args = parser.parse_args()
    tools = args.fruitbasket.resolve() / "sdk" / "tools"
    if not (tools / "repo.py").is_file():
        parser.error("Select the FruitBasket directory that contains sdk/tools/repo.py")
    sys.path.insert(0, str(tools))
    from repo import extract_installer

    parts = extract_installer(args.installer.read_bytes())
    if set(parts) != {"APP_ELF", "APP_JSON", "APP_ICON"}:
        parser.error("Expected an app installer with an icon")
    app = parts["APP_ELF"]
    info = json.loads(parts["APP_JSON"])
    if info.get("slug") != SLUG or info.get("kind", "app") != "app":
        parser.error(f"Expected the {SLUG} installer")
    if info.get("size") != len(app) or info.get("sha256") != hashlib.sha256(app).hexdigest():
        parser.error("The app does not match its manifest")
    if len(parts["APP_ICON"]) != 128 * 128:
        parser.error("Unexpected store icon size")
    dest = args.output / "data" / "fruitbasket" / "apps" / SLUG
    if dest.exists():
        parser.error(f"{dest} already exists. Choose a new folder with --output")
    dest.mkdir(parents=True)
    for key, name in (("APP_ELF", "app.elf"), ("APP_JSON", "app.json"), ("APP_ICON", "icon.bc7")):
        with (dest / name).open("xb") as out:
            out.write(parts[key])
    print(f"Extracted {SLUG} {info['version']} to {dest}")


if __name__ == "__main__":
    main()
