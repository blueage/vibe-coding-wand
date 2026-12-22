#!/usr/bin/env python3
"""TR205 pen -> local STT -> Hermes Agent bridge.

Runs under the Hermes Python runtime (for faster-whisper) and exposes a tiny
HTTP API consumed by the pen's helper over the Tailscale SOCKS5 proxy:

  GET  /ping
  POST /api/v1/ask          JSON: {"text": "...", "reset_session": false}
  POST /api/v1/ask_audio    raw WAV (16 kHz mono S16_LE; other formats via ffmpeg)

Responses are JSON:
  {"ok": true, "recognized": "...", "reply": "...", "session_id": "..."}
  {"ok": false, "error": "..."}
"""
import asyncio
import base64
import json
import logging
import os
import pathlib
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
import http.server
import urllib.parse
import uuid

ROOT = pathlib.Path(__file__).resolve().parent.parent
HERMES_HOME = os.environ.get("HERMES_HOME", "/home/bluez/.hermes")
HERMES_ROOT_HOME = HERMES_HOME
HERMES_AGENT = pathlib.Path(HERMES_HOME) / "hermes-agent"
SESSION_FILE = ROOT / "measurements" / "hermes_pen_session.txt"
HERMES_BIN = shutil.which("hermes") or "/home/bluez/.local/bin/hermes"

# Activate Hermes's runtime venv (faster-whisper etc.) before importing.
sys.path.insert(0, str(HERMES_AGENT))
os.environ["HERMES_HOME"] = HERMES_HOME
try:
    import hermes_bootstrap  # noqa: F401
except Exception as exc:  # pragma: no cover
    logging.warning("hermes_bootstrap import failed: %s", exc)

logging.basicConfig(
    level=logging.INFO,
    format="%(asctime)s %(levelname)s %(message)s",
)
LOG = logging.getLogger("hermes-bridge")
logging.getLogger("websockets").setLevel(logging.WARNING)

STT_BACKEND = os.environ.get("HERMES_STT_BACKEND", "sensevoice").strip().lower()
# faster-whisper fallback settings (HERMES_STT_BACKEND=whisper)
STT_MODEL_NAME = os.environ.get("HERMES_STT_MODEL", "small")
STT_LANG = os.environ.get("HERMES_STT_LANG", "zh").strip() or None
STT_INITIAL_PROMPT = os.environ.get("HERMES_STT_PROMPT", "以下是普通话对话，请使用简体中文转写。")
STT_BEAM_SIZE = max(1, int(os.environ.get("HERMES_STT_BEAM", "1")))
# SenseVoice (sherpa-onnx) settings: fast, accurate Chinese local STT
SENSEVOICE_MODEL = os.environ.get(
    "HERMES_SENSEVOICE_MODEL",
    "/home/bluez/.cache/sherpa-onnx/sense-voice/model.int8.onnx")
SENSEVOICE_TOKENS = os.environ.get(
    "HERMES_SENSEVOICE_TOKENS",
    "/home/bluez/.cache/sherpa-onnx/sense-voice/tokens.txt")
SENSEVOICE_LANG = os.environ.get("HERMES_SENSEVOICE_LANG", "zh").strip()
SENSEVOICE_THREADS = max(1, int(os.environ.get("HERMES_SENSEVOICE_THREADS", "4")))
# Volcengine Doubao real-time ASR (流式语音识别 2.0) via WebSocket.
VOLC_API_KEY = os.environ.get("HERMES_VOLC_API_KEY", "").strip()
VOLC_REALTIME_URL = os.environ.get(
    "HERMES_VOLC_REALTIME_URL",
    "wss://openspeech.bytedance.com/api/v3/speech-to-text/realtime").strip()
VOLC_ASR_MODEL = os.environ.get("HERMES_VOLC_ASR_MODEL", "seed-asr-realtime-2.0").strip()
VOLC_ASR_DELAY = os.environ.get("HERMES_VOLC_ASR_DELAY", "high").strip()
VOLC_ASR_TIMEOUT = float(os.environ.get("HERMES_VOLC_TIMEOUT", "30"))
HERMES_TIMEOUT = int(os.environ.get("HERMES_TIMEOUT", "120"))
HERMES_PROFILE = os.environ.get("HERMES_PROFILE", "jarvis").strip()
STT_CORRECTIONS_FILE = os.environ.get(
    "HERMES_STT_CORRECTIONS",
    str(ROOT / "scripts" / "stt_corrections.txt"))

try:
    from stt_correct import SttCorrector
    _stt_corrector = SttCorrector(STT_CORRECTIONS_FILE)
except Exception as _exc:  # optional; never block STT on correction setup
    logging.warning("STT corrector init failed: %s", _exc)

    class _NullCorrector:
        enabled = False

        def correct(self, text):
            return text, 0.0

    _stt_corrector = _NullCorrector()

_STT_LOCK = threading.Lock()
_ASK_LOCK = threading.Lock()
_model = None
_sv_recognizer = None


def get_sensevoice():
    global _sv_recognizer
    with _STT_LOCK:
        if _sv_recognizer is None:
            import sherpa_onnx
            LOG.info("loading SenseVoice %s (threads=%d lang=%s)",
                     SENSEVOICE_MODEL, SENSEVOICE_THREADS, SENSEVOICE_LANG or "auto")
            lang = "" if SENSEVOICE_LANG.lower() in ("", "auto", "none") else SENSEVOICE_LANG
            _sv_recognizer = sherpa_onnx.OfflineRecognizer.from_sense_voice(
                model=SENSEVOICE_MODEL,
                tokens=SENSEVOICE_TOKENS,
                num_threads=SENSEVOICE_THREADS,
                use_itn=True,
                language=lang,
                debug=False,
            )
            LOG.info("SenseVoice model loaded")
        return _sv_recognizer


def get_model():
    global _model
    with _STT_LOCK:
        if _model is None:
            from faster_whisper import WhisperModel
            LOG.info("loading faster-whisper model %s (int8, cpu)", STT_MODEL_NAME)
            _model = WhisperModel(STT_MODEL_NAME, device="cpu", compute_type="int8")
            LOG.info("whisper model loaded")
        return _model


def _postprocess_stt(text: str) -> str:
    # Common near-homophone for the agent name in Chinese speech.
    text = re.sub(r"(?i)(?<![A-Za-z])javis(?![A-Za-z])", "Jarvis", text)
    text = re.sub(r"(?i)(?<![A-Za-z])jarvis(?![A-Za-z])", "Jarvis", text)
    text = text.strip()
    # Discard noise that SenseVoice renders as bare punctuation.
    if not re.search(r"[A-Za-z0-9\u4e00-\u9fff]", text):
        return ""
    fixed, ms = _stt_corrector.correct(text)
    if fixed and fixed != text:
        LOG.info("stt corrected (%.2fms): %r -> %r", ms, text, fixed)
        text = fixed
    return text


_ADPCM_INDEX_TABLE = (-1, -1, -1, -1, 2, 4, 6, 8,
                      -1, -1, -1, -1, 2, 4, 6, 8)
_ADPCM_STEP_TABLE = (
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31,
    34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143,
    157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544,
    598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707,
    1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871,
    5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635,
    13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767,
)


class AdpcmDecoder:
    """Decodes the helper's 4-bit IMA ADPCM stream back to 16-bit mono PCM."""

    def __init__(self):
        self.predictor = 0
        self.index = 0

    def decode(self, data: bytes) -> bytes:
        out = bytearray()
        step_tbl = _ADPCM_STEP_TABLE
        idx_tbl = _ADPCM_INDEX_TABLE
        predictor = self.predictor
        index = self.index
        for byte in data:
            for code in (byte & 15, byte >> 4):
                step = step_tbl[index]
                delta = step >> 3
                if code & 4:
                    delta += step
                if code & 2:
                    delta += step >> 1
                if code & 1:
                    delta += step >> 2
                if code & 8:
                    predictor -= delta
                else:
                    predictor += delta
                if predictor > 32767:
                    predictor = 32767
                elif predictor < -32768:
                    predictor = -32768
                index += idx_tbl[code]
                if index < 0:
                    index = 0
                elif index > 88:
                    index = 88
                out += predictor.to_bytes(2, "little", signed=True)
        self.predictor = predictor
        self.index = index
        return bytes(out)


def _preview_stt(text: str) -> str:
    """Lightweight correction for live partial transcripts (no logging)."""
    text = re.sub(r"(?i)(?<![A-Za-z])javis(?![A-Za-z])", "Jarvis", text)
    text = text.strip()
    if not re.search(r"[A-Za-z0-9\u4e00-\u9fff]", text):
        return ""
    try:
        fixed, _ms = _stt_corrector.correct(text)
        if fixed:
            text = fixed
    except Exception:
        pass
    return text


def transcribe_sensevoice(path: str):
    import wave
    import numpy as np
    rec = get_sensevoice()
    with wave.open(path, "rb") as w:
        sr = w.getframerate()
        ch = w.getnchannels()
        sw = w.getsampwidth()
        nframes = w.getnframes()
        raw = w.readframes(nframes)
    if sr != 16000 or ch != 1 or sw != 2:
        raise ValueError(f"unsupported wav format: {sr}Hz {ch}ch {sw * 8}bit")
    samples = np.frombuffer(raw, dtype=np.int16).astype(np.float32)
    rms = float(np.sqrt(np.mean(samples * samples))) if samples.size else 0.0
    peak = int(np.max(np.abs(samples))) if samples.size else 0
    duration = nframes / float(sr)
    LOG.info("audio stats %.2fs rms=%.0f peak=%d", duration, rms, peak)
    if rms < 200.0 or peak < 500:
        LOG.info("transcribed %.2fs audio (sensevoice) skipped: too quiet", duration)
        return ""
    audio = samples / 32768.0
    with _STT_LOCK:
        stream = rec.create_stream()
        stream.accept_waveform(16000, audio)
        rec.decode_stream(stream)
        res = stream.result
        text = (getattr(res, "text", None) or "").strip()
    text = _postprocess_stt(text)
    LOG.info("transcribed %.2fs audio (sensevoice) text=%r", duration, text)
    return text


def transcribe_whisper(path: str):
    model = get_model()
    with _STT_LOCK:
        segments, info = model.transcribe(
            path,
            language=STT_LANG,
            vad_filter=True,
            beam_size=STT_BEAM_SIZE,
            best_of=1,
            temperature=0.0,
            condition_on_previous_text=False,
            without_timestamps=True,
            initial_prompt=STT_INITIAL_PROMPT or None,
        )
        text = "".join(seg.text for seg in segments).strip()
    LOG.info("transcribed %.2fs audio (whisper) lang=%s p=%.2f text=%r",
             info.duration, info.language, info.language_probability, text)
    return text


def transcribe_file(path: str):
    if STT_BACKEND == "whisper":
        return transcribe_whisper(path)
    try:
        return transcribe_sensevoice(path)
    except Exception as exc:
        LOG.warning("SenseVoice failed (%s); falling back to whisper", exc)
        return transcribe_whisper(path)


def normalize_audio(path: str) -> str:
    """Return a WAV path. Pen already sends WAV; non-WAV is converted via ffmpeg."""
    try:
        with open(path, "rb") as f:
            head = f.read(12)
        if len(head) >= 12 and head[:4] == b"RIFF" and head[8:12] == b"WAVE":
            return path
    except OSError:
        return path
    if not shutil.which("ffmpeg"):
        return path
    out = path + ".norm.wav"
    r = subprocess.run(
        ["ffmpeg", "-y", "-loglevel", "error", "-i", path,
         "-ar", "16000", "-ac", "1", "-c:a", "pcm_s16le", out],
        capture_output=True, timeout=60,
    )
    if r.returncode == 0 and os.path.exists(out):
        return out
    return path


def read_session():
    try:
        return SESSION_FILE.read_text(encoding="utf-8").strip()
    except OSError:
        return ""


def write_session(sid: str):
    if not sid:
        return
    SESSION_FILE.parent.mkdir(parents=True, exist_ok=True)
    tmp = SESSION_FILE.with_suffix(".tmp")
    tmp.write_text(sid + "\n", encoding="utf-8")
    os.replace(tmp, SESSION_FILE)


class ClientGone(Exception):
    """The pen closed the streaming HTTP response."""


_GATEWAY_LOCK = threading.Lock()


def hermes_profile_home() -> pathlib.Path:
    root = pathlib.Path(HERMES_ROOT_HOME)
    if HERMES_PROFILE and HERMES_PROFILE not in ("default",):
        cand = root / "profiles" / HERMES_PROFILE
        if cand.is_dir():
            return cand
    return root


def hermes_profile_name() -> str:
    return HERMES_PROFILE or "default"


def _emit_or_raise(emit, obj: dict):
    if not emit(obj):
        raise ClientGone()


async def _consume_events(client, sid: str, admission: str, emit, t0: float):
    timeout_s = float(os.environ.get("HERMES_STREAM_TIMEOUT", "180"))
    deadline = time.time() + timeout_s
    reply_parts = []
    reasoning_len = 0
    tools = []
    while True:
        remaining = deadline - time.time()
        if remaining <= 0:
            err = "等待 Jarvis 回复超时"
            _emit_or_raise(emit, {"event": "error", "message": err})
            return {"ok": False, "error": err, "session_id": sid}
        try:
            ev = await asyncio.wait_for(client.events.get(), remaining)
        except asyncio.TimeoutError:
            err = "等待 Jarvis 回复超时"
            _emit_or_raise(emit, {"event": "error", "message": err})
            return {"ok": False, "error": err, "session_id": sid}
        if isinstance(ev, Exception):
            err = "与 Hermes Gateway 的连接中断"
            LOG.warning("gateway event stream error: %r", ev)
            _emit_or_raise(emit, {"event": "error", "message": err})
            return {"ok": False, "error": err, "session_id": sid}
        if ev.get("method") != "event":
            continue
        params = ev.get("params") or {}
        if params.get("session_id") != sid:
            continue
        typ = params.get("type") or ""
        payload = params.get("payload") or {}
        ev_adm = params.get("admission_id") or payload.get("admission_id")
        if admission and ev_adm and ev_adm != admission:
            continue
        if typ == "reasoning.delta":
            delta = payload.get("text") or ""
            if isinstance(delta, str) and delta:
                reasoning_len += len(delta)
                _emit_or_raise(emit, {"event": "reasoning", "delta": delta})
        elif typ == "thinking.delta":
            text = payload.get("text") or ""
            if isinstance(text, str) and text.strip():
                _emit_or_raise(emit, {"event": "thinking", "text": text.strip()})
        elif typ == "tool.start":
            name = str(payload.get("name") or payload.get("tool_name") or "tool")
            ctx = payload.get("context") or payload.get("preview") or ""
            if not ctx:
                args = payload.get("args")
                if isinstance(args, dict):
                    for key in ("command", "path", "query", "url", "pattern"):
                        if args.get(key):
                            ctx = str(args.get(key))
                            break
                    else:
                        ctx = str(next(iter(args.values()), "")) if args else ""
            ctx = str(ctx).strip().replace("\n", " ")[:120]
            tools.append(name)
            _emit_or_raise(emit, {"event": "tool", "phase": "start", "name": name, "context": ctx})
        elif typ == "tool.complete":
            name = str(payload.get("name") or payload.get("tool_name") or "tool")
            ctx = str(payload.get("context") or "").strip().replace("\n", " ")[:120]
            _emit_or_raise(emit, {
                "event": "tool", "phase": "complete", "name": name,
                "context": ctx, "is_error": bool(payload.get("is_error")),
            })
        elif typ == "message.delta":
            delta = payload.get("text")
            if isinstance(delta, str) and delta:
                reply_parts.append(delta)
                _emit_or_raise(emit, {"event": "reply_delta", "delta": delta})
        elif typ == "message.complete":
            final = payload.get("text") or payload.get("content") or "".join(reply_parts)
            outcome = str(payload.get("outcome") or payload.get("status") or "")
            err_msg = payload.get("error")
            if err_msg or outcome in ("failed", "error", "cancelled", "interrupted", "unknown"):
                msg = str(err_msg or payload.get("warning") or f"Jarvis 未完成（{outcome or 'unknown'}）")
                LOG.warning("gateway turn failed session=%s outcome=%s error=%r", sid[:18], outcome, msg)
                _emit_or_raise(emit, {"event": "error", "message": msg})
                return {"ok": False, "error": msg, "session_id": sid}
            if not final:
                final = "".join(reply_parts)
            if not final:
                msg = "Jarvis 没有返回内容"
                _emit_or_raise(emit, {"event": "error", "message": msg})
                return {"ok": False, "error": msg, "session_id": sid}
            if len(final) > 6000:
                final = final[:6000] + "\n…（回复过长，已截断）"
            LOG.info("gateway turn done session=%s in %.1fs reply=%d chars reasoning=%d tools=%s",
                     sid[:18], time.time() - t0, len(final), reasoning_len, ",".join(tools) or "-")
            _emit_or_raise(emit, {"event": "done", "ok": True, "reply": final, "session_id": sid})
            return {"ok": True, "reply": final, "session_id": sid}
        elif typ in ("turn.error", "error"):
            msg = str(payload.get("message") or payload.get("error") or "Jarvis 报错")
            _emit_or_raise(emit, {"event": "error", "message": msg})
            return {"ok": False, "error": msg, "session_id": sid}
        # session.info / session.usage / agent.step / tool.generating / message.start etc. are ignored


async def _gateway_ask_async(text: str, emit):
    from hermes_cli.gateway_client import connect_gateway
    t0 = time.time()
    try:
        async with connect_gateway() as client:
            sid = None
            bot_chat = False
            try:
                listed = await client.rpc("session.list", title="Bot Chat")
                sessions = (listed or {}).get("sessions") or []
                if sessions:
                    cand = sessions[0].get("session_id")
                    if cand:
                        await client.rpc("session.resume", session_id=cand)
                        sid = cand
                        bot_chat = True
                        LOG.info("attached Jarvis Bot Chat %s", sid[:24])
            except Exception as exc:
                LOG.warning("Bot Chat lookup/resume failed: %r", exc)
            if bot_chat and sid:
                rec = await client.rpc(
                    "bot_relay.deliver",
                    id=uuid.uuid4().hex,
                    profile=hermes_profile_name(),
                    message=text,
                )
                admission = (rec or {}).get("admission_id")
                if not admission:
                    err = str((rec or {}).get("error") or (rec or {}).get("reason") or "Jarvis 拒绝了消息")
                    _emit_or_raise(emit, {"event": "error", "message": err})
                    return {"ok": False, "error": err, "session_id": sid}
                LOG.info("delivered to Bot Chat session=%s admission=%s status=%s",
                         sid[:18], admission, (rec or {}).get("status"))
                _emit_or_raise(emit, {"event": "question", "text": text, "session_id": sid})
                return await _consume_events(client, sid, admission, emit, t0)
            # Fallback if the profile has no canonical Bot Chat yet: a visible GUI session.
            saved = read_session()
            if saved:
                try:
                    await client.rpc("session.resume", session_id=saved)
                    sid = saved
                except Exception:
                    sid = None
            if not sid:
                snap = await client.rpc(
                    "session.create", request_id=uuid.uuid4().hex,
                    source="gui", cwd="/home/bluez",
                )
                sid = snap.get("stored_session_id") or snap.get("session_id")
                if sid:
                    write_session(sid)
            if not sid:
                raise RuntimeError("无法创建 Hermes 会话")
            rec = await client.rpc(
                "prompt.submit", session_id=sid,
                input_id=uuid.uuid4().hex, text=text,
            )
            admission = (rec or {}).get("admission_id")
            LOG.info("submitted to session=%s admission=%s status=%s",
                     sid[:18], admission, (rec or {}).get("status"))
            _emit_or_raise(emit, {"event": "question", "text": text, "session_id": sid})
            return await _consume_events(client, sid, admission, emit, t0)
    except ClientGone:
        LOG.info("pen client disconnected; Jarvis turn continues in gateway")
        raise
    except Exception as exc:
        LOG.exception("gateway ask failed")
        err = f"连接 Hermes Gateway 失败：{exc}"
        _emit_or_raise(emit, {"event": "error", "message": err})
        return {"ok": False, "error": err, "session_id": ""}


def stream_hermes_gateway(text: str, emit):
    """Run one Jarvis turn through the live gateway and stream events via emit()."""
    with _GATEWAY_LOCK:
        old = os.environ.get("HERMES_HOME")
        os.environ["HERMES_HOME"] = str(hermes_profile_home())
        try:
            return asyncio.run(_gateway_ask_async(text, emit))
        finally:
            if old is None:
                os.environ.pop("HERMES_HOME", None)
            else:
                os.environ["HERMES_HOME"] = old


def ask_hermes(text: str, reset_session: bool = False):
    result = {}

    def emit(ev):
        if ev.get("event") == "done":
            result.update({"ok": True, "reply": ev.get("reply", ""),
                           "session_id": ev.get("session_id", "")})
        elif ev.get("event") == "error":
            result.update({"ok": False, "error": ev.get("message", "Hermes 出错")})
        return True

    try:
        stream_hermes_gateway(text, emit)
    except Exception as exc:
        LOG.exception("ask_hermes failed")
        return {"ok": False, "error": f"连接 Hermes Gateway 失败：{exc}"}
    if not result:
        return {"ok": False, "error": "Hermes 没有返回结果"}
    return result


def _short_error(exc):
    resp = getattr(exc, "response", None)
    raw = getattr(resp, "body", None) if resp is not None else None
    if isinstance(raw, (bytes, bytearray)):
        try:
            obj = json.loads(bytes(raw).decode("utf-8", "replace"))
            err = obj.get("error") or {}
            if isinstance(err, dict) and err.get("message"):
                return f"HTTP {getattr(resp, 'status_code', '')} {err.get('message')}"
        except Exception:
            pass
        try:
            return f"HTTP {getattr(resp, 'status_code', '')} {bytes(raw)[:200].decode('utf-8', 'replace')}"
        except Exception:
            pass
    text = repr(exc)
    return text if len(text) <= 300 else text[:300] + "…"


class VolcRealtimeStream:
    """Streams PCM to Volcengine Doubao real-time ASR while the user speaks."""

    def __init__(self, api_key=None, url=None, model=None, delay=None, timeout=None):
        self.api_key = api_key or VOLC_API_KEY
        self.url = url or VOLC_REALTIME_URL
        self.model = model or VOLC_ASR_MODEL
        self.delay = delay or VOLC_ASR_DELAY
        self.timeout = timeout or VOLC_ASR_TIMEOUT
        self._loop = None
        self._aq = None
        self._ready = threading.Event()
        self._done = threading.Event()
        self._aborted = False
        self._recv_error = None
        self._completed = {}
        self._order = []
        self._lock = threading.Lock()
        self._partial_item = None
        self._partial_text = ""
        self._live_text = ""
        self.text = ""
        self.error = None

    def start(self):
        self._thread = threading.Thread(target=self._thread_main, name="volc-asr", daemon=True)
        self._thread.start()
        self._ready.wait(timeout=3.0)

    def _refresh_live_locked(self):
        done = "".join(self._completed[i] for i in self._order
                       if self._completed.get(i))
        self._live_text = (done + (self._partial_text or "")).strip()

    def live_text(self) -> str:
        with self._lock:
            return self._live_text

    def feed(self, pcm: bytes):
        if not pcm or self._aborted:
            return
        if not self._ready.wait(timeout=5.0):
            return
        loop = self._loop
        if loop and not loop.is_closed() and self._aq is not None:
            loop.call_soon_threadsafe(self._aq.put_nowait, ("audio", bytes(pcm)))

    def finish(self):
        if not self._ready.wait(timeout=5.0):
            if self.error is not None:
                raise self.error if isinstance(self.error, Exception) else RuntimeError(str(self.error))
            raise RuntimeError("Volcengine ASR not ready")
        if self._done.is_set():
            if self.error is not None:
                raise self.error if isinstance(self.error, Exception) else RuntimeError(str(self.error))
            return self.text
        loop = self._loop
        if loop and not loop.is_closed() and self._aq is not None:
            loop.call_soon_threadsafe(self._aq.put_nowait, ("finish", None))
        elif self.error is not None:
            raise self.error if isinstance(self.error, Exception) else RuntimeError(str(self.error))
        else:
            raise RuntimeError("Volcengine ASR loop unavailable")
        if not self._done.wait(timeout=self.timeout + 15.0):
            raise TimeoutError("Volcengine ASR timeout")
        if self.error is not None:
            raise self.error if isinstance(self.error, Exception) else RuntimeError(str(self.error))
        return self.text

    def abort(self):
        self._aborted = True
        if self._ready.wait(timeout=1.0):
            loop = self._loop
            if loop and not loop.is_closed() and self._aq is not None:
                loop.call_soon_threadsafe(self._aq.put_nowait, ("abort", None))

    def _thread_main(self):
        try:
            asyncio.run(self._run())
        except Exception as exc:
            self.error = exc
        finally:
            self._done.set()

    async def _recv_loop(self, ws):
        try:
            async for raw in ws:
                try:
                    msg = json.loads(raw)
                except Exception:
                    continue
                typ = str(msg.get("type") or "")
                if typ == "conversation.item.input_audio_transcription.partial":
                    iid = msg.get("item_id") or ""
                    pt = msg.get("partial_transcript")
                    if not isinstance(pt, str):
                        pt = msg.get("text")
                    if isinstance(pt, str):
                        with self._lock:
                            self._partial_item = iid
                            self._partial_text = pt
                            self._refresh_live_locked()
                elif typ == "conversation.item.input_audio_transcription.completed":
                    iid = msg.get("item_id") or str(len(self._order))
                    tr = msg.get("transcript")
                    if isinstance(tr, str):
                        with self._lock:
                            if iid not in self._completed:
                                self._order.append(iid)
                            self._completed[iid] = tr
                            if self._partial_item == iid:
                                self._partial_item = None
                                self._partial_text = ""
                            self._refresh_live_locked()
                elif typ == "session.closed":
                    return
                elif typ in ("error", "session.error") or "failed" in typ or msg.get("error"):
                    err = msg.get("error") or msg
                    if isinstance(err, dict):
                        err = f"{err.get('type', '')}: {err.get('message') or err}"
                    self._recv_error = RuntimeError(f"Volcengine ASR error: {err}")
                    return
        except asyncio.CancelledError:
            return
        except Exception as exc:
            self._recv_error = exc

    async def _run(self):
        self._loop = asyncio.get_running_loop()
        self._aq = asyncio.Queue()
        self._ready.set()
        import websockets
        headers = {"X-Api-Key": self.api_key}
        create = {
            "type": "session.create",
            "event_id": uuid.uuid4().hex,
            "session": {
                "type": "transcription",
                "audio": {
                    "input": {
                        "format": {"type": "pcm", "rate": 16000},
                        "transcription": {"model": self.model, "delay": self.delay},
                        "turn_detection": {"type": "server_vad", "silence_duration_ms": 800},
                    }
                },
            },
        }
        async with websockets.connect(
                self.url, additional_headers=headers, open_timeout=10,
                close_timeout=3, max_size=2 * 1024 * 1024, proxy=None) as ws:
            await ws.send(json.dumps(create, ensure_ascii=False))
            deadline = time.monotonic() + 10.0
            while True:
                left = deadline - time.monotonic()
                if left <= 0:
                    raise TimeoutError("Volcengine session.create timeout")
                raw = await asyncio.wait_for(ws.recv(), timeout=left)
                try:
                    msg = json.loads(raw)
                except Exception:
                    continue
                typ = str(msg.get("type") or "")
                if typ == "session.created":
                    break
                if "error" in typ or msg.get("error"):
                    raise RuntimeError(f"Volcengine session failed: {msg.get('error') or msg}")
            LOG.info("volcengine ASR session established model=%s", self.model)
            recv_task = asyncio.create_task(self._recv_loop(ws))
            carry = b""
            try:
                while True:
                    kind, payload = await self._aq.get()
                    if kind == "abort":
                        return
                    if kind == "finish":
                        if carry:
                            payload = carry + b"\x00"
                            carry = b""
                            for i in range(0, len(payload), 3200):
                                ev = {
                                    "type": "input_audio_buffer.append",
                                    "event_id": uuid.uuid4().hex,
                                    "audio": base64.b64encode(payload[i:i + 3200]).decode("ascii"),
                                }
                                await ws.send(json.dumps(ev))
                        break
                    data = carry + payload
                    if len(data) & 1:
                        carry = data[-1:]
                        data = data[:-1]
                    else:
                        carry = b""
                    # Each append must contain complete PCM16 samples.
                    for i in range(0, len(data), 3200):  # ~100 ms per append
                        ev = {
                            "type": "input_audio_buffer.append",
                            "event_id": uuid.uuid4().hex,
                            "audio": base64.b64encode(data[i:i + 3200]).decode("ascii"),
                        }
                        await ws.send(json.dumps(ev))
                await ws.send(json.dumps({"type": "session.close",
                                          "event_id": uuid.uuid4().hex}))
                try:
                    await asyncio.wait_for(recv_task, timeout=self.timeout)
                except asyncio.TimeoutError:
                    recv_task.cancel()
                    raise TimeoutError("Volcengine ASR final result timeout")
                if self._recv_error is not None:
                    raise self._recv_error
                self.text = "".join(self._completed[i] for i in self._order).strip()
                LOG.info("volcengine ASR done %d segment(s)", len(self._order))
            finally:
                if not recv_task.done():
                    recv_task.cancel()


class Handler(http.server.BaseHTTPRequestHandler):
    server_version = "TR205HermesBridge/1.0"

    def log_message(self, fmt, *args):
        msg = fmt % args
        if "GET /ping" in msg:
            return
        LOG.info("%s %s", self.client_address[0], msg)

    def _reply(self, code, obj):
        body = json.dumps(obj, ensure_ascii=False).encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(body)

    def _start_ndjson(self):
        if getattr(self, "_ndjson_started", False):
            return
        try:
            self.connection.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        except OSError:
            pass
        self.send_response(200)
        self.send_header("Content-Type", "application/x-ndjson; charset=utf-8")
        self.send_header("Cache-Control", "no-cache")
        self.send_header("Connection", "close")
        self.end_headers()
        try:
            self.wfile.flush()
        except OSError as exc:
            raise ClientGone() from exc
        self._ndjson_started = True

    def _emit(self, obj):
        line = (json.dumps(obj, ensure_ascii=False, separators=(",", ":")) + "\n").encode("utf-8")
        try:
            self.wfile.write(line)
            self.wfile.flush()
        except OSError as exc:
            raise ClientGone() from exc
        return True

    def _read_body(self):
        try:
            length = int(self.headers.get("Content-Length", "0"))
        except ValueError:
            return None
        if length < 0 or length > 8 * 1024 * 1024:
            return None
        data = self.rfile.read(length)
        return data if len(data) == length else None

    def _read_exact(self, n):
        chunks = []
        left = n
        while left > 0:
            try:
                c = self.rfile.read(left)
            except (TimeoutError, socket.timeout):
                self._read_timed_out = True
                return None
            except Exception:
                return None
            if not c:
                return None
            chunks.append(c)
            left -= len(c)
        return b"".join(chunks)

    def _respond_pcm_audio(self, pcm, cloud):
        duration = len(pcm) / 32000.0
        self._start_ndjson()
        raw_path = None
        try:
            text = ""
            if cloud is not None:
                try:
                    cloud_text = cloud.finish()
                    if cloud_text:
                        text = _postprocess_stt(cloud_text)
                        LOG.info("transcribed %.2fs audio (volcengine cloud) text=%r",
                                 duration, text)
                    else:
                        LOG.warning("volcengine ASR returned empty; falling back to local STT")
                except Exception as exc:
                    LOG.warning("volcengine ASR failed (%s); falling back to local STT",
                                _short_error(exc))
            if not text:
                try:
                    import wave
                    fd, raw_path = tempfile.mkstemp(prefix="tr205_pcm_", suffix=".wav", dir="/tmp")
                    with os.fdopen(fd, "wb") as f:
                        with wave.open(f, "wb") as w:
                            w.setnchannels(1)
                            w.setsampwidth(2)
                            w.setframerate(16000)
                            w.writeframes(pcm)
                    text = transcribe_file(raw_path)
                except Exception as exc:
                    LOG.exception("transcription failed")
                    try:
                        self._emit({"event": "error", "message": f"语音识别失败：{exc}"})
                    except ClientGone:
                        pass
                    return
            if not text:
                try:
                    self._emit({"event": "error", "message": "未识别到语音，请靠近麦克风再说一次"})
                except ClientGone:
                    pass
                return
            if len(text) > 4000:
                text = text[:4000] + "…"
            try:
                self._emit({"event": "recognized", "text": text})
            except ClientGone:
                return
            try:
                stream_hermes_gateway(text, self._emit)
            except ClientGone:
                LOG.info("client gone during audio stream")
        finally:
            if raw_path and os.path.exists(raw_path):
                try:
                    os.unlink(raw_path)
                except OSError:
                    pass

    def do_GET(self):
        p = urllib.parse.urlparse(self.path).path
        if p.rstrip("/") == "/ping":
            self.send_response(200)
            body = b"pong\n"
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        self._reply(404, {"ok": False, "error": "not found"})

    def do_POST(self):
        p = urllib.parse.urlparse(self.path).path
        if p == "/api/v1/ask":
            data = self._read_body()
            if data is None:
                self._reply(400, {"ok": False, "error": "bad body"})
                return
            try:
                req = json.loads(data.decode("utf-8"))
                text = str(req.get("text", "")).strip()
                reset = bool(req.get("reset_session", False))
            except Exception:
                self._reply(400, {"ok": False, "error": "bad json"})
                return
            if not text:
                self._reply(400, {"ok": False, "error": "empty text"})
                return
            res = ask_hermes(text, reset)
            res["recognized"] = ""
            self._reply(200 if res.get("ok") else 502, res)
            return

        if p == "/api/v1/ask_audio":
            data = self._read_body()
            if not data:
                self._reply(400, {"ok": False, "error": "空音频"})
                return
            raw_path = None
            norm_path = None
            try:
                fd, raw_path = tempfile.mkstemp(prefix="tr205_ask_", suffix=".bin", dir="/tmp")
                with os.fdopen(fd, "wb") as f:
                    f.write(data)
                norm_path = normalize_audio(raw_path)
                try:
                    text = transcribe_file(norm_path)
                except Exception as exc:
                    LOG.exception("transcription failed")
                    self._reply(500, {"ok": False, "error": f"语音识别失败：{exc}"})
                    return
                if not text:
                    self._reply(200, {"ok": False, "error": "未识别到语音，请靠近麦克风再说一次",
                                      "recognized": ""})
                    return
                if len(text) > 1000:
                    text = text[:1000] + "…"
                res = ask_hermes(text, False)
                res["recognized"] = text
                self._reply(200 if res.get("ok") else 502, res)
            finally:
                for pth in (raw_path, norm_path):
                    if pth and os.path.exists(pth):
                        try:
                            os.unlink(pth)
                        except OSError:
                            pass
            return

        if p == "/api/v1/ask_stream":
            data = self._read_body()
            if data is None:
                self._reply(400, {"ok": False, "error": "bad body"})
                return
            try:
                req = json.loads(data.decode("utf-8"))
                text = str(req.get("text", "")).strip()
            except Exception:
                self._reply(400, {"ok": False, "error": "bad json"})
                return
            if not text:
                self._reply(400, {"ok": False, "error": "empty text"})
                return
            self._start_ndjson()
            try:
                stream_hermes_gateway(text, self._emit)
            except ClientGone:
                LOG.info("client gone during text stream")
            return

        if p == "/api/v1/ask_audio_pcm_stream":
            # Streaming upload: helper sends raw 16 kHz mono S16_LE PCM while the
            # user is still holding to talk. Preferred framing is length-prefixed
            # frames (X-TR205-Frame: len32be): 4-byte big-endian length + bytes,
            # terminated by a 0-length frame (abort = 0xFFFFFFFF). This avoids
            # relying on TCP half-close/EOF propagation through Tailscale userspace.
            # The legacy PCM_END + half-close format is kept for compatibility.
            self.close_connection = True
            end_mark = b"TR205_PCM_END_V1\n"
            use_cloud = STT_BACKEND == "volcengine" and bool(VOLC_API_KEY)
            if STT_BACKEND == "volcengine" and not VOLC_API_KEY:
                LOG.warning("HERMES_STT_BACKEND=volcengine but HERMES_VOLC_API_KEY is empty; using local STT")
            cloud = None
            if use_cloud:
                try:
                    cloud = VolcRealtimeStream()
                    cloud.start()
                except Exception as exc:
                    LOG.warning("volcengine ASR init failed (%s); using local STT",
                                _short_error(exc))
                    cloud = None
            if self.headers.get("X-TR205-Frame") == "len32be":
                adpcm_dec = (AdpcmDecoder()
                             if self.headers.get("X-TR205-Audio") == "adpcm4"
                             else None)
                buf = bytearray()
                aborted = True
                last_preview = ""
                last_raw = ""
                stream_t0 = time.monotonic()
                first_frame_logged = False
                try:
                    # Send response headers now so the pen can receive live
                    # partial transcripts while it is still uploading audio.
                    self._start_ndjson()
                except ClientGone:
                    if cloud is not None:
                        cloud.abort()
                    return
                # Frames normally arrive every ~30 ms while recording. A long
                # gap means the Tailscale path stalled; wait longer to ride out
                # short WiFi congestion spikes, then fail instead of
                # letting the UI wait tens of seconds for a dead stream.
                self._read_timed_out = False
                try:
                    self.connection.settimeout(18.0)
                except OSError:
                    pass
                while True:
                    hdr = self._read_exact(4)
                    if hdr is None:
                        break
                    n = int.from_bytes(hdr, "big")
                    if n == 0:
                        aborted = False
                        break
                    if n == 0xFFFFFFFF:
                        break
                    if n > 1024 * 1024 or len(buf) + n > 16 * 1024 * 1024:
                        break
                    chunk = self._read_exact(n)
                    if chunk is None:
                        break
                    if adpcm_dec is not None:
                        chunk = adpcm_dec.decode(chunk)
                    if not first_frame_logged:
                        first_frame_logged = True
                        LOG.info("pcm stream first frame after %.2fs",
                                 time.monotonic() - stream_t0)
                    buf.extend(chunk)
                    if cloud is not None:
                        cloud.feed(chunk)
                        raw = cloud.live_text()
                        if raw and raw != last_raw:
                            last_raw = raw
                            preview = _preview_stt(raw)
                            if preview and preview != last_preview:
                                last_preview = preview
                                try:
                                    self._emit({"event": "partial",
                                                "text": preview[:4000]})
                                    LOG.info("live partial %.2fs audio=%.2fs text=%r",
                                             time.monotonic() - stream_t0,
                                             len(buf) / 32000.0, preview)
                                except ClientGone:
                                    cloud.abort()
                                    LOG.info("client gone during live transcript")
                                    return
                try:
                    self.connection.settimeout(None)
                except OSError:
                    pass
                if aborted:
                    if cloud is not None:
                        cloud.abort()
                    if getattr(self, "_read_timed_out", False):
                        LOG.warning("pcm frame stream timed out after %d bytes", len(buf))
                        try:
                            self._emit({"event": "error",
                                        "message": "网络传输超时，请重试"})
                        except ClientGone:
                            pass
                        return
                    LOG.info("pcm frame stream aborted (%d bytes)", len(buf))
                    return
                self._respond_pcm_audio(bytes(buf), cloud)
                return
            parts = []
            tail = b""
            total = 0
            last_preview = ""
            try:
                self._start_ndjson()
            except ClientGone:
                if cloud is not None:
                    cloud.abort()
                return
            while True:
                try:
                    chunk = self.rfile.read(8192)
                except Exception:
                    break
                if not chunk:
                    break
                total += len(chunk)
                if total > 16 * 1024 * 1024:
                    break
                parts.append(chunk)
                if cloud is not None:
                    tail += chunk
                    if len(tail) > len(end_mark):
                        safe = tail[:-len(end_mark)]
                        tail = tail[-len(end_mark):]
                        cloud.feed(safe)
                        preview = _preview_stt(cloud.live_text())
                        if preview and preview != last_preview:
                            last_preview = preview
                            try:
                                self._emit({"event": "partial",
                                            "text": preview[:4000]})
                            except ClientGone:
                                cloud.abort()
                                return
            data = b"".join(parts)
            if not data.endswith(end_mark):
                if cloud is not None:
                    cloud.abort()
                LOG.info("pcm stream aborted by client (%d bytes)", len(data))
                return
            pcm = data[:-len(end_mark)]
            self._respond_pcm_audio(pcm, cloud)
            return

        if p == "/api/v1/ask_audio_stream":
            data = self._read_body()
            if not data:
                self._reply(400, {"ok": False, "error": "空音频"})
                return
            self._start_ndjson()
            raw_path = None
            norm_path = None
            try:
                try:
                    fd, raw_path = tempfile.mkstemp(prefix="tr205_ask_", suffix=".bin", dir="/tmp")
                    with os.fdopen(fd, "wb") as f:
                        f.write(data)
                    norm_path = normalize_audio(raw_path)
                    text = transcribe_file(norm_path)
                except ClientGone:
                    return
                except Exception as exc:
                    LOG.exception("transcription failed")
                    try:
                        self._emit({"event": "error", "message": f"语音识别失败：{exc}"})
                    except ClientGone:
                        pass
                    return
                if not text:
                    try:
                        self._emit({"event": "error", "message": "未识别到语音，请靠近麦克风再说一次"})
                    except ClientGone:
                        pass
                    return
                if len(text) > 1000:
                    text = text[:1000] + "…"
                try:
                    self._emit({"event": "recognized", "text": text})
                except ClientGone:
                    return
                try:
                    stream_hermes_gateway(text, self._emit)
                except ClientGone:
                    LOG.info("client gone during audio stream")
            finally:
                for pth in (raw_path, norm_path):
                    if pth and os.path.exists(pth):
                        try:
                            os.unlink(pth)
                        except OSError:
                            pass
            return

        self._reply(404, {"ok": False, "error": "not found"})


def main():
    port = int(os.environ.get("HERMES_BRIDGE_PORT", "18081"))
    host = os.environ.get("HERMES_BRIDGE_HOST", "0.0.0.0")
    os.makedirs(ROOT / "measurements", exist_ok=True)
    if STT_BACKEND == "volcengine":
        if VOLC_API_KEY:
            stt_desc = f"volcengine:{VOLC_ASR_MODEL} delay={VOLC_ASR_DELAY} (fallback=sensevoice)"
        else:
            stt_desc = "sensevoice (volcengine key missing)"
        warm = get_sensevoice
    elif STT_BACKEND == "whisper":
        stt_desc = f"whisper:{STT_MODEL_NAME} lang={STT_LANG or 'auto'}"
        warm = get_model
    else:
        stt_desc = f"sensevoice lang={SENSEVOICE_LANG or 'auto'}"
        warm = get_sensevoice
    LOG.info("TR205 Hermes bridge listening on %s:%d (profile=%s stt=%s)",
             host, port, HERMES_PROFILE or "(sticky)", stt_desc)
    # Warm up the STT model in the background so the first pen query is fast.
    threading.Thread(target=warm, daemon=True).start()
    srv = http.server.ThreadingHTTPServer((host, port), Handler)
    srv.serve_forever()


if __name__ == "__main__":
    main()