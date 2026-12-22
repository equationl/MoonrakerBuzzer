"""Render the printer chimes as mono 16 kHz Ogg Opus (60 ms packets). Requires ffmpeg."""

from array import array
from math import pi, sin
from pathlib import Path
import subprocess
import sys
import tempfile
import wave


SOURCE = Path(__file__).resolve().parent
OUTPUT = SOURCE
RATE = 22_050
PHRASES = {
    "started": [(64, 100), (67, 120), (72, 180), (76, 160)],
    "error": [(81, 180), (0, 90), (78, 180), (0, 90), (81, 270)],
    "paused": [(77, 240), (0, 120), (74, 330)],
    "resumed": [(67, 115), (72, 115), (79, 190)],
    "cancelled": [(73, 180), (69, 180), (62, 270)],
    "offline": [(60, 200), (60, 200), (0, 380), (60, 200), (60, 200)],
    "filament_loaded": [(72, 120), (76, 120), (84, 240)],
    "filament_unloaded": [(79, 120), (74, 120), (67, 240)],
}


def completion():
    frames = []
    for line in (SOURCE / "bambu_a1_mini_finish.m1006").read_text().splitlines():
        if not line.startswith("M1006 A"):
            continue
        fields = {word[0]: int(word[1:]) for word in line.split()[1:]}
        frames.append([
            (fields[note] + 23 if fields[note] else 0, fields[time] * 10, fields[gain] / 100)
            for note, time, gain in ("ABL", "CDM", "EFN")
        ])
    return frames


def render(name, frames):
    samples = []
    for frame in frames:
        mixed = [0.0] * round(RATE * max(length for _, length, _ in frame) / 1000)
        for note, length, gain in frame:
            if note == 0:
                continue
            step = 2 * pi * (440 * 2 ** ((note - 69) / 12)) / RATE
            count = round(length * RATE / 1000)
            for i in range(count):
                fade = min(1, i / (0.008 * RATE), (count - 1 - i) / (0.027 * RATE))
                phase = step * i
                mixed[i] += gain * fade * (sin(phase) + 0.29 * sin(phase * 2) + 0.15 * sin(phase * 3))
        samples.extend(mixed)
    write_ogg(name, samples)


def write_ogg(name, samples, bitrate="16k"):
    scale = 0.67 * 32767 / max(map(abs, samples))
    pcm = array("h", [0] * (RATE // 30))
    pcm.extend(round(value * scale) for value in samples)
    pcm.extend([0] * (RATE // 20))
    if sys.byteorder == "big":
        pcm.byteswap()
    with tempfile.TemporaryDirectory() as temporary:
        wav = Path(temporary) / "sound.wav"
        with wave.open(str(wav), "wb") as output:
            output.setparams((1, 2, RATE, len(pcm), "NONE", "not compressed"))
            output.writeframes(pcm.tobytes())
        subprocess.run([
            "ffmpeg", "-nostdin", "-hide_banner", "-loglevel", "error", "-y",
            "-i", str(wav), "-c:a", "libopus", "-b:a", bitrate, "-ac", "1", "-ar", "16000",
            "-frame_duration", "60", str(OUTPUT / f"printer_{name}.ogg"),
        ], check=True)


if __name__ == "__main__":
    OUTPUT.mkdir(parents=True, exist_ok=True)
    render("completed", completion())
    for name, phrase in PHRASES.items():
        render(name, [[(note, length, 1.0)] for note, length in phrase])
