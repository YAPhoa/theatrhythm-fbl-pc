"""Writes a small custom song for the CustomCharts/ folder (runtime_custom_charts.c): an original
40-second tone at 120 BPM, a battle (BMS) chart in four difficulties (Beginner, Basic, Expert and
Chaos), a jacket and the song.json that ties them together. It shows the folder's format and is the
song the boot test plays; nothing in it comes from the game.

usage: python tools/customcharts_example.py OUT_DIR   (writes OUT_DIR/example-tone/)

song.json: id (any text, or a number 90000-99999 for a song TFFScores verified), title, artist,
mode ("BMS" battle or "FMS" field), audio (a 48 kHz 16-bit stereo WAV), durationMs, jacket (PNG
or JPEG, optional), preview {beginMs, lengthMs}, charts [{slot, rating, file}]. Slots: 0 Basic,
1 Expert, 2 Ultimate, 3 Supreme, 4 Beginner, 5 Chaos. A chart is the game's TriggerFile: a 44-byte
header, then 56-byte notes.
"""
import json
import math
import struct
import sys
import wave
import zlib
from pathlib import Path

RATE = 48000
BPM = 120
BEAT_MS = 60000 // BPM
LENGTH_MS = 40000
FIRST_MS = 4000  # the first note: the stage needs a few seconds to come in
LAST_MS = 34000


def tone_wav(path):
    """A soft chord with a click on every beat (the notes fall on the clicks)."""
    frames = bytearray()
    chord = (220.0, 277.18, 329.63)
    for i in range(RATE * LENGTH_MS // 1000):
        t = i / RATE
        ms = t * 1000
        pad = sum(math.sin(2 * math.pi * f * t) for f in chord) / len(chord) * 0.18
        beat = (ms % BEAT_MS) / 1000
        click = math.sin(2 * math.pi * 880 * t) * math.exp(-beat * 40) * 0.5 if ms >= FIRST_MS - 4 * BEAT_MS else 0
        fade = min(1.0, t / 0.5, (LENGTH_MS / 1000 - t) / 1.5)
        v = int(max(-1.0, min(1.0, (pad + click) * fade)) * 32767)
        frames += struct.pack('<hh', v, v)
    with wave.open(str(path), 'wb') as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(bytes(frames))


TOUCH, SLIDE, HOLD_START, HOLD_END = 0, 1, 3, 5


def note(time, kind, lane, angle=0):
    return struct.pack('<10i4i', time, time, kind, lane, angle, 0, 0, 0, 0, 0, 0, 0, 0, 0)


def chart(path, step_beats, slides, holds):
    """Notes every step_beats beats from FIRST_MS to LAST_MS, the lane moving round the party;
    every `slides`th note a slide (angles round the compass), every `holds`th a one-beat hold."""
    notes = []
    step = int(BEAT_MS * step_beats)
    t, n = FIRST_MS, 0
    while t <= LAST_MS:
        lane = n % 4
        if holds and n % holds == holds - 1 and t + BEAT_MS <= LAST_MS:
            notes.append(note(t, HOLD_START, lane))
            notes.append(note(t + BEAT_MS, HOLD_END, lane))
            t += BEAT_MS + step
        else:
            if slides and n % slides == slides - 1:
                notes.append(note(t, SLIDE, lane, (n // slides % 8) * 45))
            else:
                notes.append(note(t, TOUCH, lane))
            t += step
        n += 1
    header = struct.pack('<5i', 1, 1, 0, 0, 0) + struct.pack('<q3ii', LENGTH_MS - 1000, len(notes), 0, 0, 0)
    assert len(header) == 44
    path.write_bytes(header + b''.join(notes))
    return len(notes)


def jacket_png(path, size=256):
    """Concentric rings in two colours (an original picture)."""
    rows = []
    for y in range(size):
        row = bytearray([0])
        for x in range(size):
            d = math.hypot(x - size / 2, y - size / 2)
            ring = int(d / 14) % 2
            row += bytes((40, 170, 120) if ring else (250, 230, 140))
        rows.append(bytes(row))
    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data) & 0xffffffff)
    png = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', size, size, 8, 2, 0, 0, 0))
    png += chunk(b'IDAT', zlib.compress(b''.join(rows), 9)) + chunk(b'IEND', b'')
    path.write_bytes(png)


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    out = Path(sys.argv[1]) / 'example-tone'
    out.mkdir(parents=True, exist_ok=True)
    tone_wav(out / 'audio.wav')
    jacket_png(out / 'jacket.png')
    charts = [  # slot, rating, file, beats between notes, slide every, hold every
        (4, 1, 'beginner.bin', 2, 0, 0),
        (0, 2, 'basic.bin', 1, 6, 0),
        (1, 4, 'expert.bin', 1, 3, 8),
        (5, 9, 'chaos.bin', 0.5, 2, 6),
    ]
    song = {
        'schemaVersion': 2,
        'id': 'example-tone',
        'title': 'Example Tone',
        'artist': 'theatrhythm-fbl-pc',
        'mode': 'BMS',
        'audio': 'audio.wav',
        'jacket': 'jacket.png',
        'durationMs': LENGTH_MS,
        'preview': {'beginMs': 4000, 'lengthMs': 15000},
        'charts': [],
    }
    for slot, rating, name, beats, slides, holds in charts:
        count = chart(out / name, beats, slides, holds)
        song['charts'].append({'slot': slot, 'rating': rating, 'file': name})
        print(f'{name}: {count} notes')
    (out / 'song.json').write_text(json.dumps(song, indent=2) + '\n', encoding='utf-8')
    print(f'Wrote {out}')


if __name__ == '__main__':
    main()
