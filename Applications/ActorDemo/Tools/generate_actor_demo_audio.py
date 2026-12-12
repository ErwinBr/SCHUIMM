#!/usr/bin/env python3
"""Generates the ActorDemo's sounds, voices and music (Python standard library only).

    python3 Applications/ActorDemo/Tools/generate_actor_demo_audio.py

Everything is synthesised, so the files are original and reproduced exactly (the random parts
use a fixed seed). WAV files are written directly into Applications/ActorDemo/Assets/Audio. The
Ogg Vorbis files (the cook's and the radio's voices, the music) are rendered as WAV into a
temporary directory and encoded with ffmpeg's built-in Vorbis encoder:

    ffmpeg -i in.wav -c:a vorbis -strict experimental -q:a 4 out.ogg

That encoder writes stereo only, so these files are stereo. ffmpeg is needed only to regenerate
them; the encoded files are committed. Without ffmpeg the script writes the WAV files and says
which Ogg files it skipped.

  Voices (Audio/Voices): babble, not words. Each line is a run of syllables at the speaker's
    pitch, about as long as the line takes to read, so a voiced line visibly lasts as long as its
    recording. The hero's lines are mono WAV; the cook's and the radio's are Ogg Vorbis.
  Effects (Audio/Effects): clang.wav (a struck pot, 0.7 s), radio_hum.wav (a 2 s loop of mains
    hum and static, seamless when looped), and three short sounds that animation events play:
    step.wav (a soft footstep, 0.12 s), click.wav (a door latch, 0.08 s) and chime.wav (a glassy
    chime, 0.9 s).
  Music (Audio/Music): courtyard_theme.ogg (8 bars at 96 bpm, 20 s) and kitchen_theme.ogg (8 bars
    of 3/4 at 132 bpm, about 11 s), both seamless loops: notes that ring past the end wrap
    around to the beginning.
"""

import math
import os
import shutil
import struct
import subprocess
import tempfile
import wave

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "Assets", "Audio")
RATE = 22050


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

    def uniform(self):
        return self.next() / 0xFFFFFFFF


def write_wav(path, channels):
    """channels: one list of floats (-1..1) per channel, all the same length."""
    os.makedirs(os.path.dirname(path), exist_ok=True)
    frames = len(channels[0])
    peak = max(1e-9, max(abs(v) for channel in channels for v in channel))
    gain = min(1.0, 0.89 / peak)
    with wave.open(path, "wb") as out:
        out.setnchannels(len(channels))
        out.setsampwidth(2)
        out.setframerate(RATE)
        data = bytearray()
        for i in range(frames):
            for channel in channels:
                data += struct.pack("<h", int(round(channel[i] * gain * 32767)))
        out.writeframes(bytes(data))


# --- Voices -----------------------------------------------------------------------------------

# (id, speaker, text). The texts are the lines the scripts say with these recordings.
VOICES = [
    ("hero_hello", "hero", "Hello there!"),
    ("hero_keys", "hero", "Have you seen my keys?"),
    ("cook_welcome", "cook", "Welcome to my kitchen. Mind the soup!"),
    ("cook_soup", "cook", "Mushroom soup, my grandmother's recipe. Let me give it a stir."),
    ("cook_courtyard", "cook", "No keys here. Try the courtyard, by the path."),
    ("cook_chest", "cook", "That key opens the chest in the courtyard."),
    ("cook_bye", "cook", "Come back when you're hungry!"),
    ("radio_weather", "radio", "...and now the weather for the coastal districts and the long valleys beyond the hills: "
                               "sunshine, with a light breeze from the west."),
    ("radio_soup", "radio", "We interrupt this forecast for an important soup announcement!"),
]

SPEAKERS = {"hero": 190.0, "cook": 118.0, "radio": 160.0}


def babble(speaker, text, seed):
    random = Random(seed)
    base = SPEAKERS[speaker]
    syllables = max(2, round(len(text) / 3.2))
    out = []
    phase = 0.0
    for index in range(syllables):
        length = int(RATE * (0.09 + 0.05 * random.uniform()))
        gap = int(RATE * (0.025 + (0.09 if text[min(len(text) - 1, index * len(text) // syllables)] in ".,!?:" else 0.0)))
        pitch = base * (1.0 + 0.18 * (random.uniform() - 0.5)) * (0.92 if index == syllables - 1 else 1.0)
        vowel = 2.0 + 3.0 * random.uniform()  # Which harmonic is loudest: a crude vowel.
        for i in range(length):
            t = i / length
            envelope = math.sin(math.pi * t) ** 0.6
            phase += 2 * math.pi * pitch * (1.0 + 0.04 * (t - 0.5)) / RATE
            value = 0.0
            for harmonic in range(1, 8):
                weight = 1.0 / (1.0 + (harmonic - vowel) ** 2)
                value += weight * math.sin(harmonic * phase)
            out.append(0.5 * envelope * value)
        out.extend([0.0] * gap)
    if speaker == "radio":
        # A tinny radio: crackle, and a crude band limit (differencing removes the low end).
        noise = Random(seed + 1)
        out = [0.8 * (out[i] - 0.6 * out[i - 1]) + 0.04 * (noise.uniform() - 0.5) for i in range(1, len(out))]
    tail = [0.0] * int(RATE * 0.05)
    return out + tail


# --- Effects ----------------------------------------------------------------------------------

def clang():
    length = int(RATE * 0.7)
    partials = [(523.0, 1.0, 5.0), (1307.0, 0.6, 8.0), (2219.0, 0.4, 12.0), (3001.0, 0.25, 16.0)]
    noise = Random(99)
    out = []
    for i in range(length):
        t = i / RATE
        value = sum(a * math.exp(-d * t) * math.sin(2 * math.pi * f * t) for f, a, d in partials)
        if t < 0.01:
            value += (noise.uniform() - 0.5) * (1.0 - t / 0.01)
        out.append(value)
    return out


def step():
    length = int(RATE * 0.12)
    noise = Random(7)
    out = []
    low = 0.0
    for i in range(length):
        t = i / RATE
        low += 0.15 * ((noise.uniform() - 0.5) - low)  # Low-passed noise: a scuff.
        out.append(0.9 * math.exp(-30 * t) * (low * 3.0 + 0.4 * math.sin(2 * math.pi * 90 * t)))
    return out


def click():
    length = int(RATE * 0.08)
    noise = Random(11)
    return [math.exp(-80 * (i / RATE)) * (0.6 * (noise.uniform() - 0.5) + 0.5 * math.sin(2 * math.pi * 1800 * i / RATE))
            for i in range(length)]


def chime():
    length = int(RATE * 0.9)
    partials = [(1046.5, 0.5, 4.0), (1568.0, 0.35, 5.0), (2637.0, 0.2, 7.0)]
    return [sum(a * math.exp(-d * i / RATE) * math.sin(2 * math.pi * f * i / RATE) for f, a, d in partials)
            for i in range(length)]


def radio_hum():
    # Two seconds: 50 Hz and its harmonics complete whole cycles, so the loop is seamless.
    length = RATE * 2
    noise = Random(1234)
    out = []
    smooth = 0.0
    for i in range(length):
        t = i / RATE
        hum = 0.5 * math.sin(2 * math.pi * 50 * t) + 0.25 * math.sin(2 * math.pi * 100 * t) + 0.1 * math.sin(2 * math.pi * 150 * t)
        smooth = 0.7 * smooth + 0.3 * (noise.uniform() - 0.5)
        crackle = 0.6 if noise.next() % 4000 == 0 else 0.0
        out.append(0.35 * hum + 0.5 * smooth + crackle * (noise.uniform() - 0.5))
    return out


# --- Music ------------------------------------------------------------------------------------

NOTES = {"C": 0, "D": 2, "E": 4, "F": 5, "G": 7, "A": 9, "B": 11}


def frequency(name):
    """'A4', 'C#5', 'Bb3' -> Hz."""
    letter, rest = name[0], name[1:]
    shift = 0
    if rest[0] in "#b":
        shift = 1 if rest[0] == "#" else -1
        rest = rest[1:]
    midi = 12 * (int(rest) + 1) + NOTES[letter] + shift
    return 440.0 * 2 ** ((midi - 69) / 12)


def render_music(beats, bpm, parts):
    """parts: (pan, voice, [(beat, duration in beats, note), ...]). Returns stereo channels of
    exactly `beats` beats; notes ringing past the end wrap to the beginning (a seamless loop)."""
    length = int(round(beats * 60.0 / bpm * RATE))
    left = [0.0] * length
    right = [0.0] * length
    for pan, voice, notes in parts:
        gain_left = math.cos((pan + 1) * math.pi / 4)
        gain_right = math.sin((pan + 1) * math.pi / 4)
        for beat, duration, note in notes:
            f = frequency(note)
            start = int(round(beat * 60.0 / bpm * RATE))
            count = int(duration * 60.0 / bpm * RATE)
            release = int(0.08 * RATE)
            for i in range(count + release):
                t = i / RATE
                attack = min(1.0, i / (0.01 * RATE))
                envelope = attack * (1.0 if i < count else 1.0 - (i - count) / release)
                if voice == "pluck":
                    envelope *= math.exp(-2.5 * t)
                    value = math.sin(2 * math.pi * f * t) + 0.3 * math.sin(4 * math.pi * f * t)
                elif voice == "bass":
                    value = math.sin(2 * math.pi * f * t) + 0.15 * math.sin(6 * math.pi * f * t)
                else:  # "pad": a soft triangle
                    phase = (f * t) % 1.0
                    value = 0.5 * (4 * abs(phase - 0.5) - 1)
                index = (start + i) % length
                left[index] += value * envelope * gain_left
                right[index] += value * envelope * gain_right
    return [left, right]


def courtyard_theme():
    melody = [(0, 1, "E5"), (1, 1, "G5"), (2, 2, "A5"), (4, 1, "G5"), (5, 1, "E5"), (6, 2, "D5"),
              (8, 1, "C5"), (9, 1, "D5"), (10, 1, "E5"), (11, 1, "G5"), (12, 4, "E5"),
              (16, 1, "A5"), (17, 1, "C6"), (18, 2, "B5"), (20, 1, "A5"), (21, 1, "G5"), (22, 2, "E5"),
              (24, 1, "D5"), (25, 1, "E5"), (26, 1, "D5"), (27, 1, "B4"), (28, 4, "C5")]
    chords = ["C", "Am", "F", "G", "C", "Am", "F", "G"]
    shapes = {"C": ("C4", "E4", "G4"), "Am": ("A3", "C4", "E4"), "F": ("F3", "A3", "C4"), "G": ("G3", "B3", "D4")}
    roots = {"C": "C3", "Am": "A2", "F": "F2", "G": "G2"}
    pad = [(bar * 4, 4, note) for bar, chord in enumerate(chords) for note in shapes[chord]]
    bass = [(bar * 4 + beat, 1, roots[chord]) for bar, chord in enumerate(chords) for beat in (0, 2)]
    return render_music(32, 96, [(-0.3, "pluck", melody), (0.4, "pad", [(b, d, n) for b, d, n in pad]), (0.0, "bass", bass)])


def kitchen_theme():
    # A waltz: bass on one, chords on two and three.
    progression = ["D", "A", "Bm", "G", "D", "G", "A", "D"]
    shapes = {"D": ("D4", "F#4", "A4"), "A": ("C#4", "E4", "A4"), "Bm": ("B3", "D4", "F#4"), "G": ("B3", "D4", "G4")}
    roots = {"D": "D3", "A": "A2", "Bm": "B2", "G": "G2"}
    bass = [(bar * 3, 1, roots[chord]) for bar, chord in enumerate(progression)]
    comp = [(bar * 3 + beat, 0.8, note) for bar, chord in enumerate(progression) for beat in (1, 2) for note in shapes[chord]]
    melody = [(0, 2, "F#5"), (2, 1, "E5"), (3, 2, "E5"), (5, 1, "C#5"), (6, 3, "D5"), (9, 2, "G5"), (11, 1, "F#5"),
              (12, 2, "F#5"), (14, 1, "A5"), (15, 2, "B5"), (17, 1, "G5"), (18, 2, "E5"), (20, 1, "C#5"), (21, 3, "D5")]
    return render_music(24, 132, [(0.0, "bass", bass), (0.35, "pluck", comp), (-0.35, "pad", melody)])


# --- Output -----------------------------------------------------------------------------------

def main():
    ffmpeg = shutil.which("ffmpeg")
    skipped = []
    with tempfile.TemporaryDirectory() as temporary:
        def ogg(relative, channels):
            if ffmpeg is None:
                skipped.append(relative)
                return
            if len(channels) == 1:
                channels = [channels[0], channels[0]]  # The encoder writes stereo only.
            source = os.path.join(temporary, "source.wav")
            write_wav(source, channels)
            target = os.path.join(ROOT, relative)
            os.makedirs(os.path.dirname(target), exist_ok=True)
            subprocess.run([ffmpeg, "-hide_banner", "-loglevel", "error", "-y", "-i", source, "-c:a", "vorbis",
                            "-strict", "experimental", "-q:a", "4", "-map_metadata", "-1", "-fflags", "+bitexact",
                            "-flags:a", "+bitexact", target], check=True)
            print("wrote", os.path.relpath(target))

        def wav(relative, channels):
            target = os.path.join(ROOT, relative)
            write_wav(target, channels)
            print("wrote", os.path.relpath(target))

        for index, (identifier, speaker, text) in enumerate(VOICES):
            samples = babble(speaker, text, 1000 + index)
            if speaker == "hero":
                wav(f"Voices/{identifier}.wav", [samples])
            else:
                ogg(f"Voices/{identifier}.ogg", [samples])
        wav("Effects/clang.wav", [clang()])
        wav("Effects/radio_hum.wav", [radio_hum()])
        wav("Effects/step.wav", [step()])
        wav("Effects/click.wav", [click()])
        wav("Effects/chime.wav", [chime()])
        ogg("Music/courtyard_theme.ogg", courtyard_theme())
        ogg("Music/kitchen_theme.ogg", kitchen_theme())
    if skipped:
        print("ffmpeg not found: skipped", ", ".join(skipped))


if __name__ == "__main__":
    main()
