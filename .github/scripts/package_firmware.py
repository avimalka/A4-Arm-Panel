"""Package the ESP32-S3 build into one flash image and release notes.

Reads offsets from PlatformIO's idedata.json and the flash mode already
written into the bootloader image, then merges the pieces with esptool.
"""

import json
import shutil
import subprocess
import sys
from pathlib import Path

ENV_NAME = "esp32-s3-n16r8"
BUILD_DIR = Path(".pio") / "build" / ENV_NAME
OUT_DIR = Path("dist")
MERGED_NAME = "A4_Arm_Panel-flash.bin"


def hex_offset(value):
    if isinstance(value, int):
        return f"0x{value:x}"
    text = str(value).strip().lower()
    base = 16 if text.startswith("0x") else 10
    return f"0x{int(text, base):x}"


def find_esptool():
    root = Path.home() / ".platformio" / "packages"
    candidates = []
    for pattern in ("tool-esptool/esptool", "tool-esptool/esptool.exe"):
        candidates.extend(root.glob(pattern))
    if not candidates:
        candidates = list(root.glob("tool-esptool*/esptool"))
        candidates.extend(root.glob("tool-esptool*/esptool.exe"))
    if not candidates:
        sys.exit("esptool was not found under ~/.platformio/packages")
    return candidates[0]


def image_field(esptool, image, label):
    info = subprocess.check_output(
        [str(esptool), "image-info", str(image)], text=True
    )
    prefix = label + ":"
    for line in info.splitlines():
        stripped = line.strip()
        if stripped.startswith(prefix):
            return stripped.split(":", 1)[1].strip()
    sys.exit(f"{image} image-info did not report {label}")


def main():
    idedata = BUILD_DIR / "idedata.json"
    if not idedata.is_file():
        sys.exit(
            "missing %s; run: pio run -e %s -t __idedata" % (idedata, ENV_NAME)
        )
    data = json.loads(idedata.read_text(encoding="utf-8"))
    OUT_DIR.mkdir(parents=True, exist_ok=True)

    pieces = []
    for image in data["extra"]["flash_images"]:
        source = Path(image["path"])
        destination = OUT_DIR / source.name
        shutil.copy2(source, destination)
        pieces.append((hex_offset(image["offset"]), destination))

    firmware = BUILD_DIR / "firmware.bin"
    shutil.copy2(firmware, OUT_DIR / "firmware.bin")
    pieces.append(
        (hex_offset(data["extra"]["application_offset"]), OUT_DIR / "firmware.bin")
    )
    pieces.sort(key=lambda item: int(item[0], 16))

    esptool = find_esptool()
    bootloader = OUT_DIR / "bootloader.bin"
    flash_mode = image_field(esptool, bootloader, "Flash mode").lower()
    flash_freq = image_field(esptool, bootloader, "Flash freq")
    flash_size = image_field(esptool, bootloader, "Flash size")

    merged = OUT_DIR / MERGED_NAME
    command = [
        str(esptool),
        "--chip",
        "esp32s3",
        "merge-bin",
        "--output",
        str(merged),
        "--flash-mode",
        flash_mode,
        "--flash-freq",
        flash_freq,
        "--flash-size",
        flash_size,
    ]
    for offset, path in pieces:
        command.extend([offset, str(path)])
    subprocess.check_call(command)

    piece_lines = "\n".join(f"{offset} {path.name}" for offset, path in pieces)
    notes = f"""Firmware for the ESP32-S3-DevKitC-1 N16R8.

Flash `{MERGED_NAME}` through the UART USB socket. Replace `COM5` with the port from `pio device list`.

```
esptool --chip esp32s3 --port COM5 --baud 460800 write-flash --flash-mode {flash_mode} --flash-freq {flash_freq} --flash-size {flash_size} 0x0 {MERGED_NAME}
```

The same image is also split at these offsets:

```
{piece_lines}
```

If the upload cannot connect, hold BOOT, tap RESET, and release BOOT.
"""
    (OUT_DIR / "NOTES.md").write_text(notes, encoding="utf-8", newline="\n")
    print(notes)


if __name__ == "__main__":
    main()
