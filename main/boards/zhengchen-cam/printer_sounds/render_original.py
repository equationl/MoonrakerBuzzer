"""Synthesize the original MoonrakerBuzzer chimes. Requires ffmpeg."""

from math import exp, pi, sin

from render import RATE, write_ogg


# Each note is (onset in ms, duration in ms, MIDI pitch, relative gain).
# Overlapping notes add a soft harmonic tail to the melodic cues.
SCORES = {
    # A low pickup builds into a bright opening chord.
    "started": [
        (0, 180, 62, 0.90), (135, 180, 69, 0.86), (290, 180, 71, 0.94),
        (420, 340, 74, 1.00), (420, 300, 66, 0.32), (505, 255, 69, 0.25),
    ],
    # Two spaced notes end on an open, unresolved fifth.
    "paused": [
        (0, 210, 69, 0.90), (310, 340, 64, 0.82), (310, 315, 71, 0.30),
    ],
    # A short, high, bouncing figure signals that motion has resumed.
    "resumed": [
        (0, 110, 76, 0.80), (135, 105, 74, 0.82), (235, 300, 78, 1.00),
        (235, 240, 69, 0.30),
    ],
    # A celebratory melody over D, G, A and D, ending in a softly layered chord.
    "completed": [
        (0, 220, 74, 0.90), (0, 340, 62, 0.40), (155, 225, 78, 0.93),
        (310, 280, 76, 0.86), (500, 300, 81, 1.00), (500, 430, 67, 0.38),
        (500, 400, 71, 0.27), (750, 240, 79, 0.88), (920, 210, 78, 0.88),
        (1100, 250, 76, 0.90), (1100, 360, 69, 0.43), (1280, 205, 73, 0.95),
        (1460, 560, 74, 1.00), (1460, 560, 62, 0.43),
        (1600, 420, 78, 0.42), (1730, 290, 81, 0.34),
    ],
    # A gentle descending cadence with a definite low ending.
    "cancelled": [
        (0, 180, 74, 0.74), (225, 200, 71, 0.85), (455, 380, 62, 1.00),
        (455, 340, 69, 0.24),
    ],
    # Two urgent tritone calls and a sustained dissonant response.
    "error": [
        (0, 150, 77, 1.00), (175, 140, 83, 0.94),
        (420, 145, 77, 1.00), (585, 140, 83, 0.94),
        (850, 220, 77, 0.92), (850, 220, 83, 0.42),
    ],
    # Two falling signal pairs, with a gap suggesting the lost connection.
    "offline": [
        (0, 130, 71, 0.90), (150, 190, 65, 0.90),
        (560, 130, 71, 0.80), (710, 255, 62, 1.00),
    ],
    # A widely spaced rising signal resolves into a warm chord.
    "online": [
        (0, 140, 64, 0.88), (170, 140, 71, 1.00),
        (410, 320, 76, 1.00), (410, 290, 69, 0.36), (410, 260, 64, 0.28),
    ],
    "filament_loaded": [
        (0, 135, 72, 0.80), (120, 130, 76, 0.90),
        (240, 300, 84, 1.00), (240, 250, 79, 0.36),
    ],
    "filament_unloaded": [
        (0, 135, 79, 0.80), (120, 130, 74, 0.90),
        (240, 300, 67, 1.00), (240, 250, 71, 0.36),
    ],
}


def synthesize(notes, signal=False):
    duration_ms = max(onset + duration for onset, duration, _, _ in notes)
    samples = [0.0] * round(RATE * duration_ms / 1000)

    # Mallet-like, decaying overtones for normal cues; more sustained harmonics
    # for warning signals. All tones are synthesized without recorded samples.
    body_decay = 0.42 if signal else 0.18
    overtone_decay = 0.24 if signal else 0.075
    attack = 0.010 if signal else 0.006
    release = 0.028 if signal else 0.065

    for onset, duration, pitch, gain in notes:
        start = round(RATE * onset / 1000)
        end = round(RATE * (onset + duration) / 1000)
        count = end - start
        frequency = 440 * 2 ** ((pitch - 69) / 12)
        for i in range(count):
            t = i / RATE
            envelope = min(1.0, t / attack, (count - 1 - i) / (RATE * release))
            phase = 2 * pi * frequency * t
            body = (0.36 + 0.64 * exp(-t / body_decay)) * sin(phase)
            overtones = exp(-t / overtone_decay) * (0.30 * sin(2 * phase) + 0.13 * sin(3.02 * phase))
            strike = 0.06 * exp(-t / 0.022) * sin(4.10 * phase)
            samples[start + i] += gain * envelope * (body + overtones + strike)

    return samples


if __name__ == "__main__":
    for name, notes in SCORES.items():
        samples = synthesize(notes, signal=name in ("error", "offline"))
        write_ogg(f"original_{name}", samples, bitrate="24k")
