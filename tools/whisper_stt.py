"""
Persistent offline speech-to-text worker for Siku using faster-whisper.
Protocol: newline-delimited JSON over stdin/stdout.
  Startup: prints {"ready": true, "model": "..."} once loaded.
  Request: {"wav": "C:\\path\\to\\audio.wav"}
  Response: {"ok": true, "text": "..."} or {"ok": false, "error": "..."}
"""

import json
import os
import sys

def load_model():
    from faster_whisper import WhisperModel

    env_model = os.environ.get("SIKU_WHISPER_MODEL", "").strip()
    candidates = [env_model] if env_model else ["tiny", "base", "small"]
    last_err = None
    for name in candidates:
        if not name:
            continue
        try:
            m = WhisperModel(name, device="cpu", compute_type="int8", cpu_threads=4, local_files_only=True)
            return m, name
        except Exception as exc:
            last_err = exc
    raise RuntimeError(f"No cached faster-whisper model found ({last_err})")

def main():
    try:
        model, model_name = load_model()
        sys.stdout.write(json.dumps({"ready": True, "model": model_name}) + "\n")
        sys.stdout.flush()
    except Exception as exc:
        sys.stdout.write(json.dumps({"ready": False, "error": str(exc)}) + "\n")
        sys.stdout.flush()
        return 1

    prompt = (
        "Siku, hey Siku, my name is Lucky, Tomesh, open Chrome, Downloads, Notepad, "
        "Calculator, play music, close tab, volume up, volume down, mute, screenshot, "
        "remind me, shutdown, restart, remember that, forget, system info."
    )

    for raw in sys.stdin:
        raw = raw.strip()
        if not raw:
            continue
        try:
            req = json.loads(raw)
        except Exception as exc:
            sys.stdout.write(json.dumps({"ok": False, "error": str(exc)}) + "\n")
            sys.stdout.flush()
            continue

        if req.get("cmd") == "quit":
            break

        wav_path = req.get("wav", "")
        if not wav_path or not os.path.exists(wav_path):
            sys.stdout.write(json.dumps({"ok": False, "error": "WAV file missing"}) + "\n")
            sys.stdout.flush()
            continue

        try:
            segs, _info = model.transcribe(
                wav_path,
                language="en",
                beam_size=1,
                best_of=1,
                temperature=0.0,
                vad_filter=True,
                vad_parameters={"min_silence_duration_ms": 400},
                condition_on_previous_text=False,
                initial_prompt=prompt,
            )
            text = " ".join(s.text.strip() for s in segs if s.text and s.text.strip()).strip()
            # Filter common Whisper silence hallucinations
            if text.lower() in {"thank you.", "thanks for watching.", "you", ".", "...", "bye."}:
                text = ""
            sys.stdout.write(json.dumps({"ok": True, "text": text}) + "\n")
        except Exception as exc:
            sys.stdout.write(json.dumps({"ok": False, "error": str(exc)}) + "\n")
        sys.stdout.flush()

    return 0

if __name__ == "__main__":
    raise SystemExit(main())
