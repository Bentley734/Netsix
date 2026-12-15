"""Check Netsix geometry, navigation and all theme and icon combinations offline."""
import argparse
from itertools import combinations
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from types import SimpleNamespace

ROOT = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--fruitbasket", type=Path, required=True)
SDK = parser.parse_args().fruitbasket.resolve()
sys.dont_write_bytecode = True
sys.path.insert(0, str(SDK / "sdk/tools"))
import render as sdk
from phonekit import ui

if os.name == "nt":
    fonts = Path(os.environ["WINDIR"]) / "Fonts"
    sdk.font_file = lambda font, weight: str(fonts / ("segoeuib.ttf" if weight >= 600 else "segoeui.ttf"))

LONG = "Wide World of Winter • Live at the Waterfront Amphitheatre " * 2
ADJUST = {"PV_STYLE", "PV_ICON", "PV_QUALITY", "PV_VOLUME"}


def netsix(theme):
    for count, selected, back, resume in [(0, 0, 0, 0), (1, 1, 1, 0), (4, 1, 1, 1)]:
        events = ["PV_CONTINUE", "PAGE_2", "PV_PREV", "PV_NEXT", "PV_LIBRARIES", "PV_REFRESH"]
        events.extend(f"PV_PICK{i}" for i in range(count))
        if selected:
            events.append("PAGE_1")
        if back:
            events.append("PV_BACK")
        labels = {i: f"{LONG} · Episode {i}" for i in range(count)}
        # The unselected library can show this error in its two-line status area.
        state = LONG if selected else "Could not start the Plex request. Try Refresh."
        labels.update({4: LONG, 5: state, 9: "1:23:45" if resume else " "})
        if selected:
            labels[6] = "Resume" if resume else "Play"
        yield 0, [count, selected, back, 0, 0, 0, theme], labels, events
    for episode, paused, picture in [(0, 0, 0), (1, 0, 1), (1, 1, 1)]:
        events = ["PV_TOGGLE", "PV_RESTART", "PV_VOLUME_DOWN", "PV_VOLUME_UP", "PV_REWIND", "PV_FORWARD"]
        if episode:
            events.append("PV_NEXT_EPISODE")
        yield 1, [episode, paused, picture, 0, 0, 0, theme], {
            0: "Volume 100%", 4: LONG, 5: "Playing without audio (track could not be decoded)",
        }, events
    for icon in range(9):
        for volume in (0, 50, 100):
            yield 2, [0, 0, 0, 0, 0, icon, theme], {
                6: "Liquid Glass Dark", 7: "Standard", 8: f"{volume}%",
            }, ["PV_STYLE", "PV_ICON", "PV_QUALITY", "PV_VOLUME"]


def visible(el, layout):
    if layout.shown(el) and layout.alpha(el) > 0:
        yield el
        for child in el.children:
            yield from visible(child, layout)


def inside(rect, frame):
    x, y, w, h = rect
    a, b, width, height = frame
    return (w > 0 and h > 0 and x >= a - .01 and y >= b - .01
            and x + w <= a + width + .01 and y + h <= b + height + .01)


def overlaps(first, second):
    x, y, w, h = first
    a, b, width, height = second
    return min(x + w, a + width) > max(x, a) + .01 and min(y + h, b + height) > max(y, b) + .01


def text_box(el, layout):
    # Measure only the text painted within a left-, center- or right-aligned field.
    x, y, w, h = el.rect
    width, height = layout.measure_content(el, w, h)
    if el.trunc == "ELLIPSIS" or el.autosize == "SHRINK_TO_FIT_TEXTFIELD":
        width = min(width, w)
    assert width <= w + .01 and height <= h + .01, (el.name, "overflow", (width, height), el.rect)
    align = el.talign or el.ha.removeprefix("HALIGN_")
    dx = {"CENTER": .5, "RIGHT": 1}.get(align, 0) * (w - width)
    return x + dx, y + (h - height) / 2, width, height


def check_geometry(shown, layout):
    boxes = {}
    for el in shown:
        if el.type == "UIText" and sdk.display_text(el).strip():
            box = text_box(el, layout)
        elif el.type in ("UIImage", "UIMeter") and el.name not in ("Wallpaper", "MenuWallpaper"):
            box = el.rect
        elif el.name in ("Clock", "Film", "PlayDisc", "Wave0", "Wave1", "Wave2"):
            box = el.rect
        elif el.focusable:
            box = el.rect
        else:
            continue
        assert inside(box, (0, 0, *sdk.CANVAS)), (el.name, "off screen", box)
        parent = el.parent
        while parent:
            if parent.focusable or parent.type == "rage__fwuiScrollViewer":
                assert inside(box, parent.rect), (el.name, box, "outside", parent.name, parent.rect)
            parent = parent.parent
        boxes[el] = box
    for a, b in combinations(boxes, 2):
        if not overlaps(boxes[a], boxes[b]):
            continue
        if a.focusable and b in a.walk():
            continue
        # A light card paints a matching copy over an opaque white surface.
        if a.type == b.type == "UIText" and b.name == "Light" + a.name:
            assert boxes[a] == boxes[b] and sdk.display_text(a) == sdk.display_text(b), (a.name, b.name)
            continue
        # The Auto label sits inside the intentionally empty first cell.
        if {a.name, b.name} == {"IconGrid", "AutoLabel"}:
            continue
        raise AssertionError((a.name, boxes[a], "overlaps", b.name, boxes[b]))


def check_case(tree, page, ints, labels, events):
    # Single-screen apps reserve slot 3 for the host's focus page.
    fields = {ui.PAGE(): page, ui.PAGE2(): page, ui.FPAGE(): page}
    fields.update({ui.INT(i): v for i, v in enumerate(ints) if i != 3})
    sdk.INTS.clear()
    sdk.INTS.update(fields)
    sdk.TEXTS.update({ui.TEXT(i): labels.get(i, " ") for i in range(10)})
    layout = sdk.Layout(None, fields)
    layout.measure(tree, *sdk.CANVAS)
    layout.arrange(tree, 0, 0, *sdk.CANVAS)
    shown = list(visible(tree, layout))
    controls = [el for el in shown if el.focusable]
    actual = [el.event for el in controls]
    assert len(actual) == len(events) and set(actual) == set(events), ("navigation", actual, events)
    for control in controls:
        assert any(kind == "uiScreenNavigationBehavior" for kind, _, _ in control.parent.behaviors), (
            control.name, "missing navigable parent")
        actions = {kind for kind, _, event in control.behaviors if event == control.event}
        assert "uiScreenSelectableBehavior" in actions, control.name
        if control.event in ADJUST:
            assert "uiScreenAdjustableEventBehavior" in actions, control.name
            assert any(member == "BehaviorSet.Behaviors.adjust.Enabled" and path == ui.FPAGE()
                       and sdk.bool_of(conv, page) and not sdk.bool_of(conv, 0)
                       for member, path, conv in control.bindings), (control.name, "adjust outside settings")
        layout.focused = control
        assert any(el.type == "UIRectangle" and el not in shown and inside(el.rect, control.rect)
                   for el in visible(control, layout)), (control.name, "no focus indicator")
    layout.focused = None
    check_geometry(shown, layout)
    bound = {path for el in shown for member, path, _ in el.bindings if member == "RawText"}
    missing = [i for i, value in labels.items() if value.strip() and ui.TEXT(i) not in bound]
    assert not missing, ("unused text slots", missing)
    names = {el.name: el.rect for el in shown}
    if "PV_PICK0" in events:
        assert ("LightTXT_Pick0" in names) == (ints[6] in (0, 4))
    if "PV_ICON" in events:
        icon = ints[5]
        assert [name for name in names if name.startswith("IconChoice")] == [f"IconChoice{icon}"]
        x, y, w, h = names["IconGrid"]
        assert (w, h) == (192, 192)
        assert names["IconRing"] == (x + 3 + 63 * (icon % 3), y + 3 + 63 * (icon // 3), 60, 60)
    else:
        assert not (names.keys() & {"IconGrid", "IconRing", "IconHelp"})
    if "PV_TOGGLE" in events:
        assert names.keys() & {"TXT_Pause", "TXT_Resume"} == {"TXT_Resume" if ints[1] else "TXT_Pause"}
        assert ("IMG_Video" in names) == bool(ints[2])
        if ints[2]:
            assert names["IMG_Video"][2:] == (864, 864)


def check_app(folder):
    app = "Netsix"
    tree, _ = sdk.load_tree(SimpleNamespace(live=False, rbf=str(folder / "rbf/screen.rbf"), app=str(ROOT)))
    count = 0
    for theme in range(8):
        for page, ints, labels, events in netsix(theme):
            try:
                check_case(tree, page, ints, labels, events)
            except AssertionError as exc:
                raise AssertionError(f"{app} page {page}, slots {ints}: {exc}") from exc
            count += 1
    print(f"{app}: {count} layouts passed")


if __name__ == "__main__":
    assert sdk.CANVAS == (864, 1536)
    build = ROOT / "build"
    build.mkdir(exist_ok=True)
    with TemporaryDirectory(prefix="layout-test-", dir=build) as folder:
        subprocess.run([sys.executable, "-B", ROOT / "layout.py", folder], cwd=folder,
                       env=dict(os.environ, FRUITBASKET=str(SDK)), stdout=subprocess.DEVNULL, check=True)
        check_app(Path(folder))
