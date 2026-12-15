"""Cross-build the native Netsix FruitBasket payload."""
import argparse
import hashlib
import json
import os
import re
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parent
SOURCES = ("app.c", "frame.c", "plex_video.c", "plex_timeline.c", "resume_store.c",
           "video_player.c", "net/net.c")
LIBRARIES = ("avformat", "avcodec", "swscale", "swresample", "avutil",
             "iconv", "lzma", "x264", "bz2", "z", "ssl", "crypto")


def installer_section(host, build, output, metadata):
    sys.path.insert(0, str(host / "sdk/tools"))
    from repo import pack_installer

    package, offsets = pack_installer({
        "APP_ELF": output.read_bytes(), "APP_JSON": metadata.read_bytes(),
        "APP_ICON": (build / "icon.bc7").read_bytes(),
    })
    blob = build / "installer.bin"
    blob.write_bytes(package)
    (build / "install_gen.h").write_text(
        "#include <stdint.h>\nextern const uint8_t fb_package[];\n" +
        "".join(f"#define {name} (fb_package + {offset})\n#define {name}_SIZE {size}\n"
                for name, (offset, size) in offsets.items()), encoding="ascii",
    )
    # Include the SDK package as bytes instead of parsing a 34 MB C initializer.
    source = build / "installer.S"
    source.write_text(
        '.section .fruitbasket,"a",@progbits\n.globl fb_package\nfb_package:\n'
        f'.incbin "{blob.relative_to(ROOT).as_posix()}"\n', encoding="ascii",
    )
    return source


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for path in ("sdk", "llvm", "fruitbasket", "pacbrew"):
        parser.add_argument(f"--{path}", type=Path, required=True)
    options = parser.parse_args()
    sdk, llvm, host, pacbrew = (getattr(options, key).resolve()
                                for key in ("sdk", "llvm", "fruitbasket", "pacbrew"))
    drivers = [path for path in llvm.glob("clang-*.exe") if path.stem[6:].isdigit()]
    clang = max(drivers, key=lambda path: int(path.stem[6:])) if drivers else llvm / "clang.exe"
    lld = llvm / "ld.lld.exe"
    shared = ROOT / "shared"
    client = shared / "phone_client.c"
    crt = sdk / "target/lib/crt1.o"
    libraries = [pacbrew / "lib" / f"lib{name}.a" for name in LIBRARIES]
    for path in (clang, lld, client, crt, *libraries):
        if not path.is_file():
            parser.error(f"missing {path}")

    build = ROOT / "build"
    build.mkdir(parents=True, exist_ok=True)
    environment = {**os.environ, "FRUITBASKET": str(host), "PYTHONUTF8": "1"}

    def run(*args):
        subprocess.run([str(arg) for arg in args], cwd=ROOT, env=environment, check=True)

    run(sys.executable, "layout.py", build)
    rules = (host / "sdk/kwrap.mk").read_text(encoding="utf-8").replace("\\\n", " ")
    names = re.search(r"^FB_KWRAP_FNS\s*:=\s*(.+)$", rules, re.M)
    if not names or not re.fullmatch(r"[\w \t]+", names[1]):
        parser.error("Unrecognized FruitBasket app link rules")
    wrappers = ["--wrap=" + name for name in names[1].split()]
    flags = (
        clang, "--no-default-config", "-target", "x86_64-sie-ps5", "-isysroot", sdk,
        "-isystem", sdk / "target/include", "-fno-stack-protector", "-fno-plt", "-femulated-tls",
        "-fvisibility-nodllstorageclass=default", "-O2", "-std=gnu11", "-Wall", "-Wextra",
        "-Wno-unused-parameter", "-Wno-unused-function", "-I", host / "sdk/runtime",
        "-I", build, "-I", ROOT, "-I", ROOT / "net", "-I", pacbrew / "include",
        "-I", shared, "-DPLEXVIDEO_UPSTREAM=1", "-DPHONE_LIVE_PAGE=1",
    )
    objects = []
    for index, source in enumerate((*SOURCES, client, host / "sdk/runtime/kwrap.c")):
        output = build / f"unit-{index}.o"
        run(*flags, "-c", source, "-o", output)
        objects.append(output)

    def link(output, inputs, *libraries):
        run(lld, "-m", "elf_x86_64", "-pie", "-T", sdk / "ldscripts/elf_x86_64.x",
            "--eh-frame-hdr", "-z", "max-page-size=0x4000", "-mllvm", "-emulated-tls",
            "--build-id=sha1", "--hash-style=gnu", "-o", output, *inputs, crt,
            "-L", sdk / "target/lib", *libraries, "-lSceLibcInternal", "-lc")

    output = build / "app.elf"
    link(output, objects, *wrappers, "--start-group", *libraries, "--end-group",
        "-lSceSystemService", "-lSceUserService", "-lSceHttp", "-lSceSsl",
        "-lSceNet", "-lpthread", "-lkernel_web")
    payload = output.read_bytes()
    metadata_path = build / "app.json"
    metadata = json.loads(metadata_path.read_text(encoding="utf-8"))
    metadata["fruitbasket"] = "0.2.9"
    for requirement in metadata["requires"]:
        if requirement["name"].startswith("FruitBasket "):
            requirement["name"] = "FruitBasket 0.2.9"
    metadata.update(size=len(payload), sha256=hashlib.sha256(payload).hexdigest())
    metadata_path.write_text(json.dumps(metadata, indent=2) + "\n", encoding="utf-8")
    print(f"Built {output} ({len(payload):,} bytes)")

    embedded = installer_section(host, build, output, metadata_path)
    package_object = build / "installer-package.o"
    install_object = build / "installer.o"
    installer = build / "install-netsix.elf"
    run(clang, "--no-default-config", "-target", "x86_64-sie-ps5",
        "-c", embedded, "-o", package_object)
    run(*flags, "-c", host / "sdk/runtime/install.c", "-o", install_object)
    link(installer, [install_object, package_object], "-lSceSystemService", "-lkernel_sys")
    print(f"Built {installer} ({installer.stat().st_size:,} bytes)")


if __name__ == "__main__":
    main()
