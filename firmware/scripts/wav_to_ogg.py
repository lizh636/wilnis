"""Convert the TTS WAVs to Ogg Opus for embedding in the firmware.

The repo's own scripts/mp3_to_ogg.sh does:
    ffmpeg -i in -c:a libopus -b:a 16k -ac 1 -ar 16000 -frame_duration 60 out.ogg
ffmpeg is not installed here, so we use libsndfile (via python-soundfile),
which encodes Opus with the same 16 kHz mono input rate. Opus itself always
runs at 48 kHz internally; creating the encoder at 16 kHz makes it accept our
16 kHz samples directly (no resampling, so no pitch shift).
"""
import os
import sys

import numpy as np
import soundfile as sf

SRC = r"D:\xiaozhi_first\firmware\.tmp_tts"
DST = r"D:\xiaozhi_first\firmware\main\assets\common"

os.makedirs(DST, exist_ok=True)

jobs = ["power_on_greeting", "power_off_goodbye"]

for name in jobs:
    wav = os.path.join(SRC, name + ".wav")
    ogg = os.path.join(DST, name + ".ogg")

    data, sr = sf.read(wav, dtype="int16", always_2d=True)
    dur_in = len(data) / sr
    print(f"{name}: read {sr} Hz, {data.shape[1]} ch, {len(data)} frames, {dur_in:.2f} s")

    if sr != 16000 or data.shape[1] != 1:
        raise SystemExit(f"unexpected input format for {name}: {sr} Hz / {data.shape[1]} ch")

    sf.write(ogg, data, 16000, format="OGG", subtype="OPUS")

    # Verify by reading the encoder's own output back.
    back, sr_back = sf.read(ogg, dtype="int16", always_2d=True)
    dur_out = len(back) / sr_back
    size = os.path.getsize(ogg)
    print(
        f"  -> {os.path.basename(ogg)}: {sr_back} Hz, {back.shape[1]} ch, "
        f"{len(back)} frames, {dur_out:.2f} s, {size} B, "
        f"~{size * 8 / max(dur_out, 0.001) / 1000:.0f} kbps"
    )
    if abs(dur_out - dur_in) > 0.15:
        raise SystemExit(
            f"duration mismatch for {name}: in {dur_in:.2f}s vs out {dur_out:.2f}s "
            "(would indicate a sample-rate mishap)"
        )

print("OK: both files encoded and duration-verified")
