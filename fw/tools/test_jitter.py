"""Compile and run the real jitter logic with a deterministic clock; no ESP32 needed."""

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default=os.environ.get("CC", "gcc"))
    args = parser.parse_args()
    compiler = shutil.which(args.cc)
    if compiler is None:
        parser.error("C compiler not found; pass --cc /path/to/gcc")
    root = Path(__file__).resolve().parents[1]
    environment = dict(os.environ)
    environment["PATH"] = str(Path(compiler).parent) + os.pathsep + environment.get("PATH", "")
    with tempfile.TemporaryDirectory(prefix="oratio-jitter-") as temporary:
        for delay in (40, 60, 80):
            executable = Path(temporary) / f"jitter-{delay}.exe"
            command = [compiler, "-std=c11", "-Wall", "-Wextra", "-Wconversion", "-Wshadow", "-Werror", "-O2",
                       f"-DJITTER_PREFILL_MS={delay}", "-I", str(root / "test/host_jitter/stubs"),
                       "-I", str(root / "lib/audio"), str(root / "lib/audio/jitter_buffer.c"),
                       str(root / "test/host_jitter/test_jitter_buffer.c"), "-o", str(executable)]
            subprocess.run(command, check=True, env=environment)
            print(f"Prefill {delay} ms:", flush=True)
            subprocess.run([str(executable)], check=True, env=environment)
        executable = Path(temporary) / "jitter-task.exe"
        command = [compiler, "-std=c11", "-Wall", "-Wextra", "-Wconversion", "-Wshadow", "-Werror", "-O2",
                   "-I", str(root / "test/host_jitter/stubs"), "-I", str(root / "lib/audio"),
                   str(root / "lib/audio/jitter_buffer.c"), str(root / "lib/audio/jitter_task.c"),
                   str(root / "test/host_jitter/test_jitter_task.c"), "-o", str(executable)]
        subprocess.run(command, check=True, env=environment)
        subprocess.run([str(executable)], check=True, env=environment)

        executable = Path(temporary) / "audio-startup.exe"
        command = [compiler, "-std=c11", "-Wall", "-Wextra", "-Wconversion", "-Wshadow", "-Werror", "-O2",
                   "-DAPP_AUDIO_STREAM=1", "-I", str(root / "test/host_jitter/stubs"),
                   "-I", str(root / "lib/audio"), "-I", str(root / "lib/network"), "-I", str(root / "src"),
                   str(root / "src/audio_app.c"), str(root / "test/host_jitter/test_audio_startup.c"),
                   "-o", str(executable)]
        subprocess.run(command, check=True, env=environment)
        for fail_step in range(11):
            subprocess.run([str(executable), str(fail_step)], check=True, env=environment)
        print("PASS: full pipeline startup and 10 injected allocation/driver/task failures", flush=True)


if __name__ == "__main__":
    main()
