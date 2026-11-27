"""Check an M2 Windows 11 800x600 guest frame, including its centered taskbar."""
import argparse
from pathlib import Path

from PIL import Image, ImageChops, ImageStat


def difference(frame, reference):
    return sum(ImageStat.Stat(ImageChops.difference(frame, reference)).mean) / 3


def complete(frame, reference):
    # The guest scanout starts in the upper left of the outer GOP framebuffer.
    if frame.width < 800 or frame.height < 600 or reference.size != (800, 600):
        return False
    frame = frame.crop((0, 0, 800, 600)).convert("RGB")
    reference = reference.convert("RGB")
    controls = {
        "Start": (307, 525, 326, 545),
        "Search": (333, 527, 469, 543),
        "Task view": (472, 525, 494, 545),
        "Notification area": (708, 525, 745, 546),
    }
    return (difference(frame.resize((96, 72)), reference.resize((96, 72))) < 20
            and all(difference(frame.crop(box), reference.crop(box)) < 8
                    for box in controls.values()))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("frame", type=Path)
    parser.add_argument("--reference", type=Path,
                        default=Path(__file__).with_name("explorer-four-vcpu.png"))
    args = parser.parse_args()
    with Image.open(args.frame) as frame, Image.open(args.reference) as reference:
        passed = complete(frame, reference)
    print("Complete taskbar" if passed else "Incomplete taskbar")
    raise SystemExit(0 if passed else 1)
