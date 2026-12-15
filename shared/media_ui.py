"""Shared typography, theme colors and app header for the PS5 media apps."""
import copy

from PIL import Image
from phonekit import picture, ui
import media_art
from phonekit.game import find, set_bool, set_text, text


WIDTH = 762
INK = "COLOR_PURE_WHITE"
MUTED = "COLOR_TEXT_LIGHT_EMPHASIS_MEDIUM"
BLUE = "COLOR_PHONE_OS_BLUE"
DARK = "COLOR_BACKGROUND_XDARK"
HEADING = "WIDGET_HEADER_TEXT"


def box(x, y, w, h):
    # Anchoring the box and aligning its text are separate in fwui.
    return ui.LP(w, h, ha="HALIGN_LEFT", m=(x, y, 0, 0))


def themed(name, labels, field, *, paper=False):
    """Keep both color schemes on one control, with only one face drawn at a time."""
    light = copy.deepcopy(labels)
    for node in find(light, lambda n: n[1] in ("Name", "Color")):
        if node[1] == "Name":
            set_text(node, "Light" + text(node))
        elif text(node) == MUTED:
            set_text(node, "COLOR_GRAY_XDARK")
        elif text(node) == INK:
            set_text(node, "COLOR_TEXT_DARK_EMPHASIS_HIGH")
    if paper:
        # iPhone and Golden Hour use light cards, but only iPhone has a white sky.
        labels = [ui.rect(name + "Surface", "COLOR_GRAY_XXDARK", radius=24, alpha=84), *labels]
        light = [ui.rect(name + "Paper", INK, radius=24), *light]
        bindings = [ui.bind_alpha(field, {0: value, 4: value}, default=100 - value)
                    for value in (0, 100)]
    else:
        bindings = [ui.bind_if("Visible", field, 0, op) for op in ("NOT_EQUAL", None)]
    alternate = ui.panel("Light" + name, light, ui.FILL(), binding=bindings[1])
    if paper:
        alternate[3].insert(2, ui.AI("Alpha", 0))
    else:
        set_bool(alternate, "Visible", False)
    return [ui.panel(name, labels, ui.FILL(), binding=bindings[0]), alternate]


def brand(name, badge, field):
    return ui.panel("BrandLockup", [
        ui.image("BrandIcon", badge, box(0, 0, 62, 62)),
        *themed("BrandInk", [
            ui.label("Brand", name, HEADING, box(80, 6, 300, 50),
                     color=INK, size=42, halign="LEFT"),
        ], field),
    ], box(58, 36, 380, 62))


ICON_NAMES = ("Match theme", "iPhone", "iPhone Dark", "Liquid Glass", "Liquid Glass Dark",
              "Golden Hour", "Vice Pink", "Golden Hour Dark", "Vice Pink Dark")


def icon_atlas(app):
    sheet = Image.new("RGBA", (128, 128))
    for n in range(1, 9):
        pixels = picture.load_rgba(media_art.icon(app, n - 1), 34, 34)
        sheet.paste(Image.fromarray(pixels), (5 + n % 3 * 42, 5 + n // 3 * 42))
    return sheet


def icon_picker(atlas, field):
    content = [
        ui.rect("IconBackdrop", DARK, radius=24, alpha=91),
        ui.label("IconHeading", "App icon", HEADING, box(32, 17, 448, 46),
                 color=MUTED, size=32, halign="LEFT"),
        ui.label("IconHelp", "Restart FruitBasket to apply", lp=box(32, 137, 448, 44),
                 color=MUTED, size=30, halign="LEFT", fit=True),
    ]
    for i, title in enumerate(ICON_NAMES):
        x, y = 520 + i % 3 * 63, 8 + i // 3 * 63
        choice = ui.panel(f"IconChoice{i}", [
            ui.label("IconName", title, HEADING, box(32, 66, 448, 66),
                     color=INK, size=44, halign="LEFT", fit=True),
            ui.rect("IconRing", INK, radius=30, lp=box(x, y, 60, 60)),
        ], ui.FILL(), binding=ui.bind_if("Visible", field, i))
        set_bool(choice, "Visible", i == 0)
        content.append(choice)
    content.extend([
        ui.image("IconGrid", atlas, box(517, 5, 192, 192)),
        ui.rect("IconMatch", BLUE, radius=25, lp=box(525, 13, 50, 50)),
        ui.label("AutoLabel", "Auto", lp=box(527, 26, 46, 25),
                 color=INK, size=20, halign="CENTER", fit=True),
    ])
    return content
