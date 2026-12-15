"""Pack existing PC phone assets into FruitBasket BC7 resources."""
from pathlib import Path
from PIL import Image

ASSETS = Path(__file__).resolve().parent / "assets"
STYLES = ("iphone", "iphone-dark", "liquid-glass", "liquid-glass-dark",
          "golden-hour", "vice-pink", "golden-hour-dark", "vice-pink-dark")


def icon(app, style=5):
    """Vice Pink is the static SDK and store fallback."""
    raw = (ASSETS / "icons" / app / (STYLES[style] + ".rgba")).read_bytes()
    if len(raw) != 256 * 256 * 4:
        raise ValueError("Invalid PC icon size")
    return Image.frombytes("RGBA", (256, 256), raw)


def intro(app, style=7):
    with Image.open(ASSETS / "intro" / app / (STYLES[style] + ".png")) as image:
        if image.size != (864, 1536):
            raise ValueError("Expected a PC portrait splash")
        return image.convert("RGBA").resize((256, 256), Image.Resampling.LANCZOS)


def prepare(app, output_dir):
    from phonekit import picture
    output_dir = Path(output_dir).resolve()
    output_dir.mkdir(parents=True, exist_ok=True)
    tile = output_dir / "launcher.png"
    icon(app).save(tile)
    with (output_dir / "media_art.h").open("w", encoding="ascii") as out:
        print("#pragma once\n#include <stdint.h>", file=out)
        for symbol, source, side in (("icons", icon, 256), ("intros", intro, 256), ("badges", icon, 128)):
            print(f"static const uint8_t media_{symbol}[{len(STYLES)}][{side * side}] = {{", file=out)
            for i in range(len(STYLES)):
                data = picture.bc7(picture.load_rgba(source(app, i), side, side, 0.5 if source is icon else 0.0))
                if len(data) != side * side:
                    raise ValueError("Unexpected texture dimensions")
                print("{", ",\n".join(",".join(map(str, data[j:j+64])) for j in range(0, len(data), 64)), "},", file=out)
            print("};", file=out)
    return str(tile)
