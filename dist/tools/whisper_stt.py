"""
Persistent offline bilingual (Hindi + English) speech-to-text worker for Siku
using faster-whisper.

Protocol: newline-delimited JSON over stdin/stdout.
  Startup:  prints {"ready": true, "model": "..."} once loaded.
  Request:  {"wav": "C:\\path\\to\\audio.wav", "lang": "auto|hi|en"}
  Response: {"ok": true, "text": "...", "lang": "hi", "prob": 0.98}
            or {"ok": false, "error": "..."}
"""

import json
import os
import sys

def load_model():
    from faster_whisper import WhisperModel

    env_model = os.environ.get("SIKU_WHISPER_MODEL", "").strip()
    # Prefer "small" because "tiny" cannot transcribe Devanagari Hindi reliably;
    # fall back gracefully if only base/tiny is cached.
    candidates = [env_model] if env_model else ["small", "base", "tiny"]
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
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    if hasattr(sys.stdin, "reconfigure"):
        sys.stdin.reconfigure(encoding="utf-8", errors="replace")
    try:
        model, model_name = load_model()
        sys.stdout.write(json.dumps({"ready": True, "model": model_name}) + "\n")
        sys.stdout.flush()
    except Exception as exc:
        sys.stdout.write(json.dumps({"ready": False, "error": str(exc)}) + "\n")
        sys.stdout.flush()
        return 1

    default_lang = os.environ.get("SIKU_WHISPER_LANG", "auto").strip().lower()
    prompt_hi = (
        "नमस्ते सीकू, मेरा नाम लकी है, टोमेश, आप कैसे हो, क्या आपने डिनर कर लिया, "
        "क्रोम खोलो, डाउनलोड्स, नोटपैड, कैलकुलेटर, गाना चलाओ, टैब बंद करो, "
        "वॉल्यूम बढ़ाओ, वॉल्यूम कम करो, म्यूट, स्क्रीनशॉट, रिमाइंडर सेट करो।"
    )
    prompt_en = (
        "Siku, hey Siku, my name is Lucky, Tomesh, open Chrome, Downloads, Notepad, "
        "Calculator, play music, close tab, volume up, volume down, mute, screenshot, "
        "remind me, shutdown, restart, remember that, forget, system info."
    )
    prompt_auto = prompt_hi + " " + prompt_en

    hallucinations = {
        "thank you.", "thank you", "thanks for watching.", "you", ".", "...", "bye.",
        "धन्यवाद।", "धन्यवाद", "शुक्रिया।", "शुक्रिया", "अलविदा।",
    }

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

        req_lang = str(req.get("lang") or default_lang).strip().lower()
        if req_lang in ("", "auto", "both"):
            lang_arg = None
            prompt = prompt_auto
        elif req_lang.startswith("hi"):
            lang_arg = "hi"
            prompt = prompt_hi
        else:
            lang_arg = "en"
            prompt = prompt_en

        try:
            segs, info = model.transcribe(
                wav_path,
                language=lang_arg,
                task="transcribe",
                beam_size=1,
                best_of=1,
                temperature=0.0,
                repetition_penalty=1.15,
                no_repeat_ngram_size=3,
                vad_filter=True,
                vad_parameters={"min_silence_duration_ms": 400},
                condition_on_previous_text=False,
                initial_prompt=prompt,
            )
            text = " ".join(s.text.strip() for s in segs if s.text and s.text.strip()).strip()
            if text.lower() in hallucinations:
                text = ""
            resp = {
                "ok": True,
                "text": text,
                "lang": getattr(info, "language", ""),
                "prob": round(float(getattr(info, "language_probability", 0.0)), 3),
            }
            sys.stdout.write(json.dumps(resp, ensure_ascii=False) + "\n")
        except Exception as exc:
            sys.stdout.write(json.dumps({"ok": False, "error": str(exc)}) + "\n")
        sys.stdout.flush()

    return 0

if __name__ == "__main__":
    raise SystemExit(main())
