"""FruitBasket movie and TV browser and player."""
import copy
import os
from pathlib import Path
import sys

from PIL import Image

sys.path.insert(0, str(Path(os.environ["FRUITBASKET"]) / "sdk/layout"))
from phonekit import App, picture, ui
from phonekit.game import kid, named, set_bool
from ps5_wallpaper import wallpaper

ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT / "shared"))
import media_art
from media_ui import (BLUE, DARK, HEADING, INK, MUTED, WIDTH, box, brand, icon_atlas,
                      icon_picker, themed as theme_faces)


VIDEO_SIDE = 864
PLAYER = 1
SETTINGS = 2
ROWS = 4


def themed(name, labels, *, paper=False):
    return theme_faces(name, labels, ui.INT(6), paper=paper)


def menu_button(event, width, height, content, *, page=None, adjustable=False):
    behaviors = ui.page_link(page) if page is not None else [ui.focusable(), ui.selectable(ui.event(event))]
    binding = None
    if adjustable:
        behaviors.append(ui.adjustable(event))
        binding = ui.bind_if("BehaviorSet.Behaviors.adjust.Enabled", ui.FPAGE(), SETTINGS)
    return ui.panel("BTN_" + event, [
        ui.rect("RECT_Focus", BLUE, radius=32, binding=ui.focus_binding()),
        ui.panel("PAN_Inner", content, ui.FILL(m=(8, 8, 8, 8))),
    ], ui.CENTER(width, height), behaviors, binding=binding)


def visible_if(widget, field, value, op=None):
    """Collapse absent rows and buttons until their first value arrives."""
    widget[3].insert(2, ui.bind_if("Visible", field, value, op))
    set_bool(widget, "Visible", False)
    return widget


def launch_layer(background, texture, field, code):
    """One full-screen still, drawn last and only while Home is on screen."""
    binding = ui.bind_alpha(field, {code: 100}, default=0)
    kid(binding, "LinkRequests")[3].append(ui.bool_link("Visible", ui.PAGE(), 0))
    layer = ui.image("LaunchSplash", texture, ui.FILL(), binding=binding)
    kid(layer, "SpecializedLayoutParams")[3].append(ui.V("Stretch", "FILL"))
    layer[3].insert(2, ui.AI("Alpha", 0))
    layer[3].insert(2, copy.deepcopy(kid(background, "DependencyLayoutParams")))
    return layer


class NetsixLayout(App):
    def _single_screen(self, pages):
        top, tree = super()._single_screen(pages)
        children = kid(named(tree, "GRD_Content"), "Children")[3]
        background = named(tree, "RECT_Background")
        backdrop = ui.image("MenuWallpaper", sky, ui.FILL(), fill=True)
        backdrop[3].insert(2, copy.deepcopy(kid(background, "DependencyLayoutParams")))
        children.insert(children.index(background) + 1, backdrop)
        # Keep the grid row so the video frame and scroll area stay in place.
        set_bool(named(tree, "RECT_Header"), "Visible", False)
        set_bool(named(tree, "TXT_Header"), "Visible", False)
        children.append(brand("Netsix", badge, ui.INT(6)))
        children.append(launch_layer(background, intro, ui.INT(4), 1))
        return top, tree


def make_art(output):
    tile = media_art.prepare("plex", output)
    with (output / "wallpaper_gen.h").open("w", encoding="ascii") as out:
        print("#pragma once\n#include <stdint.h>", file=out)
        print("static const uint8_t wallpaper[8][16384] = {", file=out)
        for i in range(8):
            data = picture.bc7(picture.load_rgba(wallpaper(i), 128, 128))
            assert len(data) == 16384
            print("{", ",\n".join(",".join(map(str, data[j:j+64])) for j in range(0, len(data), 64)), "},", file=out)
        print("};", file=out)
    return tile


app = NetsixLayout(
    name="Netsix", slug="plexvideo", glyph="audio_play", icon=make_art(Path(sys.argv[1])),
    icon_corner=0.5, header_color=INK, version="0.2.3", parents={PLAYER: 0, SETTINGS: 0},
    description="Stream movies and TV from your Plex server on the iFruit phone",
    changes="Choose a matching or pinned app icon. The phone applies your choice at the next full startup.",
)
display = app.picture(Image.new("RGBA", (256, 256), "black"), 256, slot="display")
intro = app.picture(media_art.intro("plex"), 256, tex="audio_mix_haitian", slot="intro")
badge = app.picture(media_art.icon("plex"), 128, 0.5, slot="badge")
sky = app.picture(wallpaper(7), 128, slot="wallpaper")
icons = app.picture(icon_atlas("plex"), 128, slot="icons")


def row(name, *items):
    return ui.stack(name, list(items), ui.LP(ha="HALIGN_CENTER"), horizontal=True,
                    padding=12, behaviors=[ui.row_nav()])


def heading(name, title, *, slot=None):
    labels = [
        ui.label(name, title, HEADING, box(8, 0, WIDTH - 16, 92), color=INK, size=72,
                 halign="LEFT", ellipsis=True,
                 binding=ui.bind_text(ui.TEXT(slot)) if slot is not None else None),
    ]
    if slot is None:
        labels.append(ui.label("SettingsHelp", "Press left or right to change a setting.",
                               lp=box(9, 97, WIDTH - 18, 56), color=INK, size=34,
                               halign="LEFT", fit=True))
    else:
        # The status can be a two-line error or an arbitrarily long selected title.
        labels.extend([
            ui.label("TXT_LibraryState", " ", lp=box(9, 97, WIDTH - 18, 84), color=INK,
                     size=33, halign="LEFT", wrap=True, ellipsis=True,
                     binding=ui.merge(ui.bind_text(ui.TEXT(5)), ui.bind_if("Visible", ui.INT(1), 0))),
            ui.label("SelectedTitle", " ", lp=box(9, 97, WIDTH - 18, 56), color=INK,
                     size=36, halign="LEFT", ellipsis=True,
                     binding=ui.merge(ui.bind_text(ui.TEXT(5)), ui.bind_if("Visible", ui.INT(1), 1))),
        ])
    return ui.panel(name + "Bar", themed(name + "Ink", labels),
                    ui.LP(WIDTH, 184 if slot is not None else 164, ha="HALIGN_CENTER"))


def action(event, title, width, height, *, size=35, page=None, primary=False):
    line_height = round(size * 1.2)
    bounds = box(8, (height - 16 - line_height) // 2, width - 32, line_height)
    label = ui.label("ActionTitle", title, HEADING, bounds,
                     color=INK, size=size, halign="CENTER", fit=True)
    face = ([ui.rect("ActionBack", DARK, radius=24, alpha=91), label] if primary else
            themed("Action", [label], paper=True))
    return menu_button(event, width, height, face, page=page)


def continue_button():
    return menu_button("PV_CONTINUE", 506, 120, [
        ui.rect("HistoryBack", DARK, radius=24, alpha=92),
        ui.rect("Clock", BLUE, radius=32, lp=box(23, 20, 64, 64)),
        ui.rect("HourHand", INK, radius=3, lp=box(52, 32, 6, 23)),
        ui.rect("MinuteHand", INK, radius=3, lp=box(52, 49, 20, 6)),
        ui.label("ContinueTitle", "Continue Watching", HEADING, box(106, 30, 364, 44),
                 color=INK, size=37, halign="LEFT", fit=True),
    ])


def choice(index):
    # Keep the filmstrip and chevron outside the variable-width title.
    face = themed("Movie", [
        ui.label(f"TXT_Pick{index}", " ", lp=box(106, 30, 564, 46),
                 size=38, color=INK, halign="LEFT", ellipsis=True,
                 binding=ui.bind_text(ui.TEXT(index))),
        ui.label("OpenArrow", "›", HEADING, box(680, 21, 36, 64),
                 color=MUTED, size=48, halign="RIGHT"),
    ], paper=True)
    face.extend([
        ui.rect("Film", BLUE, radius=8, lp=box(26, 27, 58, 52)),
        *(ui.rect(f"Perforation{side}{i}", INK, radius=1, lp=box(x, 33 + i * 11, 6, 6))
          for side, x in enumerate((31, 73)) for i in range(4)),
        ui.rect("FilmDivider", INK, radius=1, lp=box(41, 51, 28, 4)),
    ])
    button = menu_button(f"PV_PICK{index}", WIDTH, 122, face)
    return visible_if(row(f"STACK_Pick{index}", button), ui.INT(0), index + 1, "GREATER_EQUAL")


def play():
    # The host uses NAV2 for focus. The library shares its action label with the theme value.
    button = menu_button("Play", WIDTH, 132, [
        ui.rect("PlayBack", DARK, radius=24, alpha=92),
        ui.rect("PlayDisc", BLUE, radius=36, lp=box(26, 22, 72, 72)),
        *(ui.rect(f"PlaySlice{i}", INK, radius=2, lp=box(51 + i * 5, 38 + i * 4, 6, 40 - i * 8))
          for i in range(5)),
        ui.label("TXT_Play", "Play", HEADING, box(124, 32, 290, 52),
                 color=INK, size=44, halign="LEFT", ellipsis=True, binding=ui.bind_text(ui.TEXT(6))),
        ui.label("ResumeTime", " ", lp=box(430, 35, 282, 46),
                 color=MUTED, size=38, halign="RIGHT", ellipsis=True,
                 binding=ui.bind_text(ui.TEXT(9))),
    ], page=PLAYER)
    return visible_if(row("STACK_Play", button), ui.INT(1), 1)


@app.screen
def library():
    # The player reuses the Back slot for its picture visibility.
    back = visible_if(action("PV_BACK", "Back", 246, 100), ui.INT(2), 1)
    return ui.stack("STACK_Library", [
        heading("TXT_LibraryTitle", "Plex libraries", slot=4),
        row("STACK_Continue", continue_button(), action("Settings", "Settings", 244, 120, page=SETTINGS)),
        *[choice(i) for i in range(ROWS)],
        play(),
        row("STACK_Paging", action("PV_PREV", "‹  Previous", 375, 100, primary=True),
            action("PV_NEXT", "Next  ›", 375, 100, primary=True)),
        row("STACK_Sources", back, action("PV_LIBRARIES", "Libraries", 246, 100),
            action("PV_REFRESH", "Refresh", 246, 100)),
    ], ui.LP(), padding=14)


@app.page(PLAYER)
def player():
    # Preserve the full-width square and its original 70-unit title row.
    title = ui.panel("VideoTitleBar", themed("VideoInk", [
        ui.label("TXT_VideoTitle", " ", HEADING, box(8, 0, WIDTH - 16, 70),
                 color=INK, size=50, halign="LEFT", ellipsis=True, binding=ui.bind_text(ui.TEXT(4))),
    ]), ui.LP(WIDTH, 70, ha="HALIGN_CENTER"))
    screen = ui.panel("PAN_Screen", [
        ui.rect("RECT_Screen", "COLOR_PURE_BLACK"),
        ui.image("IMG_Video", display, ui.LP(VIDEO_SIDE, VIDEO_SIDE, ha="HALIGN_CENTER"),
                 binding=ui.bind_alpha(ui.INT(2), {1: 100}, default=0)),
    ], ui.LP(VIDEO_SIDE, VIDEO_SIDE, ha="HALIGN_CENTER"))
    state = ui.panel("PlayerStatus", [
        ui.rect("PlayerBack", DARK, radius=24, alpha=90),
        ui.label("TXT_PlayerState", " ", lp=box(24, 25, WIDTH - 64, 40),
                 color=INK, size=32, halign="CENTER", fit=True,
                 binding=ui.bind_text(ui.TEXT(5))),
    ], ui.LP(WIDTH - 16, 90, ha="HALIGN_CENTER"))
    episode = visible_if(action("PV_NEXT_EPISODE", "Next Episode", 310, 72, size=34, primary=True),
                         ui.INT(0), 1)
    toggle = menu_button("PV_TOGGLE", 176, 77, [
        ui.rect("ToggleBack", DARK, radius=24, alpha=92),
        ui.label("TXT_Pause", "Pause", HEADING, box(6, 10, 148, 41), color=INK,
                 size=34, halign="CENTER", fit=True, binding=ui.bind_if("Visible", ui.INT(1), 0)),
        visible_if(ui.label("TXT_Resume", "Resume", HEADING, box(6, 10, 148, 41),
                            color=INK, size=34, halign="CENTER", fit=True), ui.INT(1), 1),
    ])
    volume = ui.panel("PAN_Volume", [
        ui.rect("RECT_Volume", DARK, alpha=90, radius=24, lp=box(0, 8, 180, 61)),
        ui.label("TXT_Volume", "Volume 50%", lp=box(5, 20, 170, 37),
                 color=INK, size=31, halign="CENTER", fit=True, binding=ui.bind_text(ui.TEXT(0))),
    ], ui.LP(180, 77, va="VALIGN_CENTER"))
    return ui.stack("STACK_Player", [
        title, screen, state,
        row("STACK_Transport", toggle, action("PV_RESTART", "Restart", 176, 77, size=34, primary=True),
            action("PV_VOLUME_DOWN", "−", 72, 77, size=40, primary=True), volume,
            action("PV_VOLUME_UP", "+", 72, 77, size=40, primary=True)),
        row("STACK_Seek", action("PV_REWIND", "−10 s", 166, 72, size=34, primary=True),
            action("PV_FORWARD", "+10 s", 166, 72, size=34, primary=True), episode),
    ], ui.LP(), padding=14)


def adjustable_row(event, face, height):
    button = menu_button(event, WIDTH, height, face, adjustable=True)
    return ui.stack("STACK_" + event, [button], ui.LP(ha="HALIGN_CENTER"),
                    padding=0, behaviors=[ui.nav(None)])


def setting(event, title, slot, help_text):
    face = themed(event, [
        ui.label(event + "Title", title, HEADING, box(32, 18, 244, 56),
                 color=INK, size=36, halign="LEFT", fit=True),
        ui.label(event + "Value", " ", lp=box(286, 18, 336, 56), color=INK, size=35,
                 halign="RIGHT", ellipsis=True, binding=ui.bind_text(ui.TEXT(slot))),
        ui.label("StepArrows", "‹   ›", HEADING, box(642, 14, 74, 64),
                 color=BLUE, size=41, halign="RIGHT", fit=True),
        ui.label(event + "Help", help_text, lp=box(32, 85, 682, 49),
                 color=MUTED, size=31, halign="LEFT", fit=True),
    ], paper=True)
    return adjustable_row(event, face, 174)


@app.page(SETTINGS)
def settings():
    return ui.stack("STACK_Settings", [
        heading("SettingsHeading", "Settings"),
        setting("PV_STYLE", "Theme", 6, "Change the wallpaper and launch screen."),
        adjustable_row("PV_ICON", icon_picker(icons, ui.INT(5)), 218),
        setting("PV_QUALITY", "Video quality", 7, "Try Standard if playback stalls."),
        setting("PV_VOLUME", "Volume", 8, "Adjust movie and TV audio in 5% steps."),
    ], ui.LP(), padding=16)


if __name__ == "__main__":
    app.main()
