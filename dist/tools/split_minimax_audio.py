"""
Auto-split a single MiniMax Audio MP3/WAV (generated with <#2.0#> pause tags)
into individual named clips inside local_ai/voices/siku_hindi/ matching
assets/hindi_phrases.json.

Usage:
  Full file (all 169 phrases):
    python tools/split_minimax_audio.py path/to/minimax_full.mp3

  Or three batches (matches hindi_phrases_batch1.txt, batch2.txt & batch3.txt):
    python tools/split_minimax_audio.py path/to/batch1.wav --batch 1
    python tools/split_minimax_audio.py path/to/batch2.wav --batch 2
    python tools/split_minimax_audio.py path/to/batch3.wav --batch 3

Optional flags:
  --out DIR            Output folder (default: d:/idk/local_ai/voices/siku_hindi)
  --min-silence SEC    Minimum silence gap to split on (default: 1.2)
  --threshold DB       Silence threshold in dBFS (default: -38)
  --pad-ms MS          Keep small padding around each clip in ms (default: 80)
  --dry-run            Only inspect detected count vs expected count
"""

import argparse
import json
import os
import subprocess
import sys
from pathlib import Path

import av
import numpy as np


def decode_audio(path: str):
    """Decode any MP3/WAV/OGG to mono float32 numpy array + sample rate."""
    container = av.open(path)
    resampler = av.AudioResampler(format="flt", layout="mono", rate=24000)
    chunks = []
    for frame in container.decode(audio=0):
        for res in resampler.resample(frame):
            arr = res.to_ndarray()
            chunks.append(arr.reshape(-1))
    container.close()
    if not chunks:
        raise RuntimeError(f"No audio decoded from {path}")
    return np.concatenate(chunks).astype(np.float32), 24000


def detect_speech_segments(samples: np.ndarray, sr: int, min_silence_s: float, threshold_db: float, pad_ms: int):
    """Find non-silent speech intervals separated by >= min_silence_s silence."""
    frame_len = int(sr * 0.02)  # 20 ms windows
    n_frames = len(samples) // frame_len
    if n_frames == 0:
        return []

    reshaped = samples[: n_frames * frame_len].reshape(n_frames, frame_len)
    rms = np.sqrt(np.mean(reshaped * reshaped, axis=1) + 1e-12)
    db = 20.0 * np.log10(rms)
    is_silent = db < threshold_db

    min_sil_frames = max(1, int(min_silence_s / 0.02))
    segments = []
    in_speech = False
    start = 0
    sil_run = 0

    for i, silent in enumerate(is_silent):
        if not in_speech:
            if not silent:
                in_speech = True
                start = i
                sil_run = 0
        else:
            if silent:
                sil_run += 1
                if sil_run >= min_sil_frames:
                    end = i - sil_run + 1
                    if end > start:
                        segments.append((start * frame_len, end * frame_len))
                    in_speech = False
                    sil_run = 0
            else:
                sil_run = 0

    if in_speech:
        end = n_frames
        if sil_run > 0:
            end = max(start + 1, n_frames - sil_run)
        segments.append((start * frame_len, end * frame_len))

    # Drop tiny noise blips (< 180 ms)
    min_seg_samples = int(sr * 0.18)
    pad_samples = int(sr * (pad_ms / 1000.0))
    cleaned = []
    for s, e in segments:
        if e - s < min_seg_samples:
            continue
        cleaned.append((max(0, s - pad_samples), min(len(samples), e + pad_samples)))
    return cleaned


def auto_tune_segments(samples: np.ndarray, sr: int, expected: int, min_silence_s: float, threshold_db: float, pad_ms: int):
    """Try user params first, then gently sweep min_silence to hit exact expected count."""
    segs = detect_speech_segments(samples, sr, min_silence_s, threshold_db, pad_ms)
    if len(segs) == expected:
        return segs, min_silence_s, threshold_db

    for ms in (1.4, 1.5, 1.6, 1.7, 1.1, 1.0, 0.9, 1.8, 1.9, 0.8):
        cand = detect_speech_segments(samples, sr, ms, threshold_db, pad_ms)
        if len(cand) == expected:
            return cand, ms, threshold_db

    for db in (-35.0, -40.0, -32.0, -42.0):
        for ms in (1.2, 1.4, 1.5, 1.0, 1.6, 0.9):
            cand = detect_speech_segments(samples, sr, ms, db, pad_ms)
            if len(cand) == expected:
                return cand, ms, db

    return segs, min_silence_s, threshold_db


def write_mp3_clip(samples: np.ndarray, sr: int, out_path: Path):
    """Encode float32 mono samples to clean 128 kbps MP3 via ffmpeg (or WAV fallback)."""
    pcm = np.clip(samples * 32767.0, -32768, 32767).astype(np.int16).tobytes()
    cmd = [
        "ffmpeg", "-y", "-hide_banner", "-loglevel", "error",
        "-f", "s16le", "-ar", str(sr), "-ac", "1", "-i", "pipe:0",
        "-codec:a", "libmp3lame", "-b:a", "96k",
        str(out_path),
    ]
    res = subprocess.run(cmd, input=pcm, check=False)
    if res.returncode != 0:
        raise RuntimeError(f"ffmpeg failed for {out_path}")


def main():
    parser = argparse.ArgumentParser(description="Split MiniMax batch audio into Siku Hindi clips.")
    parser.add_argument("audio", help="Input MP3/WAV file downloaded from MiniMax Audio")
    parser.add_argument("--json", default=r"d:\idk\assets\hindi_phrases.json", help="Phrase manifest JSON")
    parser.add_argument("--out", default=r"d:\idk\local_ai\voices\siku_hindi", help="Output folder")
    parser.add_argument("--batch", type=int, choices=[0, 1, 2, 3], default=0, help="0=all, 1=batch1, 2=batch2, 3=batch3")
    parser.add_argument("--min-silence", type=float, default=1.2, help="Min silence gap (seconds)")
    parser.add_argument("--threshold", type=float, default=-38.0, help="Silence threshold (dBFS)")
    parser.add_argument("--pad-ms", type=int, default=80, help="Keep padding around each clip (ms)")
    parser.add_argument("--dry-run", action="store_true", help="Check segment count without exporting")
    args = parser.parse_args()

    if not os.path.exists(args.audio):
        print(f"ERROR: Audio file not found: {args.audio}")
        return 1

    data = json.loads(Path(args.json).read_text(encoding="utf-8"))
    phrases = data["phrases"]
    split_idx = data["meta"].get("batch_split_index", 84)
    b3_idx = data["meta"].get("batch3_start_index", len(phrases))
    if args.batch == 1:
        phrases = phrases[:split_idx]
    elif args.batch == 2:
        phrases = phrases[split_idx:b3_idx]
    elif args.batch == 3:
        phrases = phrases[b3_idx:]

    expected = len(phrases)
    print(f"Decoding {args.audio} (expecting {expected} clips)...")
    samples, sr = decode_audio(args.audio)
    dur = len(samples) / sr
    print(f"Audio length: {dur:.2f}s at {sr} Hz")

    segs, used_ms, used_db = auto_tune_segments(samples, sr, expected, args.min_silence, args.threshold, args.pad_ms)
    print(f"Detected {len(segs)} clips (min_silence={used_ms:.2f}s, threshold={used_db:.1f} dBFS)")

    if len(segs) != expected:
        print(f"WARNING: Found {len(segs)} clips but expected {expected}!")
        print("Try adjusting --min-silence (e.g. 0.9 or 1.6) or --threshold (e.g. -34 or -42).")
        if not args.dry_run:
            print("Aborting export to avoid misnamed files. Pass --dry-run to inspect.")
            return 2

    if args.dry_run:
        for i, (s, e) in enumerate(segs[:10]):
            print(f"  [{i+1:03d}] {s/sr:6.2f}s -> {e/sr:6.2f}s ({(e-s)/sr:.2f}s)")
        if len(segs) > 10:
            print(f"  ... ({len(segs)-10} more)")
        return 0

    out_dir = Path(args.out)
    out_dir.mkdir(parents=True, exist_ok=True)
    for phrase, (s, e) in zip(phrases, segs):
        out_file = out_dir / phrase["file"]
        write_mp3_clip(samples[s:e], sr, out_file)

    print(f"Done! Saved {len(phrases)} clips to {out_dir}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
