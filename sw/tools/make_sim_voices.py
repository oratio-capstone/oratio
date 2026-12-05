"""Record the simulator's spoken lines with this computer's built-in text-to-speech.

Run once; sim_nodes.py then plays these clips instead of its test tone, a different
voice per simulated worker. Nothing to install:
  - Windows: the built-in Microsoft voices (through PowerShell)
  - macOS:   the `say` command
  - Linux:   espeak-ng (Fedora: sudo dnf install espeak-ng; Ubuntu: sudo apt install espeak-ng)

The clips are 16 kHz, 16-bit mono WAV, the devices' audio format, saved in
sw/tools/sim_voices/ (ignored by Git), named v<voice>_<line>.wav.

  python sw/tools/make_sim_voices.py              # up to 3 voices
  python sw/tools/make_sim_voices.py --voices 5   # more voices, if the computer has them
  python sw/tools/make_sim_voices.py --list       # show the voices this computer has
"""

from __future__ import annotations

import argparse
import array
import json
import os
import platform
import shutil
import subprocess
import sys
import tempfile
import wave
from pathlib import Path

OUT_DIR = Path(__file__).resolve().parent / "sim_voices"
SAMPLE_RATE = 16000

LINES = [
    "Mayday, mayday. Roof fall at the north drift, I'm pinned and can't get out.",
    "Gas alarm's going off on level three. I'm heading back to the refuge station.",
    "Smoke in tunnel two. Visibility is near zero, I'm following the lifeline.",
    "Man down near the conveyor, he's breathing but not responding.",
    "Water's rising fast in the lower sump, we need the pumps now.",
    "This is Omon, I'm OK, just checking in from the east crosscut.",
    "Can anyone hear me? I'm lost, my lamp is dying.",
]


# ---- the three ways to speak ------------------------------------------------------------

def _powershell(script: str) -> str:
    exe = shutil.which("powershell") or shutil.which("pwsh")
    if exe is None:
        sys.exit("PowerShell not found.")
    with tempfile.NamedTemporaryFile("w", suffix=".ps1", delete=False, encoding="utf-8-sig") as f:
        f.write(script)
    try:
        result = subprocess.run([exe, "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", f.name],
                                capture_output=True, text=True)
    finally:
        os.unlink(f.name)
    if result.returncode != 0:
        sys.exit(f"Windows text-to-speech failed:\n{result.stderr.strip()}")
    return result.stdout


def windows_voices() -> list[str]:
    out = _powershell("Add-Type -AssemblyName System.Speech\n"
                      "$s = New-Object System.Speech.Synthesis.SpeechSynthesizer\n"
                      "$s.GetInstalledVoices() | Where-Object { $_.Enabled } | "
                      "ForEach-Object { $_.VoiceInfo.Culture.Name + '|' + $_.VoiceInfo.Name }\n")
    voices = [line.strip().split("|", 1) for line in out.splitlines() if "|" in line]
    english = [name for culture, name in voices if culture.lower().startswith("en")]
    return english or [name for _, name in voices]


def windows_speak(jobs: list[tuple[str, str, Path]]) -> None:
    """All clips in one PowerShell run; the synthesizer writes 16 kHz mono directly."""
    data = json.dumps([{"voice": v, "text": t, "path": str(p)} for v, t, p in jobs])
    _powershell(
        "Add-Type -AssemblyName System.Speech\n"
        "$s = New-Object System.Speech.Synthesis.SpeechSynthesizer\n"
        "$fmt = New-Object System.Speech.AudioFormat.SpeechAudioFormatInfo("
        "16000, [System.Speech.AudioFormat.AudioBitsPerSample]::Sixteen, "
        "[System.Speech.AudioFormat.AudioChannel]::Mono)\n"
        "$s.Rate = 1\n"
        f"$jobs = @'\n{data}\n'@ | ConvertFrom-Json\n"
        "foreach ($j in $jobs) {\n"
        "  $s.SelectVoice($j.voice)\n"
        "  $s.SetOutputToWaveFile($j.path, $fmt)\n"
        "  $s.Speak($j.text)\n"
        "  $s.SetOutputToNull()\n"
        "}\n")


def mac_voices() -> list[str]:
    out = subprocess.run(["say", "-v", "?"], capture_output=True, text=True).stdout
    names = []
    for line in out.splitlines():
        parts = line.split()
        if len(parts) >= 2 and any(p.startswith("en_") for p in parts):
            names.append(line.split("  ")[0].strip())
    return names


def mac_speak(voice: str, text: str, path: Path) -> None:
    subprocess.run(["say", "-v", voice, "-r", "185", "--file-format=WAVE",
                    f"--data-format=LEI16@{SAMPLE_RATE}", "-o", str(path), text], check=True)


def espeak_exe() -> str:
    exe = shutil.which("espeak-ng") or shutil.which("espeak")
    if exe is None:
        sys.exit("espeak-ng not found. Fedora: sudo dnf install espeak-ng   Ubuntu: sudo apt install espeak-ng")
    return exe


def linux_voices() -> list[str]:
    return ["en-us", "en-gb", "en-gb-scotland", "en-us+f3", "en-gb+m3", "en-us+m7"]


def linux_speak(voice: str, text: str, path: Path) -> None:
    subprocess.run([espeak_exe(), "-v", voice, "-s", "160", "-w", str(path), text], check=True)


# ---- format: always end with 16 kHz, 16-bit, mono ---------------------------------------

def to_device_format(path: Path) -> None:
    with wave.open(str(path), "rb") as w:
        channels, width, rate, frames = w.getnchannels(), w.getsampwidth(), w.getframerate(), w.getnframes()
        raw = w.readframes(frames)
    if width != 2:
        sys.exit(f"{path.name}: expected 16-bit audio, got {8 * width}-bit")
    samples = array.array("h", raw)
    if sys.byteorder == "big":
        samples.byteswap()
    if channels > 1:
        samples = array.array("h", (sum(samples[i:i + channels]) // channels
                                    for i in range(0, len(samples), channels)))
    if rate != SAMPLE_RATE:  # linear interpolation is plenty for speech in a simulator
        n = int(len(samples) * SAMPLE_RATE / rate)
        step = rate / SAMPLE_RATE
        out = array.array("h", bytes(2 * n))
        for i in range(n):
            pos = i * step
            j = int(pos)
            frac = pos - j
            a = samples[j]
            b = samples[j + 1] if j + 1 < len(samples) else a
            out[i] = int(a + (b - a) * frac)
        samples = out
    peak = max((abs(s) for s in samples), default=0)
    if peak:  # same loudness for every clip, with headroom
        gain = 0.8 * 32767 / peak
        samples = array.array("h", (int(s * gain) for s in samples))
    if sys.byteorder == "big":
        samples.byteswap()
    with wave.open(str(path), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(SAMPLE_RATE)
        w.writeframes(samples.tobytes())


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--voices", type=int, default=3, help="how many different voices (default 3)")
    parser.add_argument("--list", action="store_true", help="list this computer's voices and stop")
    args = parser.parse_args()

    system = platform.system()
    voices = {"Windows": windows_voices, "Darwin": mac_voices}.get(system, linux_voices)()
    if not voices:
        sys.exit("No text-to-speech voices found on this computer.")
    if args.list:
        print("\n".join(voices))
        return
    voices = voices[:max(1, args.voices)]

    OUT_DIR.mkdir(parents=True, exist_ok=True)
    for old in OUT_DIR.glob("v*_*.wav"):
        old.unlink()
    jobs = [(voice, text, OUT_DIR / f"v{v}_{n:02d}.wav")
            for v, voice in enumerate(voices, 1) for n, text in enumerate(LINES, 1)]

    print(f"Recording {len(jobs)} clips with {len(voices)} voice(s): {', '.join(voices)}")
    if system == "Windows":
        windows_speak(jobs)
    else:
        speak = mac_speak if system == "Darwin" else linux_speak
        for voice, text, path in jobs:
            speak(voice, text, path)
    for _, _, path in jobs:
        to_device_format(path)
    print(f"Done: {OUT_DIR}\nThe simulator (sim_nodes.py / run_dev.py) now uses them.")


if __name__ == "__main__":
    main()
