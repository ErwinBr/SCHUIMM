#!/usr/bin/env python3
"""Generates the ActorDemo's art (Python standard library only).

    python3 Applications/ActorDemo/Tools/generate_actor_demo_assets.py

Writes the PNG images into Applications/ActorDemo/Assets. Everything is drawn
procedurally, so the files are reproduced exactly. The JSON resources and scripts next to them
are written by hand and are not touched.

Walker (Actors/Walker/walker.png, 192 x 96): a small figure in 32 x 48 cells.
  row 0: idle_south (24x40, 24x42), idle_north (24x40, 24x42), idle_west (24x40, 24x42)
  row 1: wave_south (32x40, 32x44, 32x44): the arm makes the frames wider and taller.
The second idle frame of each direction is two pixels taller (breathing), so its pivot differs:
the feet stay on the ground point.

Lamp (Actors/Lamp/lamp_on.png, lamp_dim.png, 16 x 48 each): whole-image frames.

Mover (Actors/Mover/mover.png, 160 x 192): a walking figure in 32 x 64 cells; rows north, south,
east (west is east mirrored by the actor resource), columns idle, then four walking frames.

Mover actions (Actors/Mover/mover_actions.png, 160 x 64): the mover facing east pressing a
button: reaching forward over three frames, then back (columns 0..4). A separate image and
animation resource, so a local replacement of mover.png/mover.anim.json leaves it alone.

Courtyard (Rooms/Courtyard/*.png): a 960 x 540 background with a raised balcony, and props
(column, fountain, crate) and a chest object.

Fan (Rooms/Courtyard/fan.png, 240 x 56): a standing fan in 48 x 56 cells: column 0 at rest,
columns 1..4 the blades turning by 45 degrees per frame.

Cook (Actors/Cook/cook_1.png and cook_2.png, 96 x 256 each): the mover's build in white with a
toque, in 32 x 64 cells, drawn as one 192 x 256 sheet and split into two texture pages of its
spritesheet (cook.sprites.json): rows north, south, east (west is east mirrored), columns idle,
four walking frames and a talking frame (mouth open); row 3: four frames of stirring with a ladle
(east). Page 1 has the even columns (0, 2, 4) and page 2 the odd ones (1, 3, 5), so the walks,
the talking and the stirring change page with every drawing.

Kitchen (Rooms/Kitchen/*.png): a 640 x 360 background with a shelf at the left edge, a stove
with a soup pot and a radio. The dialogue panel (Interface/dialogue-panel.png) is a 616 x 144
panel for the conversation's replies.

Cursors (Interface/*.png): an arrow for walking and a cyan diamond for interaction.

Verb and inventory panels (Interface/*.png), item sprites (Items/*.png), and a stone
plaque for the courtyard. Item sprites also supply the pickup art and item cursors.

Door (Rooms/Shared/door.png, 160 x 64): a wooden door in 40 x 64 cells, closed in column 0 and
swinging open over columns 1..3 (the doorway behind it is dark).

Menus (Interface/menu-panel.png, 240 x 150): the panel of the main and pause menus.

Garden and hall (Rooms/Garden/background.png, Rooms/Hall/background.png, 640 x 360): a sky over a
lawn with a hedge, and a panelled wall over a tiled floor.

Street (Rooms/Street/*.png): the scenery layers of a 1280 x 440 room wider and taller than the
screen: a sky and mountains for the distance, the houses and plaza, a market stall, a diagonal
railing, a tree, a lamp post for the foreground, fog streaks, a frame fixed to the screen, a
waving flag (four 40 x 48 frames), an inn sign, an old sign, a pennant and a plank.
Puppet (Actors/Puppet/puppet_body.png 64 x 48 and puppet_face.png 32 x 16): the parts of a rigged
marionette, two texture pages of one spritesheet (puppet.sprites.json). The body page holds the
torso (20 x 26), the head (18 x 18, a blank face), an arm (6 x 18, the hand at its bottom) and
three leg drawings (18 x 16: standing and two strides). The face page holds the eyes (open and
wide), and three mouths (a smile, open, a frown). The rig (puppet.rig.json) places them; nothing
in the images is positioned for a particular pose.

Strider (Actors/Strider/strider.png, 160 x 192): the mover's drawing again, for the two striders
of the hall, whose walk clips differ in length and frame rate per direction (one keeps the walk's
phase when it turns, preserve_phase). A copy of its own, so a local replacement of mover.png
leaves it alone.

Orb (Items/Orb/orb_glow.png 96 x 24 and orb_flash.png 128 x 40): an animated inventory item. The
glow is four 24 x 24 frames of a pulsing halo; the flash four frames growing from 24 to 40 pixels
(their pivots at their centres keep the orb in place).

Busy cursor (Interface/busy.png, 72 x 18): a spinner of eight dots with one lit, turning by 90
degrees per frame; the frames alternate between 16 x 16 and 18 x 18 (the pivot is the centre).
"""

import math
import os
import struct
import zlib

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "Assets", "Actors")

TRANSPARENT = (0, 0, 0, 0)
OUTLINE = (30, 24, 40, 255)
SKIN = (240, 200, 160, 255)
HAIR = (90, 60, 40, 255)
SHIRT = (60, 120, 200, 255)
TROUSERS = (50, 50, 70, 255)
SHOE = (35, 30, 30, 255)
EYE = (20, 20, 30, 255)


class Canvas:
    def __init__(self, width, height):
        self.width = width
        self.height = height
        self.pixels = [[TRANSPARENT] * width for _ in range(height)]

    def rect(self, x, y, w, h, colour):
        for yy in range(max(0, y), min(self.height, y + h)):
            for xx in range(max(0, x), min(self.width, x + w)):
                self.pixels[yy][xx] = colour

    def outlined(self, x, y, w, h, colour):
        self.rect(x, y, w, h, OUTLINE)
        self.rect(x + 1, y + 1, w - 2, h - 2, colour)

    def columns(self, width, indices):
        """A canvas of the given `width`-pixel columns, side by side in that order."""
        part = Canvas(width * len(indices), self.height)
        part.pixels = [sum((row[i * width:(i + 1) * width] for i in indices), []) for row in self.pixels]
        return part

    def png(self):
        raw = b"".join(b"\x00" + bytes(c for p in row for c in p) for row in self.pixels)

        def chunk(kind, data):
            body = kind + data
            return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)

        header = struct.pack(">IIBBBBB", self.width, self.height, 8, 6, 0, 0, 0)
        return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")


def figure(canvas, ox, oy, height, facing, arm=None):
    """A figure whose feet are at the bottom of a 24-pixel-wide frame of `height` at (ox, oy)."""
    bottom = oy + height
    stretch = height - 40  # 0 or 2: the torso gets longer.
    # Legs and shoes.
    canvas.outlined(ox + 6, bottom - 12, 5, 12, TROUSERS)
    canvas.outlined(ox + 13, bottom - 12, 5, 12, TROUSERS)
    canvas.rect(ox + 6, bottom - 3, 5, 3, SHOE)
    canvas.rect(ox + 13, bottom - 3, 5, 3, SHOE)
    # Torso.
    torso_top = bottom - 27 - stretch
    canvas.outlined(ox + 4, torso_top, 16, 16 + stretch, SHIRT)
    # Head.
    head_top = torso_top - 13
    canvas.outlined(ox + 5, head_top, 14, 14, SKIN)
    if facing == "south":
        canvas.rect(ox + 6, head_top + 1, 12, 3, HAIR)
        canvas.rect(ox + 8, head_top + 6, 2, 2, EYE)
        canvas.rect(ox + 14, head_top + 6, 2, 2, EYE)
    elif facing == "north":
        canvas.rect(ox + 6, head_top + 1, 12, 11, HAIR)
    elif facing == "west":
        canvas.rect(ox + 9, head_top + 1, 9, 6, HAIR)
        canvas.rect(ox + 7, head_top + 6, 2, 2, EYE)
        canvas.rect(ox + 3, head_top + 8, 3, 2, SKIN)  # Nose: points west.
    # Arms.
    if arm is None:
        canvas.outlined(ox + 1, torso_top + 2, 4, 12, SHIRT)
        canvas.outlined(ox + 19, torso_top + 2, 4, 12, SHIRT)
    else:
        canvas.outlined(ox + 1, torso_top + 2, 4, 12, SHIRT)
        # Raised arm on the figure's left (screen right), reaching up to `arm` pixels above the torso.
        canvas.outlined(ox + 19, torso_top - arm, 5, arm + 6, SHIRT)
        canvas.outlined(ox + 23, torso_top - arm - 2, 7, 6, SKIN)


def walker():
    canvas = Canvas(192, 96)
    for column, facing in enumerate(["south", "north", "west"]):
        figure(canvas, column * 64, 48 - 40, 40, facing)
        figure(canvas, column * 64 + 32, 48 - 42, 42, facing)
    # Wave: 32 wide; the frame is 40, 44 and 44 high, the figure always 40 high at its bottom.
    for index, (height, arm) in enumerate([(40, 2), (44, 6), (44, 9)]):
        frame_top = 48 + 48 - height
        figure(canvas, index * 32, frame_top + height - 40, 40, "south", arm=arm)
    return canvas


def lamp(bright):
    canvas = Canvas(16, 48)
    glow = (255, 230, 120, 255) if bright else (150, 120, 60, 255)
    canvas.outlined(6, 14, 4, 30, (80, 80, 90, 255))  # Pole.
    canvas.outlined(3, 44, 10, 4, (60, 60, 70, 255))  # Foot.
    canvas.outlined(1, 0, 14, 15, glow)  # Shade.
    if bright:
        canvas.rect(4, 3, 8, 8, (255, 250, 210, 255))
    return canvas


COAT = (170, 70, 60, 255)
COAT_DARK = (130, 50, 45, 255)
BOOT = (60, 40, 30, 255)


def mover_figure(canvas, ox, oy, facing, phase, coat=None, coat_dark=None, hair=None):
    """A 32 x 64 cell; the feet touch the cell's bottom edge. phase: None (standing) or 0..3.
    The colours default to the mover's; the cook passes its own."""
    COAT = coat or globals()["COAT"]
    COAT_DARK = coat_dark or globals()["COAT_DARK"]
    HAIR = hair or globals()["HAIR"]
    bottom = oy + 64
    swing = [0, 3, 0, -3][phase] if phase is not None else 0
    lift = [0, 2, 0, 2][phase] if phase is not None else 0
    if facing == "east":
        # Side view: legs swing forward and back.
        canvas.outlined(ox + 12 + swing, bottom - 20, 6, 20 - (lift if swing > 0 else 0), TROUSERS)
        canvas.outlined(ox + 14 - swing, bottom - 20, 6, 20 - (lift if swing < 0 else 0), TROUSERS)
        canvas.outlined(ox + 9, bottom - 44, 15, 26, COAT)
        canvas.outlined(ox + 10, bottom - 58, 13, 14, SKIN)
        canvas.rect(ox + 10, bottom - 57, 9, 5, HAIR)
        canvas.rect(ox + 19, bottom - 52, 2, 2, EYE)
        canvas.rect(ox + 23, bottom - 49, 3, 2, SKIN)  # Nose: east.
        canvas.outlined(ox + 14 - swing, bottom - 40, 5, 16, COAT_DARK)  # Arm.
    else:
        left = lift if phase in (1,) else 0
        right = lift if phase in (3,) else 0
        canvas.outlined(ox + 9, bottom - 20, 6, 20 - left, TROUSERS)
        canvas.outlined(ox + 17, bottom - 20, 6, 20 - right, TROUSERS)
        canvas.outlined(ox + 6, bottom - 44, 20, 26, COAT)
        canvas.outlined(ox + 9, bottom - 58, 14, 14, SKIN)
        if facing == "south":
            canvas.rect(ox + 10, bottom - 57, 12, 4, HAIR)
            canvas.rect(ox + 12, bottom - 52, 2, 2, EYE)
            canvas.rect(ox + 18, bottom - 52, 2, 2, EYE)
            canvas.rect(ox + 15, bottom - 38, 2, 16, COAT_DARK)  # Buttons line.
        else:
            canvas.rect(ox + 10, bottom - 57, 12, 12, HAIR)
        canvas.outlined(ox + 3, bottom - 42 + (swing if facing == "south" else -swing), 4, 15, COAT_DARK)
        canvas.outlined(ox + 25, bottom - 42 - (swing if facing == "south" else -swing), 4, 15, COAT_DARK)


def mover():
    canvas = Canvas(160, 192)
    for row, facing in enumerate(["north", "south", "east"]):
        mover_figure(canvas, 0, row * 64, facing, None)
        for phase in range(4):
            mover_figure(canvas, (phase + 1) * 32, row * 64, facing, phase)
    return canvas


def mover_actions():
    canvas = Canvas(160, 64)
    for column, reach in enumerate([0, 4, 9, 4, 0]):
        ox = column * 32
        mover_figure(canvas, ox, 0, "east", None)
        # The arm reaches forward (east) at shoulder height, then back.
        canvas.outlined(ox + 16, 64 - 40, 6 + reach, 5, COAT_DARK)
        canvas.outlined(ox + 20 + reach, 64 - 41, 5, 6, SKIN)
    return canvas


APRON = (238, 236, 228, 255)
APRON_DARK = (196, 192, 182, 255)
MOUSTACHE = (70, 45, 30, 255)
MOUTH = (110, 30, 30, 255)
LADLE = (160, 165, 175, 255)


def cook_figure(canvas, ox, oy, facing, phase=None, mouth=False, stir=None):
    """The cook in a 32 x 64 cell: the mover's build in white, with a toque and a moustache.
    mouth: the mouth open (the second talking frame). stir: None, or the ladle's step 0..3."""
    bottom = oy + 64
    mover_figure(canvas, ox, oy, facing, phase, coat=APRON, coat_dark=APRON_DARK, hair=MOUSTACHE)
    # The toque stands on the head; the figure's top is 6 pixels below the cell's top.
    if facing == "east":
        canvas.outlined(ox + 10, bottom - 64, 13, 8, APRON)
        canvas.rect(ox + 19, bottom - 49, 5, 2, MOUSTACHE)
        if mouth:
            canvas.rect(ox + 20, bottom - 47, 3, 2, MOUTH)
    elif facing == "south":
        canvas.outlined(ox + 9, bottom - 64, 14, 8, APRON)
        canvas.rect(ox + 12, bottom - 49, 8, 2, MOUSTACHE)
        if mouth:
            canvas.rect(ox + 14, bottom - 47, 4, 3, MOUTH)
    else:
        canvas.outlined(ox + 9, bottom - 64, 14, 8, APRON)
    if stir is not None:
        # Both hands on a ladle that circles in front of the cook (east).
        dx, dy = [(0, 0), (3, -2), (6, 0), (3, 2)][stir]
        canvas.outlined(ox + 20 + dx, bottom - 40 + dy, 3, 18, LADLE)
        canvas.outlined(ox + 18 + dx, bottom - 40 + dy, 6, 4, SKIN)


def cook():
    """Rows north, south, east; columns idle, walk 0..3, talking (mouth open). Row 3: stirring."""
    canvas = Canvas(192, 256)
    for row, facing in enumerate(["north", "south", "east"]):
        cook_figure(canvas, 0, row * 64, facing)
        for phase in range(4):
            cook_figure(canvas, (phase + 1) * 32, row * 64, facing, phase)
        cook_figure(canvas, 160, row * 64, facing, mouth=facing != "north")
    for step in range(4):
        cook_figure(canvas, step * 32, 192, "east", stir=step)
    return canvas


TILE = (196, 206, 200, 255)
WOOD = (150, 100, 60, 255)
IRON = (70, 72, 80, 255)


def kitchen_background():
    random = Random(777)
    canvas = Canvas(640, 360)
    canvas.rect(0, 0, 640, 190, TILE)
    for y in range(0, 190, 14):  # Wall tiles.
        for x in range(0, 640, 14):
            canvas.rect(x + 1, y + 1, 12, 12, shade(TILE, random.range(-10, 8)))
    canvas.outlined(250, 40, 110, 80, (110, 150, 190, 255))  # Window.
    canvas.rect(304, 42, 2, 76, (60, 80, 100, 255))
    canvas.rect(252, 80, 106, 2, (60, 80, 100, 255))
    canvas.outlined(0, 112, 120, 8, WOOD)  # Shelf for the radio, at the left edge.
    for x in (8, 104):
        canvas.rect(x, 120, 6, 12, shade(WOOD, -30))
    floor = (120, 84, 60, 255)
    canvas.rect(0, 190, 640, 170, floor)
    for y in range(190, 360, 20):  # Floor boards.
        canvas.rect(0, y, 640, 1, shade(floor, -30))
        offset = (y // 20) % 3 * 50
        for x in range(offset, 640, 150):
            canvas.rect(x, y, 1, 20, shade(floor, -30))
    canvas.outlined(150, 150, 70, 46, WOOD)  # A cupboard against the wall.
    canvas.rect(184, 154, 2, 38, shade(WOOD, -30))
    return canvas


def stove():
    canvas = Canvas(96, 92)
    canvas.outlined(0, 26, 96, 66, IRON)
    canvas.rect(6, 34, 84, 3, shade(IRON, 30))
    canvas.outlined(14, 50, 68, 34, shade(IRON, -20))  # Oven door.
    canvas.rect(40, 54, 16, 3, (200, 200, 210, 255))
    # The soup pot on the hob, with steam.
    canvas.outlined(26, 4, 44, 24, (120, 125, 135, 255))
    canvas.rect(28, 6, 40, 4, (190, 160, 90, 255))
    canvas.outlined(20, 10, 7, 4, (120, 125, 135, 255))
    canvas.outlined(69, 10, 7, 4, (120, 125, 135, 255))
    return canvas


def radio():
    canvas = Canvas(44, 30)
    canvas.outlined(0, 4, 44, 26, (120, 70, 40, 255))
    canvas.outlined(4, 8, 22, 18, (210, 190, 140, 255))  # Speaker cloth.
    for y in range(10, 25, 3):
        canvas.rect(6, y, 18, 1, (160, 140, 100, 255))
    canvas.outlined(30, 9, 9, 9, CREAM)  # Dial.
    canvas.outlined(30, 20, 9, 6, BRASS)
    canvas.rect(8, 0, 2, 5, IRON)  # Aerial.
    return canvas


def dialogue_panel():
    return panel(616, 144)


FAN_METAL = (150, 155, 165, 255)
FAN_BLADE = (200, 215, 230, 255)


def fan_frame(canvas, ox, angle):
    """A standing fan in a 48 x 56 cell; its foot touches the cell's bottom edge."""
    canvas.outlined(ox + 14, 52, 20, 4, FAN_METAL)  # Foot.
    canvas.outlined(ox + 22, 26, 4, 27, FAN_METAL)  # Pole.
    centre_x, centre_y = ox + 24, 18
    # Four blades: dots along two perpendicular lines at `angle` (multiples of 45 degrees).
    directions = {0: [(1, 0), (0, 1)], 45: [(1, 1), (1, -1)]}[angle % 90]
    for dx, dy in directions:
        for sign in (1, -1):
            for step in range(3, 15):
                x = centre_x + sign * dx * step * (10 if dx and dy else 14) // 14
                y = centre_y + sign * dy * step * (10 if dx and dy else 14) // 14
                canvas.rect(x - 2, y - 2, 4, 4, FAN_BLADE)
    canvas.outlined(centre_x - 3, centre_y - 3, 7, 7, (90, 95, 110, 255))  # Hub.
    # Cage ring.
    for i in range(48):
        a = i * 2 * math.pi / 48
        canvas.rect(int(centre_x + 17 * math.cos(a)) - 1, int(centre_y + 17 * math.sin(a)) - 1, 2, 2, (110, 115, 125, 255))


def fan():
    canvas = Canvas(240, 56)
    for column, angle in enumerate([0, 0, 45, 90, 135]):
        fan_frame(canvas, column * 48, angle)
    return canvas


class Random:
    def __init__(self, seed):
        self.state = seed & 0xFFFFFFFF

    def next(self):
        x = self.state
        x ^= (x << 13) & 0xFFFFFFFF
        x ^= x >> 17
        x ^= (x << 5) & 0xFFFFFFFF
        self.state = x
        return x

    def range(self, low, high):
        return low + self.next() % (high - low + 1)


def shade(colour, amount):
    r, g, b, a = colour
    return (max(0, min(255, r + amount)), max(0, min(255, g + amount)), max(0, min(255, b + amount)), a)


def courtyard_background():
    random = Random(4242)
    canvas = Canvas(960, 540)
    wall = (150, 120, 100, 255)
    canvas.rect(0, 0, 960, 230, wall)
    for y in range(0, 230, 16):  # Brick courses.
        offset = 0 if (y // 16) % 2 == 0 else 16
        for x in range(-offset, 960, 32):
            canvas.rect(x + 1, y + 1, 30, 14, shade(wall, random.range(-12, 12)))
    for x in (90, 570):
        canvas.outlined(x, 60, 70, 90, (60, 80, 110, 255))
        canvas.rect(x + 34, 62, 2, 86, (40, 50, 70, 255))
    # The middle window is picked by a polygon matching its chamfered upper corners.
    for y in range(90):
        inset = max(0, 8 - y)
        outer = OUTLINE
        glass = (60, 80, 110, 255)
        canvas.rect(330 + inset, 60 + y, 70 - 2 * inset, 1, outer)
        if 2 <= y < 88:
            canvas.rect(332 + inset, 60 + y, 66 - 2 * inset, 1, glass)
    canvas.rect(364, 62, 2, 86, (40, 50, 70, 255))
    # Balcony (its own walkable area, x 700..900, y 120..190): a platform with a railing.
    canvas.outlined(690, 110, 220, 90, (120, 100, 90, 255))
    canvas.rect(692, 112, 216, 6, (180, 160, 140, 255))
    for x in range(700, 905, 20):
        canvas.rect(x, 190, 4, 40, (70, 60, 55, 255))
    canvas.rect(690, 226, 220, 6, (70, 60, 55, 255))
    floor = (175, 165, 140, 255)
    canvas.rect(0, 230, 960, 310, floor)
    for y in range(230, 540, 30):
        for x in range(0, 960, 30):
            canvas.rect(x + 1, y + 1, 28, 28, shade(floor, random.range(-14, 10)))
    # Unwalkable flower beds (outside the walkable areas): right of the corridor, along the bottom.
    for (x, y, w, h) in [(210, 232, 380, 64), (0, 524, 960, 16)]:
        canvas.rect(x, y, w, h, (70, 110, 50, 255))
        for _ in range(w * h // 60):
            canvas.rect(x + random.range(0, w - 3), y + random.range(0, h - 3), 3, 3, (200, random.range(60, 200), 80, 255))
    # These plates are painted onto the floor. The clickable rectangle can move between them.
    for x in (260, 370):
        canvas.outlined(x - 15, 453, 30, 20, (70, 115, 115, 255))
        canvas.outlined(x - 11, 457, 22, 12, (90, 145, 145, 255))
        canvas.rect(x - 5, 461, 10, 4, (190, 220, 200, 255))
    return canvas


def column():
    canvas = Canvas(28, 130)
    canvas.outlined(0, 0, 28, 12, (200, 195, 185, 255))
    canvas.outlined(4, 10, 20, 108, (220, 215, 205, 255))
    for x in (8, 13, 18):
        canvas.rect(x, 14, 2, 100, (190, 185, 175, 255))
    canvas.outlined(0, 116, 28, 14, (200, 195, 185, 255))
    return canvas


def fountain():
    canvas = Canvas(150, 100)
    canvas.outlined(0, 50, 150, 50, (140, 140, 150, 255))
    canvas.rect(6, 54, 138, 20, (90, 140, 200, 255))
    canvas.outlined(62, 10, 26, 46, (160, 160, 170, 255))
    canvas.outlined(52, 0, 46, 14, (150, 150, 160, 255))
    for x in (60, 75, 88):
        canvas.rect(x, 14, 2, 36, (160, 200, 240, 255))
    return canvas


def crate():
    canvas = Canvas(40, 38)
    canvas.outlined(0, 0, 40, 38, (150, 110, 60, 255))
    canvas.rect(3, 3, 34, 4, (120, 85, 45, 255))
    canvas.rect(3, 31, 34, 4, (120, 85, 45, 255))
    for i in range(32):
        canvas.rect(4 + i, 4 + i * 30 // 32, 2, 2, (110, 80, 40, 255))
    return canvas


def chest():
    canvas = Canvas(36, 28)
    canvas.outlined(0, 8, 36, 20, (120, 70, 30, 255))
    canvas.outlined(0, 0, 36, 10, (140, 85, 40, 255))
    canvas.rect(15, 8, 6, 8, (230, 200, 60, 255))
    return canvas


def default_cursor():
    rows = [
        "............",
        ".#..........",
        ".##.........",
        ".#+#........",
        ".#++#.......",
        ".#+++#......",
        ".#++++#.....",
        ".#+++++#....",
        ".#++++++#...",
        ".#++++####..",
        ".#++#+#.....",
        ".#+#.#++#...",
        ".##..#++#...",
        ".#....##....",
    ]
    palette = {"#": OUTLINE, "+": (250, 232, 170, 255)}
    canvas = Canvas(len(rows[0]), len(rows))
    for y, row in enumerate(rows):
        for x, mark in enumerate(row):
            canvas.pixels[y][x] = palette.get(mark, TRANSPARENT)
    return canvas


def interaction_cursor():
    canvas = Canvas(15, 15)
    edge = (115, 235, 218, 255)
    for y in range(15):
        for x in range(15):
            radius = abs(x - 7) + abs(y - 7)
            if radius in (5, 7):
                canvas.pixels[y][x] = OUTLINE
            elif radius == 6 or radius == 0:
                canvas.pixels[y][x] = edge
    return canvas


INK = (28, 31, 40, 255)
PANEL = (45, 49, 62, 255)
BUTTON = (64, 71, 86, 255)
BRASS = (189, 139, 70, 255)
GOLD = (246, 202, 116, 255)
CREAM = (249, 231, 191, 255)
TEAL = (122, 219, 199, 255)
CORD = (167, 114, 69, 255)

GLYPHS = {
    "A": (2, 5, 7, 5, 5), "B": (6, 5, 6, 5, 6), "C": (3, 4, 4, 4, 3),
    "D": (6, 5, 5, 5, 6), "E": (7, 4, 6, 4, 7), "G": (3, 4, 5, 5, 3),
    "I": (7, 2, 2, 2, 7), "K": (5, 5, 6, 5, 5), "L": (4, 4, 4, 4, 7),
    "N": (5, 7, 7, 7, 5), "O": (2, 5, 5, 5, 2), "P": (6, 5, 6, 4, 4),
    "R": (6, 5, 6, 5, 5), "S": (3, 4, 2, 1, 6), "T": (7, 2, 2, 2, 2),
    "U": (5, 5, 5, 5, 7), "V": (5, 5, 5, 5, 2), "W": (5, 5, 7, 7, 5),
    "Y": (5, 5, 2, 2, 2), " ": (0, 0, 0, 0, 0),
}


def lettering(canvas, text, x, y, colour, scale=1):
    for index, letter in enumerate(text):
        for row, bits in enumerate(GLYPHS[letter]):
            for column in range(3):
                if bits & (4 >> column):
                    canvas.rect(x + (4 * index + column) * scale,
                                y + row * scale, scale, scale, colour)


def panel(width, height):
    canvas = Canvas(width, height)
    canvas.rect(3, 0, width - 6, height, INK)
    canvas.rect(0, 3, width, height - 6, INK)
    canvas.rect(4, 2, width - 8, height - 4, BRASS)
    canvas.rect(2, 4, width - 4, height - 8, BRASS)
    canvas.rect(4, 4, width - 8, height - 8, PANEL)
    return canvas


def ui_button(label):
    canvas = Canvas(42, 22)
    canvas.rect(0, 0, 42, 22, INK)
    canvas.rect(1, 1, 40, 19, BUTTON)
    canvas.rect(2, 2, 38, 1, BRASS)
    lettering(canvas, label, (43 - len(label) * 8) // 2, 6, CREAM, 2)
    return canvas


def inventory_panel():
    canvas = panel(246, 124)
    lettering(canvas, "INVENTORY", 18, 13, GOLD, 2)
    canvas.rect(15, 32, 216, 52, INK)
    for x in (36, 90, 144, 198):
        canvas.rect(x - 13, 49, 26, 26, PANEL)
    return canvas


def tray_lip():
    canvas = Canvas(214, 7)
    for x in (0, 54, 108, 162):
        canvas.rect(x, 0, 42, 7, INK)
        canvas.rect(x, 1, 42, 1, BRASS)
    return canvas


def status_light():
    canvas = Canvas(16, 10)
    for x, glass in ((0, TEAL), (8, (65, 105, 106, 255))):
        canvas.outlined(x, 1, 8, 8, glass)
        canvas.rect(x + 2, 3, 2, 2, CREAM if x == 0 else TEAL)
    return canvas


def key_sprite(tethered=False):
    canvas = Canvas(24, 24)
    if tethered:
        canvas.outlined(3, 6, 16, 17, CORD)
        canvas.rect(6, 8, 10, 12, TRANSPARENT)
        canvas.rect(5, 19, 11, 2, GOLD)
    canvas.outlined(4, 7, 8, 8, GOLD)
    canvas.rect(6, 9, 3, 3, INK)
    canvas.outlined(11, 9, 12, 5, BRASS)
    canvas.rect(11, 10, 10, 1, GOLD)
    canvas.rect(18, 13, 2, 3, GOLD)
    canvas.rect(21, 13, 2, 3, BRASS)
    return canvas


def cord_sprite():
    canvas = Canvas(24, 24)
    canvas.outlined(3, 5, 18, 14, CORD)
    canvas.rect(5, 7, 14, 2, GOLD)
    canvas.rect(6, 10, 12, 4, INK)
    canvas.rect(5, 15, 14, 2, GOLD)
    canvas.rect(10, 18, 2, 5, CORD)
    canvas.rect(8, 21, 4, 2, BRASS)
    return canvas


def coins_sprite():
    canvas = Canvas(24, 24)
    for x, y in ((2, 12), (4, 8), (11, 10), (11, 6)):
        canvas.outlined(x, y, 11, 7, BRASS)
        canvas.rect(x + 2, y + 1, 7, 2, GOLD)
    return canvas


def plaque():
    canvas = Canvas(44, 19)
    canvas.outlined(0, 0, 44, 19, (165, 155, 142, 255))
    lettering(canvas, "COURTYARD", 5, 7, INK)
    return canvas


DOOR_WOOD = (122, 78, 46, 255)
DOORWAY = (24, 20, 26, 255)


def door():
    canvas = Canvas(160, 64)
    for column, opening in enumerate([0, 10, 20, 30]):
        ox = column * 40
        canvas.outlined(ox + 2, 0, 36, 64, shade(DOOR_WOOD, -40))  # Frame.
        canvas.rect(ox + 5, 3, 30, 61, DOORWAY)
        width = 30 - opening  # The leaf swings inwards: narrower as it opens.
        if width > 0:
            canvas.outlined(ox + 5, 3, width, 61, DOOR_WOOD)
            for y in (14, 36):
                if width > 6:
                    canvas.rect(ox + 8, y, width - 6, 1, shade(DOOR_WOOD, -30))
            if width > 6:
                canvas.rect(ox + 5 + width - 6, 34, 3, 3, GOLD)
    return canvas


def garden_background():
    random = Random(99)
    canvas = Canvas(640, 360)
    sky = (140, 199, 242, 255)
    canvas.rect(0, 0, 640, 170, sky)
    for y in range(0, 170, 10):
        canvas.rect(0, y, 640, 10, shade(sky, -y // 10))
    hedge = (60, 120, 70, 255)
    canvas.rect(0, 130, 640, 40, hedge)
    for x in range(0, 640, 16):
        canvas.rect(x, 124 + random.range(0, 6), 16, 10, shade(hedge, random.range(-12, 12)))
    lawn = (89, 158, 77, 255)
    canvas.rect(0, 170, 640, 190, lawn)
    for _ in range(400):
        canvas.rect(random.range(0, 637), random.range(172, 357), 2, 3, shade(lawn, random.range(-25, 20)))
    return canvas


def hall_background():
    canvas = Canvas(640, 360)
    wall = (115, 89, 77, 255)
    canvas.rect(0, 0, 640, 180, wall)
    for x in range(0, 640, 80):  # Panels.
        canvas.rect(x + 6, 40, 68, 110, shade(wall, 12))
        canvas.rect(x + 10, 44, 60, 102, wall)
    canvas.rect(0, 172, 640, 8, shade(wall, -40))
    floor = (153, 128, 97, 255)
    canvas.rect(0, 180, 640, 180, floor)
    for y in range(180, 360, 30):
        for x in range(((y - 180) // 30) % 2 * 30, 640, 60):
            canvas.rect(x, y, 30, 30, shade(floor, -18))
    return canvas


# The street (Rooms/Street/*.png): a 1280 x 440 room seen through scenery layers. Each image is
# one layer or object of Rooms/Street.room.json; transparent pixels let the layers behind show.
STREET_SKY = (120, 160, 214, 255)
STONE = (168, 150, 128, 255)
PLASTER = (206, 182, 150, 255)
ROOF = (128, 70, 58, 255)
LEAF = (64, 122, 70, 255)
BARK = (96, 66, 44, 255)


def street_sky():
    random = Random(2024)
    canvas = Canvas(900, 520)
    for y in range(0, 520, 8):  # Darker above, paler towards the horizon.
        canvas.rect(0, y, 900, 8, shade(STREET_SKY, y // 8 - 30))
    for (x, y) in [(120, 70), (430, 40), (700, 110)]:  # Clouds.
        for _ in range(14):
            w = random.range(30, 70)
            canvas.rect(x + random.range(0, 90), y + random.range(0, 24), w, 12, (236, 240, 246, 255))
    canvas.rect(610, 60, 36, 36, (250, 226, 150, 255))  # The sun.
    canvas.rect(616, 54, 24, 48, (250, 226, 150, 255))
    canvas.rect(604, 66, 48, 24, (250, 226, 150, 255))
    return canvas


def street_mountains():
    canvas = Canvas(1100, 300)
    peaks = [(0, 150), (160, 40), (300, 130), (430, 20), (600, 140), (760, 60), (900, 150), (1100, 70)]
    for x in range(1100):
        for (x0, y0), (x1, y1) in zip(peaks, peaks[1:]):
            if x0 <= x < x1:
                top = y0 + (y1 - y0) * (x - x0) // (x1 - x0)
        canvas.rect(x, top, 1, 300 - top, (98, 112, 140, 255))
        if top < 70:  # Snow on the highest peaks.
            canvas.rect(x, top, 1, 70 - top, (236, 240, 248, 255))
    return canvas


def street_main():
    random = Random(77)
    canvas = Canvas(1280, 500)  # The plaza runs on below the room, seen when zoomed out.
    # Houses along the back of the plaza; above their roofs the image is transparent.
    houses = [(0, 90, 210), (210, 120, 170), (380, 70, 240), (620, 110, 200), (820, 90, 260), (1080, 110, 200)]
    for index, (x, top, width) in enumerate(houses):
        wall = shade(PLASTER, (index % 3) * 14 - 14)
        canvas.rect(x, top, width, 200 - top, wall)
        for step in range(24):  # A gable roof.
            canvas.rect(x + step * width // 48, top - step * 2, width - step * width // 24, 2, ROOF)
        for wx in range(x + 24, x + width - 40, 56):
            for wy in range(top + 24, 160, 56):
                canvas.outlined(wx, wy, 26, 34, (70, 90, 120, 255))
                canvas.rect(wx + 12, wy + 1, 2, 32, (50, 62, 80, 255))
    canvas.rect(0, 190, 1280, 10, shade(STONE, -40))
    # The plaza: cobbles from the houses to the front.
    canvas.rect(0, 200, 1280, 300, STONE)
    for y in range(200, 500, 14):
        offset = 0 if (y // 14) % 2 == 0 else 10
        for x in range(-offset, 1280, 20):
            canvas.rect(x + 1, y + 1, 18, 12, shade(STONE, random.range(-16, 10)))
    return canvas


def market_stall():
    # A counter seen from the front-left: its front runs level, its side runs back to the right.
    canvas = Canvas(220, 140)
    for x in range(20, 160):  # The front of the counter.
        canvas.rect(x, 70, 1, 70, WOOD if x % 20 else shade(WOOD, -40))
    for x in range(160, 220):  # The side, running back (up) to the right.
        rise = (x - 160)
        canvas.rect(x, 70 - rise, 1, 70, shade(WOOD, -24) if x % 12 else shade(WOOD, -50))
    canvas.rect(16, 62, 148, 10, shade(WOOD, 30))  # The counter top.
    for x in range(160, 220):
        rise = (x - 160)
        canvas.rect(x, 62 - rise, 1, 10, shade(WOOD, 18))
    for (x, colour) in [(30, (220, 70, 60, 255)), (60, (240, 180, 60, 255)), (92, (120, 190, 80, 255)), (126, (220, 120, 40, 255))]:
        canvas.rect(x, 50, 22, 14, colour)  # Fruit crates on the counter.
        canvas.rect(x, 50, 22, 2, OUTLINE)
    canvas.rect(14, 0, 156, 14, (190, 60, 60, 255))  # The awning, on two poles.
    for x in range(14, 170, 26):
        canvas.rect(x, 0, 13, 14, (240, 236, 228, 255))
    canvas.rect(18, 14, 4, 50, IRON)
    canvas.rect(160, 14, 4, 50, IRON)
    return canvas


def railing():
    # A low fence running diagonally: from (0, 0) at the back to (200, 100) at the front.
    canvas = Canvas(210, 150)
    for x in range(0, 205, 25):  # Posts.
        base = 40 + x // 2
        canvas.rect(x, base - 40, 5, 42, IRON)
    for x in range(0, 205):  # Two rails.
        base = 40 + x // 2
        canvas.rect(x, base - 38, 1, 3, shade(IRON, 30))
        canvas.rect(x, base - 18, 1, 3, shade(IRON, 30))
    return canvas


def street_tree():
    random = Random(5)
    canvas = Canvas(120, 220)
    canvas.rect(52, 110, 16, 110, BARK)
    canvas.rect(56, 110, 4, 110, shade(BARK, 20))
    for _ in range(90):  # The crown.
        x = random.range(8, 96)
        y = random.range(6, 110)
        if (x - 52) ** 2 + (y - 60) ** 2 < 52 ** 2:
            canvas.rect(x, y, 14, 12, shade(LEAF, random.range(-25, 25)))
    return canvas


def lamp_post():
    # A post close to the viewer: tall, dark, with a lantern at the top.
    canvas = Canvas(48, 560)
    canvas.rect(18, 40, 12, 520, (40, 42, 50, 255))
    canvas.rect(21, 40, 3, 520, (70, 72, 82, 255))
    canvas.rect(8, 10, 32, 34, (40, 42, 50, 255))
    canvas.rect(12, 14, 24, 26, (250, 220, 140, 255))
    canvas.rect(14, 0, 20, 10, (40, 42, 50, 255))
    return canvas


def street_fog():
    random = Random(31)
    canvas = Canvas(1280, 140)
    for _ in range(260):  # Soft white streaks; the layer's opacity and tint make them fog.
        w = random.range(40, 160)
        canvas.rect(random.range(-40, 1260), random.range(10, 130), w, random.range(4, 12), (255, 255, 255, 255))
    return canvas


def street_frame():
    # Fixed to the screen (parallax 0, zoom factor 0): dark corners around a transparent middle.
    canvas = Canvas(640, 360)
    edge = (16, 14, 20, 255)
    canvas.rect(0, 0, 640, 6, edge)
    canvas.rect(0, 354, 640, 6, edge)
    canvas.rect(0, 0, 6, 360, edge)
    canvas.rect(634, 0, 6, 360, edge)
    for step in range(24):  # Rounded corners.
        inset = 24 - int(math.sqrt(24 * 24 - (24 - step) ** 2))
        for (x, y) in [(6, 6 + step), (634 - inset, 6 + step), (6, 353 - step), (634 - inset, 353 - step)]:
            canvas.rect(x, y, inset, 1, edge)
    return canvas


def street_flag():
    # Four frames of a flag waving on a pole, 40 x 48 each.
    canvas = Canvas(160, 48)
    for frame in range(4):
        ox = frame * 40
        canvas.rect(ox + 2, 0, 3, 48, IRON)
        for x in range(30):
            wave = int(3 * math.sin((x / 6.0) + frame * math.pi / 2))
            canvas.rect(ox + 5 + x, 4 + wave, 1, 9, (200, 50, 60, 255))
            canvas.rect(ox + 5 + x, 13 + wave, 1, 9, (240, 236, 228, 255))
    return canvas


def inn_sign():
    canvas = Canvas(64, 34)
    canvas.rect(14, 0, 2, 8, IRON)  # Chains.
    canvas.rect(48, 0, 2, 8, IRON)
    canvas.outlined(0, 8, 64, 26, (120, 70, 40, 255))
    lettering(canvas, "INN", 14, 14, GOLD, 3)
    return canvas


def old_sign():
    canvas = Canvas(88, 22)
    canvas.outlined(0, 0, 88, 22, (70, 100, 80, 255))
    lettering(canvas, "TOBACCO", 4, 4, CREAM, 3)
    return canvas


def street_banner():
    # A pennant pointing right; the room flips it to point left, at the plaza's way out.
    canvas = Canvas(70, 30)
    canvas.rect(0, 0, 3, 30, IRON)
    for x in range(64):
        half = 12 - x * 12 // 64
        canvas.rect(3 + x, 15 - half, 1, 2 * half + 1, (70, 110, 190, 255))
    canvas.rect(10, 13, 20, 4, CREAM)
    return canvas


def plank():
    canvas = Canvas(90, 14)
    canvas.outlined(0, 0, 90, 14, (170, 120, 70, 255))
    canvas.rect(4, 6, 82, 1, (140, 95, 55, 255))
    return canvas


PUPPET_WOOD = (196, 150, 98, 255)
PUPPET_WOOD_DARK = (150, 104, 62, 255)
PUPPET_SHIRT = (64, 160, 110, 255)
PUPPET_SHIRT_DARK = (40, 116, 78, 255)
PUPPET_TROUSERS = (70, 60, 120, 255)
PUPPET_CHEEK = (232, 150, 140, 255)
PUPPET_MOUTH = (150, 40, 50, 255)


def puppet_legs(canvas, ox, oy, stride):
    """Two legs in an 18 x 16 cell; the feet touch its bottom. stride: 0, 1 or -1."""
    for side, x in ((-1, 3), (1, 10)):
        shift = stride * side * 2
        canvas.outlined(ox + x + shift, oy, 5, 14, PUPPET_TROUSERS)
        canvas.outlined(ox + x + shift - (1 if side < 0 else 0), oy + 12, 6, 4, PUPPET_WOOD_DARK)


def puppet_body():
    canvas = Canvas(64, 48)
    # Torso (0, 0, 20, 26): a shirt with a belt; the hip joint is its bottom centre.
    canvas.outlined(0, 0, 20, 26, PUPPET_SHIRT)
    canvas.rect(1, 1, 18, 3, PUPPET_SHIRT_DARK)
    canvas.rect(1, 20, 18, 3, PUPPET_WOOD_DARK)
    canvas.rect(9, 20, 2, 3, (230, 200, 80, 255))  # Buckle.
    # Head (20, 0, 18, 18): wooden, with hair and cheeks; eyes and mouth are nodes of their own.
    canvas.outlined(20, 0, 18, 18, PUPPET_WOOD)
    canvas.rect(21, 1, 16, 4, HAIR)
    canvas.rect(23, 11, 2, 2, PUPPET_CHEEK)
    canvas.rect(33, 11, 2, 2, PUPPET_CHEEK)
    # Arm (38, 0, 6, 18): a sleeve and a wooden hand; the shoulder joint is near its top.
    canvas.outlined(38, 0, 6, 13, PUPPET_SHIRT_DARK)
    canvas.outlined(38, 12, 6, 6, PUPPET_WOOD)
    # Legs (44, 0 / 16 / 32, 18 x 16): standing, then the two strides of the walk.
    puppet_legs(canvas, 44, 0, 0)
    puppet_legs(canvas, 44, 16, 1)
    puppet_legs(canvas, 44, 32, -1)
    return canvas


def puppet_face():
    canvas = Canvas(32, 16)
    # Eyes (0, 0, 12, 4) and wide eyes (8, 8, 12, 5).
    canvas.rect(1, 1, 3, 3, EYE)
    canvas.rect(8, 1, 3, 3, EYE)
    canvas.outlined(8, 8, 5, 5, (250, 250, 250, 255))
    canvas.outlined(15, 8, 5, 5, (250, 250, 250, 255))
    canvas.rect(10, 10, 1, 1, EYE)
    canvas.rect(17, 10, 1, 1, EYE)
    # Mouths: a smile (12, 0, 8, 4), open (20, 0, 6, 6), a frown (0, 8, 8, 4).
    canvas.rect(12, 0, 1, 2, PUPPET_MOUTH)
    canvas.rect(13, 2, 6, 2, PUPPET_MOUTH)
    canvas.rect(19, 0, 1, 2, PUPPET_MOUTH)
    canvas.outlined(20, 0, 6, 6, PUPPET_MOUTH)
    canvas.rect(22, 2, 2, 2, (60, 10, 20, 255))
    canvas.rect(0, 2, 1, 2, PUPPET_MOUTH)
    canvas.rect(1, 0, 6, 2, PUPPET_MOUTH)
    canvas.rect(7, 2, 1, 2, PUPPET_MOUTH)
    return canvas


def disc(canvas, cx, cy, radius, colour, ring=None):
    """A filled disc around the pixel centre (cx, cy); with `ring`, only that many pixels of its rim."""
    for y in range(int(cy - radius) - 1, int(cy + radius) + 2):
        for x in range(int(cx - radius) - 1, int(cx + radius) + 2):
            if not (0 <= x < canvas.width and 0 <= y < canvas.height):
                continue
            d = math.hypot(x + 0.5 - cx, y + 0.5 - cy)
            if d <= radius and (ring is None or d > radius - ring):
                canvas.pixels[y][x] = colour


ORB_CORE = (120, 200, 255, 255)
ORB_LIGHT = (225, 245, 255, 255)


def orb_glow():
    canvas = Canvas(96, 24)
    for i, halo in enumerate([8, 9, 11, 9]):
        cx = 12 + 24 * i
        disc(canvas, cx, 12, halo, (120, 200, 255, 90))
        disc(canvas, cx, 12, 6.5, OUTLINE)
        disc(canvas, cx, 12, 5.5, ORB_CORE)
        disc(canvas, cx - 2, 10, 2, ORB_LIGHT)
    return canvas


def orb_flash():
    canvas = Canvas(128, 40)
    x = 0
    for size in (24, 28, 34, 40):
        c = size / 2
        disc(canvas, x + c, c, c - 0.5, (255, 240, 170, 110))
        disc(canvas, x + c, c, c - 0.5, (255, 250, 220, 255), ring=1.5)
        disc(canvas, x + c, c, 6.5, OUTLINE)
        disc(canvas, x + c, c, 5.5, (250, 250, 255, 255))
        x += size
    return canvas


def busy_cursor():
    canvas = Canvas(72, 18)
    for frame in range(4):
        size = 16 if frame % 2 == 0 else 18
        c = size / 2
        for dot in range(8):
            angle = dot * math.pi / 4
            colour = (250, 232, 170, 255) if dot == frame * 2 else (110, 110, 130, 255)
            disc(canvas, frame * 18 + c + math.cos(angle) * (c - 2.5), c + math.sin(angle) * (c - 2.5), 1.6, colour)
    return canvas


def write(relative, canvas):
    path = os.path.join(ROOT, relative)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(canvas.png())
    print("wrote", os.path.relpath(path))


if __name__ == "__main__":
    write("Walker/walker.png", walker())
    write("Lamp/lamp_on.png", lamp(True))
    write("Lamp/lamp_dim.png", lamp(False))
    write("Mover/mover.png", mover())
    write("../Rooms/Courtyard/background.png", courtyard_background())
    write("../Rooms/Courtyard/column.png", column())
    write("../Rooms/Courtyard/fountain.png", fountain())
    write("../Rooms/Courtyard/crate.png", crate())
    write("../Rooms/Courtyard/chest.png", chest())
    write("Mover/mover_actions.png", mover_actions())
    write("../Rooms/Courtyard/fan.png", fan())
    write("../Interface/cursor-default.png", default_cursor())
    write("../Interface/cursor-interact.png", interaction_cursor())
    for label in ("walk", "look", "use", "talk", "bag", "close", "save", "load", "spend"):
        label_art = ui_button(label.upper())
        write(f"../Interface/{label}.png", label_art)
    write("../Interface/bar.png", panel(254, 38))
    write("../Interface/coin-frame.png", panel(104, 64))
    write("../Interface/inventory-panel.png", inventory_panel())
    write("../Interface/tray-lip.png", tray_lip())
    write("../Interface/status.png", status_light())
    write("../Items/key.png", key_sprite())
    write("../Items/tethered-key.png", key_sprite(tethered=True))
    write("../Items/cord.png", cord_sprite())
    write("../Items/coins.png", coins_sprite())
    write("../Rooms/Courtyard/plaque.png", plaque())
    cook_sheet = cook()
    write("Cook/cook_1.png", cook_sheet.columns(32, [0, 2, 4]))
    write("Cook/cook_2.png", cook_sheet.columns(32, [1, 3, 5]))
    write("../Rooms/Kitchen/background.png", kitchen_background())
    write("../Rooms/Kitchen/stove.png", stove())
    write("../Rooms/Kitchen/radio.png", radio())
    write("../Interface/dialogue-panel.png", dialogue_panel())
    write("../Rooms/Shared/door.png", door())
    write("../Interface/menu-panel.png", panel(240, 150))
    write("../Rooms/Garden/background.png", garden_background())
    write("../Rooms/Hall/background.png", hall_background())
    write("../Rooms/Street/sky.png", street_sky())
    write("../Rooms/Street/mountains.png", street_mountains())
    write("../Rooms/Street/street.png", street_main())
    write("../Rooms/Street/stall.png", market_stall())
    write("../Rooms/Street/railing.png", railing())
    write("../Rooms/Street/tree.png", street_tree())
    write("../Rooms/Street/post.png", lamp_post())
    write("../Rooms/Street/fog.png", street_fog())
    write("../Rooms/Street/frame.png", street_frame())
    write("../Rooms/Street/flag.png", street_flag())
    write("../Rooms/Street/inn-sign.png", inn_sign())
    write("../Rooms/Street/old-sign.png", old_sign())
    write("../Rooms/Street/banner.png", street_banner())
    write("../Rooms/Street/plank.png", plank())
    write("Puppet/puppet_body.png", puppet_body())
    write("Puppet/puppet_face.png", puppet_face())
    write("Strider/strider.png", mover())
    write("../Items/Orb/orb_glow.png", orb_glow())
    write("../Items/Orb/orb_flash.png", orb_flash())
    write("../Interface/busy.png", busy_cursor())
