#!/usr/bin/env python3
"""PC audio bridge for the phone running in QEMU.

QEMU has no sound hardware, so the firmware (CONFIG_PHONE_AUDIO_BRIDGE) connects to this
program during a call: it sends the speaker audio here and gets the microphone audio back,
both raw 16 kHz, 16-bit, mono, in 20 ms frames. Uses PipeWire/PulseAudio (parec/pacat), or
ALSA (arecord/aplay) when those are missing.

    tools/audio_bridge.py                     your default microphone and speakers
    tools/audio_bridge.py --tone 440          send a test tone instead of the microphone
    tools/audio_bridge.py --record call.wav   also save what the far end says

Leave it running; it serves one call after the other. Ctrl-C quits.
"""
import argparse
import math
import shutil
import socket
import struct
import subprocess
import sys
import threading
import time
import wave

RATE = 16000
FRAME = 640  # bytes per 20 ms


def audio_cmds(latency_ms):
    if shutil.which("parec") and shutil.which("pacat"):
        common = ["--raw", "--format=s16le", f"--rate={RATE}", "--channels=1", f"--latency-msec={latency_ms}"]
        return ["parec", *common], ["pacat", *common]
    if shutil.which("arecord") and shutil.which("aplay"):
        common = ["-q", "-t", "raw", "-f", "S16_LE", "-r", str(RATE), "-c", "1", "-B", str(latency_ms * 1000)]
        return ["arecord", *common], ["aplay", *common]
    sys.exit("need parec/pacat (PipeWire or PulseAudio) or arecord/aplay (ALSA)")


def level(chunk):
    n = len(chunk) // 2
    if n == 0:
        return 0.0
    s = struct.unpack(f"<{n}h", chunk[: n * 2])
    return math.sqrt(sum(x * x for x in s) / n) / 32768


def serve(conn, args):
    rec_cmd, play_cmd = audio_cmds(args.latency)
    stop = threading.Event()
    stats = {"in": 0, "out": 0, "peak": 0.0}
    procs = []

    def mic():
        try:
            if args.tone:
                phase, step = 0.0, 2 * math.pi * args.tone / RATE
                t_next = time.monotonic()
                while not stop.is_set():
                    samples = []
                    for _ in range(FRAME // 2):
                        samples.append(int(8000 * math.sin(phase)))
                        phase += step
                    conn.sendall(struct.pack(f"<{FRAME // 2}h", *samples))
                    stats["out"] += 1
                    t_next += 0.02
                    time.sleep(max(0, t_next - time.monotonic()))
            else:
                p = subprocess.Popen(rec_cmd, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
                procs.append(p)
                while not stop.is_set():
                    chunk = p.stdout.read(FRAME)
                    if not chunk:
                        break
                    conn.sendall(chunk)
                    stats["out"] += 1
        except OSError:
            pass
        stop.set()

    speaker = None
    if not args.mute:
        speaker = subprocess.Popen(play_cmd, stdin=subprocess.PIPE, stderr=subprocess.DEVNULL)
        procs.append(speaker)
    wav = None
    if args.record:
        wav = wave.open(args.record, "wb")
        wav.setnchannels(1)
        wav.setsampwidth(2)
        wav.setframerate(RATE)

    threading.Thread(target=mic, daemon=True).start()
    t_report = time.monotonic()
    try:
        while not stop.is_set():
            data = conn.recv(4096)
            if not data:
                break
            stats["in"] += len(data) / FRAME
            stats["peak"] = max(stats["peak"], level(data))
            if speaker:
                speaker.stdin.write(data)
                speaker.stdin.flush()
            if wav:
                wav.writeframes(data)
            if time.monotonic() - t_report >= 5:
                t_report = time.monotonic()
                print(f"  phone -> PC {stats['in']:.0f} frames, PC -> phone {stats['out']} frames, "
                      f"far-end level {stats['peak']:.3f}", flush=True)
                stats["peak"] = 0.0
    except OSError:
        pass
    stop.set()
    for p in procs:
        p.kill()
    if wav:
        wav.close()
        print(f"  saved {args.record}")
    conn.close()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", type=int, default=7000)
    ap.add_argument("--tone", type=float, metavar="HZ", help="send a sine tone instead of the microphone")
    ap.add_argument("--record", metavar="WAV", help="save the far end's audio to this file")
    ap.add_argument("--mute", action="store_true", help="do not play to the speakers")
    ap.add_argument("--latency", type=int, default=60, metavar="MS", help="sound device buffer (default 60)")
    ap.add_argument("--once", action="store_true", help="quit after one call")
    args = ap.parse_args()

    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("127.0.0.1", args.port))  # QEMU reaches this as 10.0.2.2
    srv.listen(1)
    src = f"tone {args.tone:g} Hz" if args.tone else "microphone"
    print(f"audio bridge on port {args.port} ({src}); waiting for a call...", flush=True)
    try:
        while True:
            conn, _ = srv.accept()
            conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            print("call audio connected", flush=True)
            serve(conn, args)
            print("call audio ended", flush=True)
            if args.once:
                break
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
