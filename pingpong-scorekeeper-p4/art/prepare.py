from __future__ import annotations

import hashlib
import json
from pathlib import Path
import subprocess
import sys

from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[1]
ART = ROOT / "art"
GENERATED = ART / "generated"
DIGITS = ART / "digits"
PETUI = Path.home() / ".claw-pet" / "authoring" / "petui"
FONT_CANDIDATES = [
    Path("/System/Library/Fonts/STHeiti Medium.ttc"),
    Path("/System/Library/Fonts/PingFang.ttc"),
    Path("/Library/Fonts/Arial Unicode.ttf"),
    Path("/System/Library/Fonts/Supplemental/Arial.ttf"),
]
DIGIT_FONT_CANDIDATES = [
    Path("/System/Library/Fonts/Supplemental/Arial Bold.ttf"),
    Path("/System/Library/Fonts/Helvetica.ttc"),
]

BG = "#0b1220"
SURFACE = "#131e2e"
ELEVATED = "#1b2a40"
BORDER = "#2a3b53"
TEXT = "#f4f7fb"
MUTED = "#91a2b8"
BLUE = "#4da3ff"
RED = "#ff5d6c"
GREEN = "#39d98a"
AMBER = "#ffc857"


def first_font(candidates: list[Path], size: int) -> ImageFont.FreeTypeFont:
    for path in candidates:
        if path.exists():
            return ImageFont.truetype(str(path), size)
    return ImageFont.load_default()


def rounded(draw: ImageDraw.ImageDraw, box: tuple[int, int, int, int], radius: int,
            fill: str, outline: str | None = None, width: int = 1) -> None:
    draw.rounded_rectangle(box, radius=radius, fill=fill, outline=outline, width=width)


def toolbar(draw: ImageDraw.ImageDraw) -> None:
    draw.rectangle((0, 396, 639, 479), fill=SURFACE)
    draw.line((0, 396, 639, 396), fill=BORDER, width=1)
    for index in range(6):
        x = 18 + index * 102
        rounded(draw, (x, 408, x + 93, 472), 10, ELEVATED, BORDER)


def topbar(draw: ImageDraw.ImageDraw) -> None:
    draw.rectangle((0, 0, 639, 59), fill=SURFACE)
    draw.line((0, 59, 639, 59), fill=BORDER, width=1)


def make_backgrounds() -> list[Path]:
    paths: list[Path] = []
    setup = Image.new("RGB", (640, 480), BG)
    draw = ImageDraw.Draw(setup)
    topbar(draw)
    rounded(draw, (24, 146, 307, 333), 16, SURFACE, BORDER)
    rounded(draw, (320, 146, 615, 333), 16, SURFACE, BORDER)
    rounded(draw, (456, 344, 615, 387), 12, GREEN)
    toolbar(draw)
    setup_path = ART / "setup_bg.png"
    setup.save(setup_path)
    paths.append(setup_path)

    match = Image.new("RGB", (640, 480), BG)
    draw = ImageDraw.Draw(match)
    topbar(draw)
    rounded(draw, (20, 102, 311, 371), 16, "#101d30", "#244a70")
    rounded(draw, (328, 102, 619, 371), 16, "#241824", "#703342")
    toolbar(draw)
    match_path = ART / "match_bg.png"
    match.save(match_path)
    paths.append(match_path)

    overlay = Image.new("RGB", (640, 480), "#080d16")
    draw = ImageDraw.Draw(overlay)
    rounded(draw, (104, 78, 535, 402), 22, SURFACE, BORDER, 2)
    overlay_path = ART / "overlay_bg.png"
    overlay.save(overlay_path)
    paths.append(overlay_path)

    ball = Image.new("RGBA", (24, 24), (0, 0, 0, 0))
    draw = ImageDraw.Draw(ball)
    draw.ellipse((2, 3, 22, 23), fill=(0, 0, 0, 90))
    draw.ellipse((1, 1, 21, 21), fill=TEXT, outline=MUTED, width=1)
    draw.ellipse((6, 5, 10, 9), fill="#ffffff")
    ball_path = ART / "ball.png"
    ball.save(ball_path)
    paths.append(ball_path)
    return paths


def make_digits() -> list[Path]:
    paths: list[Path] = []
    font = first_font(DIGIT_FONT_CANDIDATES, 82)
    for color_name, color in (("blue", BLUE), ("red", RED), ("white", TEXT)):
        for digit in range(10):
            image = Image.new("RGBA", (58, 96), (0, 0, 0, 0))
            draw = ImageDraw.Draw(image)
            draw.text((29, 49), str(digit), font=font, fill=color, anchor="mm")
            path = DIGITS / f"{color_name}_{digit}.png"
            image.save(path)
            paths.append(path)
    return paths


def sprite_name(path: Path) -> str:
    return path.stem


def build_assets() -> None:
    GENERATED.mkdir(parents=True, exist_ok=True)
    DIGITS.mkdir(parents=True, exist_ok=True)
    sources = make_backgrounds() + make_digits()
    entries: list[tuple[str, Path, Path]] = []
    for source in sources:
        name = sprite_name(source)
        binary = GENERATED / f"{name}.bin"
        subprocess.run([str(PETUI), "sprite", str(source), str(binary)], check=True)
        entries.append((name, source, binary))

    lines = ["#ifndef PINGPONG_ART_DATA_H", "#define PINGPONG_ART_DATA_H", ""]
    for name, _source, binary in entries:
        data = binary.read_bytes()
        lines.append(f"static const uint8_t art_{name}[] = {{")
        for offset in range(0, len(data), 20):
            lines.append("    " + ",".join(f"0x{byte:02x}" for byte in data[offset:offset + 20]) + ",")
        lines.append("};")
        lines.append(f"static const unsigned art_{name}_len = sizeof(art_{name});")
        lines.append("")
    lines.append("#endif")
    (ROOT / "art_data.h").write_text("\n".join(lines) + "\n", encoding="utf-8")


NODE_CAPTURE = r"""
const fs = require('fs');
const crypto = require('crypto');
const module = new WebAssembly.Module(fs.readFileSync(process.argv[1]));
const actions = JSON.parse(process.argv[2]);
const slots = new Array(8).fill(undefined);
let commands = [];
let instance;
const memoryText = (ptr, len) => Buffer.from(instance.exports.memory.buffer, ptr, len).toString('utf8');
const hachi = {
  canvas640() {},
  clock_read() { return 0; },
  text(x, y, px, rgb, ptr, len) { commands.push(['text', x, y, px, rgb, memoryText(ptr, len)]); },
  rect(x, y, w, h, rgb) { commands.push(['rect', x, y, w, h, rgb]); },
  sprite(x, y, w, h, ptr, len) {
    const data = Buffer.from(instance.exports.memory.buffer, ptr, len);
    commands.push(['sprite', x, y, w, h, crypto.createHash('sha256').update(data).digest('hex')]);
  },
  load(slot, fallback) { return slot >= 0 && slot < 8 && slots[slot] !== undefined ? slots[slot] : fallback; },
  save(slot, value) { if (slot >= 0 && slot < 8) slots[slot] = value; }
};
instance = new WebAssembly.Instance(module, {hachi});
const api = instance.exports;
api.hachi_init();
for (const action of actions) {
  if (action[0] === 'key') api.hachi_event(4, action[1], 0);
  if (action[0] === 'tap') { api.hachi_event(1, action[1], action[2]); api.hachi_event(3, action[1], action[2]); }
}
commands = [];
api.hachi_frame(33);
process.stdout.write(JSON.stringify(commands));
"""


def capture(wasm: Path, actions: list[list[int]]) -> list[list]:
    output = subprocess.check_output(
        ["node", "-e", NODE_CAPTURE, str(wasm), json.dumps(actions, separators=(",", ":"))],
        text=True,
    )
    return json.loads(output)


def render(commands: list[list], sprites: dict[str, Image.Image], destination: Path) -> None:
    image = Image.new("RGB", (640, 480), "#000000")
    draw = ImageDraw.Draw(image)
    fonts: dict[int, ImageFont.FreeTypeFont] = {}
    for command in commands:
        kind = command[0]
        if kind == "rect":
            x, y, width, height, rgb = command[1:]
            draw.rectangle((x, y, x + width - 1, y + height - 1), fill=f"#{rgb:06x}")
        elif kind == "sprite":
            x, y, _width, _height, digest = command[1:]
            image.paste(sprites[digest], (x, y), sprites[digest])
        elif kind == "text":
            x, y, size, rgb, value = command[1:]
            if size not in fonts:
                fonts[size] = first_font(FONT_CANDIDATES, size)
            draw.text((x, y), value, font=fonts[size], fill=f"#{rgb:06x}", anchor="lt")
    destination.parent.mkdir(parents=True, exist_ok=True)
    image.save(destination)


def build_previews() -> None:
    wasm = ROOT / "package" / "runtime" / "app.wasm"
    if not wasm.exists():
        raise SystemExit("先构建 WASM，再生成封面和预览")
    sprites: dict[str, Image.Image] = {}
    for binary in GENERATED.glob("*.bin"):
        candidates = [
            binary.with_suffix(".png"),
            DIGITS / f"{binary.stem}.png",
            ART / f"{binary.stem}.png",
        ]
        source = next(path for path in candidates if path.exists())
        image = Image.open(source)
        if image.mode != "RGBA":
            image = image.convert("RGBA")
        sprites[hashlib.sha256(binary.read_bytes()).hexdigest()] = image

    start = [["key", 5]]
    point_a = ["key", 5]
    point_b = ["key", 6]
    scenarios = {
        "setup": [],
        "playing": start + [point_a] * 4 + [point_b] * 2,
        "confirm": start + [point_a] * 11,
        "paused": start + [["key", 4], ["key", 5]],
        "over": start + [point_a] * 11 + [["key", 5]] + [point_a] * 11 + [["key", 5]],
    }
    for name, actions in scenarios.items():
        render(capture(wasm, actions), sprites, ART / f"preview-{name}.png")
    render(capture(wasm, scenarios["playing"]), sprites, ROOT / "package" / "pc" / "cover.png")


if __name__ == "__main__":
    mode = sys.argv[1] if len(sys.argv) > 1 else "assets"
    if mode == "assets":
        build_assets()
    elif mode == "previews":
        build_previews()
    else:
        raise SystemExit("用法：prepare.py assets | previews")
