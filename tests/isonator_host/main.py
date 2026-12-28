#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 XODK contributors
"""xodk isonator on the build machine (tools/xodk/isonator.py): an XISO built from a title's folder reads back the same
(nested folders, empty files, names that sort differently by case), a split image's parts join up, the launcher carries
the title's certificate and title image (not its save image) and is recognised (OXOS's older launchers too), sections
added to an XBE never overlap another in memory or in the file, and a title's own default.xbe is never replaced
without --force. Needs the SDK's launcher (make isonator)."""
import argparse
import importlib.util
import os
import pathlib
import struct
import sys
import tempfile

XODK = pathlib.Path(__file__).resolve().parents[2]
specification = importlib.util.spec_from_file_location("isonator", XODK / "tools" / "xodk" / "isonator.py")
isonator = importlib.util.module_from_spec(specification)
specification.loader.exec_module(isonator)
TEMPLATE = XODK / "build" / "sdk" / "xodk" / "tools" / "isonator" / "isonator_launcher.xbe"
TITLE_XBE = XODK / "build" / "tests" / "isonator" / "xbox" / "default.xbe"
failures = 0


def check(condition, what):
    global failures
    print(f"isonator_host: {'PASS' if condition else 'FAIL'} {what}", flush=True)
    failures += 0 if condition else 1


def arguments(*words):
    parser = argparse.ArgumentParser()
    isonator.add_arguments(parser)
    return parser.parse_args(list(words))


def fails(run):
    try:
        run()
    except SystemExit:
        return True
    return False


folder = pathlib.Path(tempfile.mkdtemp(prefix="isonator_host_"))
for needed in (TEMPLATE, TITLE_XBE):
    if not needed.is_file():
        sys.exit(f"isonator_host: {needed} is missing (make isonator, and make -C tests/isonator)")

# A title's folder: its XBE, which carries the title image every XODK title is built with, nested folders and files of
# every size class.
source = folder / "My Title"
(source / "media" / "sub").mkdir(parents=True)
title = isonator.Xbe(TITLE_XBE.read_bytes(), "title")
picture = title.section_data(isonator.TITLE_IMAGE)
check(picture is not None and picture[:4] == b"XPR0", "the title's XBE carries a title image")
(source / "default.xbe").write_bytes(bytes(title.data))
(source / "media" / "empty.bin").write_bytes(b"")
(source / "media" / "sub" / "b.txt").write_bytes(b"b" * 5000)
(source / "media" / "A.txt").write_bytes(os.urandom(70000))
(source / "zeta.dat").write_bytes(b"z")
isonator.run(arguments(str(source), "-o", str(folder / "out"), "--verify", "--launcher", str(TEMPLATE)))
built = folder / "out" / "My Title"
image = isonator.Image(str(built / "My Title.iso"))
names = sorted(path for path, _, _, _ in image.walk())
check(names == ["default.xbe", "media", "media/A.txt", "media/empty.bin", "media/sub", "media/sub/b.txt", "zeta.dat"], f"every file in the XISO ({names})")
check(image.read_file("media/A.txt") == (source / "media" / "A.txt").read_bytes(), "a file reads back the same")
image.close()

launcher = isonator.Xbe((built / "default.xbe").read_bytes(), "launcher")
template = isonator.Xbe(TEMPLATE.read_bytes(), "template")
template_count = template.count
check(launcher.title_id == title.title_id and launcher.title_name == title.title_name, "the launcher carries the title's ID and name")
check(picture is not None and launcher.section_data(isonator.TITLE_IMAGE) == picture, "the launcher carries the title image")
save_picture = title.section_data(isonator.SAVE_IMAGE)
check(save_picture is not None and save_picture[:4] == b"XPR0" and launcher.section(isonator.SAVE_IMAGE) is None,
      "the title's save image stays in the title's XBE: the launcher carries none")
check(launcher.section(isonator.TITLE_IMAGE)["flags"] & 0x2 == 0, "the title image is not preloaded in the launcher")


def find_overlaps(xbe):
    """Every pair of xbe's sections that share addresses in memory or bytes in the file, as "NAME/NAME kind"."""
    found = []
    for index, first in enumerate(xbe.sections):
        for second in xbe.sections[index + 1:]:
            for kind, start, size in (("addresses", "va", "vsize"), ("file bytes", "raw", "rsize")):
                if first[size] and second[size] and first[start] < second[start] + second[size] and second[start] < first[start] + first[size]:
                    found.append(f"{first['name']}/{second['name']} {kind}")
    return found


# The launcher's added section lies apart from every other section, in memory and in the file, inside the image's size
# and the file, with a reference count of 0.
added = launcher.section(isonator.TITLE_IMAGE)
check(launcher.count == template_count + 1 and find_overlaps(launcher) == [], f"no two sections of the launcher overlap ({find_overlaps(launcher)})")
check(all(s["va"] + s["vsize"] <= launcher.base + launcher.image_size and s["raw"] + s["rsize"] <= len(launcher.data) for s in launcher.sections),
      "every section is inside the image's size and the file")
check(struct.unpack_from("<I", launcher.data, added["header"] + 0x18)[0] == 0, "the added section's reference count is 0")
check(launcher.find_overlap() is None, "the tool finds nothing wrong with it")


def in_range(xbe):
    return all(s["va"] + s["vsize"] <= xbe.base + xbe.image_size and s["raw"] + s["rsize"] <= len(xbe.data) for s in xbe.sections)


# Two sections added to one XBE (the tool's own call: a launcher gets one): the second lies after the first, in memory
# and in the file, and neither overlaps another section. The list the tool works from names each section it added.
two = isonator.Xbe(TEMPLATE.read_bytes(), "template")
two.add_section(isonator.TITLE_IMAGE, 0x8, b"T" * 10240)
two.add_section(isonator.SAVE_IMAGE, 0x8, b"S" * 4096)
first, second = two.section(isonator.TITLE_IMAGE), two.section(isonator.SAVE_IMAGE)
check(first is not None and second is not None and two.count == template_count + 2, "two added sections are both in the tool's list")
check(first is not None and second is not None and second["va"] >= first["va"] + first["vsize"] and second["raw"] >= first["raw"] + first["rsize"]
      and first["va"] % 0x1000 == 0 and second["va"] % 0x1000 == 0, "the second lies after the first, in memory and in the file")
written = isonator.Xbe(bytes(two.data), "two added sections")
check(find_overlaps(written) == [] and written.find_overlap() is None and in_range(written),
      f"read back, no two of its sections overlap, in memory or in the file ({find_overlaps(written)})")
check(written.section_data(isonator.TITLE_IMAGE) == b"T" * 10240 and written.section_data(isonator.SAVE_IMAGE) == b"S" * 4096,
      "each added section holds its own bytes")
# The same whatever the order and the number of sections added.
several = isonator.Xbe(TEMPLATE.read_bytes(), "template")
for name, size in ((isonator.SAVE_IMAGE, 4096), (isonator.TITLE_IMAGE, 10240), ("$$EXTRA", 100)):
    several.add_section(name, 0x8, bytes([len(name)]) * size)
    check(several.section(name) is not None and several.section_data(name) == bytes([len(name)]) * size, f"an added section is in the tool's list ({name})")
reread = isonator.Xbe(bytes(several.data), "sections added in another order")
check(reread.count == template_count + 3 and find_overlaps(reread) == [] and reread.find_overlap() is None and in_range(reread),
      f"three sections added in another order do not overlap ({find_overlaps(reread)})")
check([s["name"] for s in reread.sections[-3:]] == [isonator.SAVE_IMAGE, isonator.TITLE_IMAGE, "$$EXTRA"]
      and [s["va"] for s in reread.sections] == sorted(s["va"] for s in reread.sections), "each lies after the one added before it")
# An XBE whose sections overlap is refused: the second added section's address set back onto the first's.
broken = isonator.Xbe(bytes(several.data), "overlapping")
struct.pack_into("<I", broken.data, broken.sections[-1]["header"] + 4, broken.sections[-2]["va"])
broken.read_sections()
check(broken.find_overlap() is not None and "share addresses" in broken.find_overlap(), f"the tool names sections that overlap ({broken.find_overlap()})")
check(fails(lambda: isonator.make_launcher(broken, template)), "and writes no launcher from them")

# A title whose XBE carries no pictures (the launcher's own template is one) gets a launcher without any: never another title's, never XODK's mark.
bare = isonator.Xbe(isonator.make_launcher(template, template), "launcher of a title without pictures")
check(template.section(isonator.TITLE_IMAGE) is None and template.section(isonator.SAVE_IMAGE) is None, "the launcher's template carries no picture")
check(bare.section(isonator.TITLE_IMAGE) is None and bare.section(isonator.SAVE_IMAGE) is None and bare.count == template.count,
      "a title without pictures gets a launcher without pictures")
check(isonator.is_launcher((built / "default.xbe").read_bytes()), "the launcher is recognised as one")
check(isonator.is_launcher(b"XBEH" + b"\0" * 64 + b"OXOS ISO launcher"), "OXOS's older launchers are recognised too")

# A second run updates its own launcher; a title's own default.xbe is kept without --force.
isonator.run(arguments(str(built / "My Title.iso"), "--launcher", str(TEMPLATE)))
check(isonator.is_launcher((built / "default.xbe").read_bytes()), "running again replaces its own launcher")
foreign = folder / "foreign"
foreign.mkdir()
(foreign / "Other.iso").write_bytes((built / "My Title.iso").read_bytes())
(foreign / "default.xbe").write_bytes(TITLE_XBE.read_bytes())
check(fails(lambda: isonator.run(arguments(str(foreign / "Other.iso"), "--launcher", str(TEMPLATE)))), "a title's own default.xbe is not replaced")
isonator.run(arguments(str(foreign / "Other.iso"), "--force", "--launcher", str(TEMPLATE)))
check(isonator.is_launcher((foreign / "default.xbe").read_bytes()), "--force replaces it")

# A split image: parts of at most PART_MAX bytes (made small here) that read as one.
isonator.PART_MAX = 16 * isonator.SECTOR
split = folder / "split"
isonator.run(arguments(str(source), "-o", str(split), "--split", "--name", "Split", "--launcher", str(TEMPLATE)))
parts = sorted(path.name for path in (split / "Split").iterdir())
check(parts == ["Split.1.iso", "Split.2.iso", "default.xbe"], f"a split image in two parts ({parts})")
joined = isonator.Image(str(split / "Split" / "Split.1.iso"))
check(joined.read_file("media/A.txt") == (source / "media" / "A.txt").read_bytes(), "a file across the parts reads back the same")
joined.close()

import shutil
shutil.rmtree(folder, ignore_errors=True)
print(f"isonator_host: done, {failures} failed", flush=True)
sys.exit(1 if failures else 0)
