"""Simulator voices: clip conversion to the devices' format, loading, and playback."""

import array
import asyncio
import math
import random
import sys
import wave
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import make_sim_voices  # noqa: E402
import sim_nodes  # noqa: E402

import protocol  # noqa: E402


def _write_wav(path, rate, channels, seconds=0.5, amplitude=8000):
    n = int(rate * seconds)
    samples = array.array("h")
    for i in range(n):
        value = int(amplitude * math.sin(2 * math.pi * 300 * i / rate))
        samples.extend([value] * channels)
    with wave.open(str(path), "wb") as w:
        w.setnchannels(channels)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(samples.tobytes())


def test_any_tts_output_becomes_16khz_mono(tmp_path):
    clip = tmp_path / "v1_01.wav"
    _write_wav(clip, rate=22050, channels=2, seconds=0.5)   # what espeak / other engines produce
    make_sim_voices.to_device_format(clip)
    with wave.open(str(clip), "rb") as w:
        assert (w.getnchannels(), w.getsampwidth(), w.getframerate()) == (1, 2, 16000)
        assert abs(w.getnframes() - 8000) <= 1
        peak = max(abs(s) for s in array.array("h", w.readframes(w.getnframes())))
    assert 0.75 * 32767 < peak <= 0.8 * 32767 + 1   # normalised, with headroom


def test_clips_are_grouped_by_voice_and_wrong_formats_skipped(tmp_path):
    for name in ("v1_01.wav", "v1_02.wav", "v2_01.wav"):
        _write_wav(tmp_path / name, rate=16000, channels=1)
    _write_wav(tmp_path / "v3_01.wav", rate=44100, channels=1)   # not converted: ignored
    voices = sim_nodes.load_voices(tmp_path)
    assert [len(v) for v in voices] == [2, 1]
    assert sim_nodes.load_voices(tmp_path / "missing") == []


async def test_a_worker_with_a_voice_speaks_whole_lines():
    node = sim_nodes.SimNode(1, talker=True, rng=random.Random(1))
    line = bytes(range(256)) * 10          # 2560 bytes = 4 frames
    node.clips = [line]
    node.talking = True
    node.line_done = asyncio.Event()
    frames = [node._audio_frame() for _ in range(4)]
    assert b"".join(frames) == line
    assert all(len(f) == protocol.AUDIO_FRAME_BYTES for f in frames)
    assert node.line_done.is_set()
    assert node.gap > 0                    # then a pause before the next line

    quiet = sim_nodes.SimNode(2, talker=False, rng=random.Random(1))
    quiet.clips = [line]
    assert quiet._audio_frame() != line[:protocol.AUDIO_FRAME_BYTES]   # not speaking: tone/background
    quiet.control = protocol.CONTROL_STREAM                            # SOS or emergency listen
    assert quiet._audio_frame() == line[:protocol.AUDIO_FRAME_BYTES]
