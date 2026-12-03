# Jitter buffer implementation and testing

The receiver holds audio briefly, restores sequence order, and discards late packets.
Playback and the wire protocol are unchanged.

```text
network validation -> jitter_packet_t message buffer -> jitter task
                   -> audio_frame_t message buffer -> playback -> I2S
```

## Behavior

- Start with a 60 ms hold and eight reorder slots. Release one full 320-sample
  frame every 20 ms. The hold is not an end-to-end latency guarantee.
- During prefill, accept earlier sequences within three frames of the first
  packet without extending the initial deadline. Sequence arithmetic wraps at 16 bits.
- Accept one sender at a time. Drop competing senders rather than combining their
  sequence spaces. After 100 ms without accepted audio, finish buffered audio and
  release the sender. The next talk burst starts a new prefill.
- At a missing frame's deadline, emit silence and move on. Duplicates and packets
  processed at or after their deadline are dropped. Processing time includes time
  spent waiting in the input buffer.
- Reject short/empty frames on this path; direct playback still accepts its existing
  frame sizes. Frames beyond the eight-slot window are dropped. Inactivity permits
  recovery after a sequence restart or large discontinuity.
- Skip entirely missed deadlines after a task stall; never send a catch-up burst.
- Input holds eight records; output holds one frame. Both sends are nonblocking.
  A full buffer drops the new record. Playback/DMA may already contain audio that
  the jitter task cannot retract.
- Wi-Fi disconnect and socket recovery advance a reset generation. The jitter task
  resets its own state and ignores queued records from older generations. No live
  message buffer is reset from another task.

There is no talk-burst identifier in the existing protocol. Short PTT pauses and
delayed packets around sender restart remain ambiguous. Long streams may require
occasional recovery because sender and receiver clocks drift; adaptive buffering,
resampling, retransmission, and mixing are outside this implementation.

## Code and ownership

`lib/audio/jitter_buffer.c` contains the fixed-storage algorithm. It receives time
as an argument and has no RTOS or hardware dependency. `jitter_task.c` supplies
the monotonic clock and owns all buffer state. It runs on core 1 at priority 3,
with a 4096-byte stack, and yields after a bounded input batch.

Each message buffer has one writer and one reader. Startup allocates buffers and
tasks; streaming performs no heap allocation. The core's eight PCM slots require
about 5.2 KB, with another roughly 5.3 KB for ingress and 0.65 KB for output,
plus the task stack, working frames, control structures, and existing playback/DMA storage.
Use `sizeof` for actual capacities; each message also needs FreeRTOS length overhead.

Networking offers `network_task_start_buffered()` for ingress records containing
sender ID, arrival time, generation, and the existing frame. `network_task_start()`
retains the direct frame contract for existing tests and bypass measurements.
The jitter task always outputs ordinary `audio_frame_t` records.

`src/audio_app.c` starts the complete capture/network/jitter/playback pipeline.
Buffers live until reboot. After partial task startup, errors require reboot because
the existing capture and playback tasks have no stop API. Never free a live task's
buffer or close its output driver.

The two-second summary reports accepted/released frames, silence, late/duplicate
packets, out-of-window packets, competing senders, invalid records, missed slots,
resets, output drops, stale-generation records, and free task stack.

## Host tests

From `fw/`, with Python and a C11 GCC-compatible compiler:

```sh
python tools/test_jitter.py
# Windows example when GCC is not on PATH:
python tools/test_jitter.py --cc C:/msys64/ucrt64/bin/gcc.exe
```

The runner compiles the actual ordering module with warnings treated as errors and
runs deterministic tests at 40, 60, and 80 ms prefill. Each includes 10,000 frames
with 10% loss, reordered pairs, and sequence wraparound. Additional cases cover
deadline boundaries, duplicates, full windows, competing senders, invalid frames,
processing delay, inactivity, prefill limits, and scheduling stalls.

The actual task loop also runs against a small deterministic message-buffer/clock
harness: startup errors, reordered input, silence, blocked output, reset generation,
wraparound, and inactivity. This verifies task decisions, not real RTOS scheduling.

The application startup test injects ten allocation, driver, and task failures.
It checks cleanup before tasks start, retention of resources owned by running tasks,
and rejection of repeated startup after mesh initialization.

## Firmware builds

Use PlatformIO Core 6.1.19 and the platform pinned in `platformio.ini`:

Keep the PlatformIO tool cache outside a Git checkout. If using a repository-local
`PLATFORMIO_CORE_DIR`, also set `GIT_CEILING_DIRECTORIES` to that cache directory.
The existing IoT Bridge dependency applies bundled ESP-IDF patches with `git apply`;
discovering the application repository from inside the SDK can silently skip those
patches and cause an `ip_napt_table_clear` link failure. This affects local tool
setup, not the jitter implementation or wire protocol.

```sh
pio run -e root -e node -e esp32-s3-n8r8
pio run -e audio_root -e audio_node -e audio_node_bypass
pio test -e node_test -f test_102_mesh -f test_106_udp -f test_109_heartbeat -f test_113_relay -f test_155_protocol --without-uploading --without-testing
pio test -e esp32-s3-n8r8 -f test_157_audio_capture -f test_audio -f test_audio_loopback --without-uploading --without-testing
pio test -e node_test -f test_jitter_buffer --without-uploading --without-testing
pio test -e audio_network_test -f test_audio_network --without-uploading --without-testing
```

Normal root/node configurations retain their blink entry point. `audio_root` and
`audio_node` select the full PTT application. `audio_node_bypass` uses the same
one-frame output capacity without jitter processing. Configure the existing router
credentials and gateway address for the test network before deploying.

Azure Pipelines files are unchanged; run the host tests explicitly before review.

## Hardware validation

Compilation alone is not a hardware test pass. With a connected S3:

```sh
pio test -e node_test -f test_jitter_buffer --upload-port <port> --test-port <port>
pio test -e audio_network_test -f test_audio_network --upload-port <port> --test-port <port>
```

The first test uses real FreeRTOS message buffers to check ordering, a missing frame,
reset generation, and recovery after blocking the output consumer. The second checks
full pipeline startup and leaves PTT audio running; its Unity pass does not establish
audible delivery or successful mesh association.

For listening tests, flash `audio_root` and `audio_node`, run the existing gateway,
and exercise PTT in both directions. Compare with `audio_node_bypass` under the same
topology and volume. Repeat at 40/60/80 ms by adding `-D JITTER_PREFILL_MS=40` or `80`
to a local environment that inherits the audio environment's existing build flags.

Test one-hop and 3+ hops, deliberate delay/reordering/duplicates and 10% loss,
alternating and overlapping speakers, brief/long PTT pauses, sender restart, and
receiver reconnect. Run at least ten minutes to check drift and memory stability.
Record added audible latency with a repeatable signal and recording, late drops,
silence, overflows, resets, and stack headroom. Silence replaces lost audio; it does
not recover speech that never arrived.

## Verification record

- Host algorithm: ten suites passed at each of 40/60/80 ms, including 30,000
  simulated frames in total.
- Host task: startup, ordering, silence, backpressure, resets, wraparound, and
  inactivity passed using the actual task implementation.
- Host application startup: success and ten injected failure paths passed.
- Firmware compilation: all six environments passed (`root`, `node`,
  `esp32-s3-n8r8`, `audio_root`, `audio_node`, and `audio_node_bypass`).
  All images fit the existing 1 MiB application partition; the largest is
  `audio_node` at 958,336 bytes.
- Firmware test compilation: all eight existing network/audio targets and both
  new targets (`test_jitter_buffer`, `test_audio_network`) passed. These were
  build-only checks, with no upload or on-device execution.
- On-device execution, audible latency, multi-hop quality, and stack headroom:
  pending hardware access.
