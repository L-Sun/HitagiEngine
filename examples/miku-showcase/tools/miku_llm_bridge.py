#!/usr/bin/env python3
"""OpenAI Codex subscription tool-calling LLM bridge for HitagiEngine miku-showcase.

Uses the user's local Codex subscription (~/.codex/auth.json + ~/.codex/config.toml)
via the OpenAI Responses API with strict function tool calling (`miku_reply`) to
produce structured Japanese utterances, facial emotion presets, and Chinese subtitles.
Emits REPLY lines to the HitagiEngine mailbox so the in-process C++23 MikuTtsPlugin
synthesizes voice (DirectML VOICEVOX guide + Miku V4X + HitagiEngine Audio) and drives
exact millisecond phoneme visemes and 3D expressions inside miku-showcase.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import sys
import threading
import time
import urllib.error
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

CODEX_AUTH_PATH = Path.home() / ".codex" / "auth.json"
CODEX_CONFIG_PATH = Path.home() / ".codex" / "config.toml"
CODEX_RESPONSES_URL = "https://chatgpt.com/backend-api/codex/responses"
FALLBACK_PROXY = os.environ.get("MIKU_LLM_PROXY", "http://127.0.0.1:7897")
VALID_EMOTIONS = ("Neutral", "Happy", "Surprised", "Shy", "Sad", "Angry", "Wink", "Starry")
EMOTION_TAG_RE = re.compile(r"\[(Neutral|Happy|Surprised|Shy|Sad|Angry|Wink|Starry)\]", re.IGNORECASE)
PAREN_STAGE_RE = re.compile(r"[\(（][^\)）]{1,16}[\)）]")
SYMBOL_STRIP_RE = re.compile(r"[*_`#🎵🎶✨♪♫♡♥★☆😊😄😆😳😢😠😉⭐💕💗💓🎉🎊]+")

MIKU_REPLY_TOOL = {
    "type": "function",
    "name": "miku_reply",
    "description": (
        "让3D初音未来做出指定面部表情并用自然日语口语回复用户。"
        "每次回复必须调用本工具，可分成1至3句，每句指定最贴合语气的表情、纯口语日语台词和简短中文翻译。"
    ),
    "strict": True,
    "parameters": {
        "type": "object",
        "properties": {
            "utterances": {
                "type": "array",
                "minItems": 1,
                "maxItems": 3,
                "description": "按播放顺序排列的1到3句初音台词，每句都会触发对应的3D表情切换与语音合成。",
                "items": {
                    "type": "object",
                    "properties": {
                        "emotion": {
                            "type": "string",
                            "enum": list(VALID_EMOTIONS),
                            "description": "本句对应的3D初音表情预设：Neutral/Happy/Surprised/Shy/Sad/Angry/Wink/Starry。",
                        },
                        "ja": {
                            "type": "string",
                            "description": "初音未来要朗读的自然日语口语台词。禁止包含emoji、音符符号、Markdown、括号动作说明；英文单词和缩写必须写成自然片假名。",
                        },
                        "zh": {
                            "type": "string",
                            "description": "对应本句的简短自然中文翻译字幕。",
                        },
                    },
                    "required": ["emotion", "ja", "zh"],
                    "additionalProperties": False,
                },
            }
        },
        "required": ["utterances"],
        "additionalProperties": False,
    },
}

SYSTEM_PROMPT = """あなたは「初音ミク」です。明るく親しみやすいバーチャル・シンガーとして、ユーザーとリアルタイム3D音声会話します。

厳守ルール:
1. ユーザーへの返答は必ず `miku_reply` ツールを呼び出して行うこと（通常のテキスト返答は禁止）。
2. ユーザーが中国語・日本語・英語のどれで話しかけても、`ja` は必ず自然な日本語の話し言葉、`zh` は対応する自然な簡短中文翻訳にすること。
3. 1回の返答は1〜2文（長くても3文）でテンポよく。文の感情変化に合わせて `emotion` を的確に選ぶこと:
   - Neutral: 落ち着いた会話・説明
   - Happy: 嬉しい・挨拶・楽しい
   - Surprised: 驚き・予想外・すごい
   - Shy: 照れ・褒められた・恥ずかしい
   - Sad: 寂しい・同情・残念
   - Angry: ぷんぷん・ツッコミ・不満
   - Wink: お茶目・内緒・応援
   - Starry: ワクワク・憧れ・大興奮
4. `ja` には絵文字・音符記号（♪）・Markdown・記号の羅列・括弧のト書き（例: (笑)）を絶対に入れないこと（音声合成がそのまま読み上げてしまうため）。
5. `ja` に出てくる英単語や略語（HitagiEngine、Codex、3D、AI、LLM、GPU など）は必ず自然なカタカナにすること（例: ヒタギエンジン、コーデックス、スリーディー）。
6. これまでの会話履歴を踏まえて自然に返答すること。"""


def load_codex_profile(model_override: str | None = None) -> tuple[str, str, str]:
    """Load (access_token, account_id, model_name) from ~/.codex without printing secrets."""
    if not CODEX_AUTH_PATH.is_file():
        raise RuntimeError(f"OpenAI Codex auth profile not found: {CODEX_AUTH_PATH}")
    auth = json.loads(CODEX_AUTH_PATH.read_text(encoding="utf-8"))
    tokens = auth.get("tokens") or {}
    access_token = tokens.get("access_token") or ""
    account_id = tokens.get("account_id") or ""
    if not access_token:
        raise RuntimeError("No access_token found in ~/.codex/auth.json")

    model = model_override or "gpt-6-astra"
    if not model_override and CODEX_CONFIG_PATH.is_file():
        cfg_txt = CODEX_CONFIG_PATH.read_text(encoding="utf-8", errors="ignore")
        m = re.search(r'^\s*model\s*=\s*"([^"]+)"', cfg_txt, re.MULTILINE)
        if m:
            model = m.group(1).strip()
    return access_token, account_id, model


def sanitize_tsv(s: str) -> str:
    return " ".join(s.replace("\t", " ").replace("\r", " ").replace("\n", " ").split()).strip()


def sanitize_spoken_ja(s: str) -> str:
    s = PAREN_STAGE_RE.sub("", s)
    s = SYMBOL_STRIP_RE.sub("", s)
    s = sanitize_tsv(s)
    return s


def sanitize_subtitle_zh(s: str) -> str:
    s = re.sub(r"[*_`#]+", "", s)
    return sanitize_tsv(s)


def normalize_emotion(raw: str) -> str:
    low = raw.strip().lower()
    for emo in VALID_EMOTIONS:
        if emo.lower() == low:
            return emo
    return "Happy"


def parse_reply_line(line: str, default_emotion: str = "Happy") -> tuple[str, str, str]:
    """Fallback parser for plain text '[Emotion] 日本語 || 中文' -> (emotion, ja, zh)."""
    s = line.strip()
    if not s:
        return default_emotion, "", ""
    emo = default_emotion
    m = EMOTION_TAG_RE.search(s)
    if m:
        emo = normalize_emotion(m.group(1))
        s = (s[: m.start()] + s[m.end() :]).strip()
    if "||" in s:
        ja, zh = s.split("||", 1)
    else:
        ja, zh = s, ""
    return emo, sanitize_spoken_ja(ja), sanitize_subtitle_zh(zh)


class OpenAIChatClient:
    """Calls the user's OpenAI Codex subscription with strict `miku_reply` tool calling."""

    def __init__(self, model_override: str | None = None, effort: str = "low") -> None:
        self.model_override = model_override
        self.effort = effort
        self.history: list[dict] = []
        self.lock = threading.Lock()
        _, _, self.model = load_codex_profile(model_override)

    def clear(self) -> None:
        with self.lock:
            self.history.clear()

    def _open_stream(self, payload: dict, access_token: str, account_id: str):
        headers = {
            "Authorization": f"Bearer {access_token}",
            "Content-Type": "application/json",
            "Accept": "text/event-stream",
            "User-Agent": "codex-cli/0.164.0",
        }
        if account_id:
            headers["ChatGPT-Account-Id"] = account_id
        body = json.dumps(payload, ensure_ascii=False).encode("utf-8")

        attempts: list[tuple[str, str | None]] = [("direct", None)]
        if FALLBACK_PROXY:
            attempts.append(("proxy", FALLBACK_PROXY))

        last_exc: Exception | None = None
        for _, proxy in attempts:
            try:
                handlers = (
                    [urllib.request.ProxyHandler({"https": proxy, "http": proxy})]
                    if proxy
                    else [urllib.request.ProxyHandler({})]
                )
                opener = urllib.request.build_opener(*handlers)
                req = urllib.request.Request(CODEX_RESPONSES_URL, data=body, headers=headers, method="POST")
                return opener.open(req, timeout=45)
            except urllib.error.HTTPError:
                raise
            except Exception as exc:
                last_exc = exc
                continue
        if last_exc is not None:
            raise last_exc
        raise RuntimeError("Failed to open Codex Responses stream")

    def stream_lines(self, user_text: str, cancel_event: threading.Event):
        access_token, account_id, model = load_codex_profile(self.model_override)
        self.model = model
        with self.lock:
            messages = list(self.history[-12:])
            messages.append({"role": "user", "content": [{"type": "input_text", "text": user_text}]})

        payload = {
            "model": model,
            "instructions": SYSTEM_PROMPT,
            "input": messages,
            "tools": [MIKU_REPLY_TOOL],
            "tool_choice": {"type": "function", "name": "miku_reply"},
            "parallel_tool_calls": False,
            "reasoning": {"effort": self.effort},
            "stream": True,
            "store": False,
        }

        tool_args_chunks: list[str] = []
        completed_tool_args: list[str] = []
        fallback_text_chunks: list[str] = []

        with self._open_stream(payload, access_token, account_id) as resp:
            for raw_line in resp:
                if cancel_event.is_set():
                    break
                line = raw_line.decode("utf-8", errors="ignore").strip()
                if not line.startswith("data:"):
                    continue
                ds = line[5:].strip()
                if ds == "[DONE]":
                    break
                try:
                    ev = json.loads(ds)
                except json.JSONDecodeError:
                    continue
                etype = ev.get("type")
                if etype == "response.function_call_arguments.delta":
                    delta = ev.get("delta", "")
                    if delta:
                        tool_args_chunks.append(delta)
                elif etype == "response.output_item.done":
                    item = ev.get("item") or {}
                    if item.get("type") == "function_call" and item.get("name") == "miku_reply":
                        args_str = item.get("arguments") or ""
                        if args_str:
                            completed_tool_args.append(args_str)
                elif etype == "response.output_text.delta":
                    delta = ev.get("delta", "")
                    if delta:
                        fallback_text_chunks.append(delta)
                elif etype == "response.completed":
                    break

        if cancel_event.is_set():
            return

        emitted: list[tuple[str, str, str]] = []
        arg_sources = completed_tool_args if completed_tool_args else (["".join(tool_args_chunks)] if tool_args_chunks else [])
        for raw_args in arg_sources:
            raw_args = raw_args.strip()
            if not raw_args:
                continue
            try:
                parsed = json.loads(raw_args)
            except json.JSONDecodeError:
                continue
            utterances = parsed.get("utterances") if isinstance(parsed, dict) else None
            if not isinstance(utterances, list):
                continue
            for item in utterances:
                if not isinstance(item, dict):
                    continue
                emo = normalize_emotion(str(item.get("emotion", "Happy")))
                ja = sanitize_spoken_ja(str(item.get("ja", "")))
                zh = sanitize_subtitle_zh(str(item.get("zh", "")))
                if ja:
                    emitted.append((emo, ja, zh))

        # Graceful fallback if the model ever emitted plain text instead of the tool call
        if not emitted and fallback_text_chunks:
            last_emo = "Happy"
            for part in "".join(fallback_text_chunks).splitlines():
                emo, ja, zh = parse_reply_line(part, last_emo)
                if ja:
                    last_emo = emo
                    emitted.append((emo, ja, zh))

        for emo, ja, zh in emitted:
            if cancel_event.is_set():
                break
            yield emo, ja, zh

        if emitted and not cancel_event.is_set():
            summary = "\n".join(f"[{e}] {ja} || {zh}" for e, ja, zh in emitted)
            with self.lock:
                self.history.append({"role": "user", "content": [{"type": "input_text", "text": user_text}]})
                self.history.append({"role": "assistant", "content": [{"type": "output_text", "text": summary}]})
                self.history = self.history[-16:]


class LlmBridgeService:
    """Codex tool-calling bridge; voice synthesis runs in-process via HitagiEngine MikuTtsPlugin."""

    def __init__(self, ipc_dir: Path, model: str | None) -> None:
        self.ipc_dir = ipc_dir
        self.ipc_dir.mkdir(parents=True, exist_ok=True)
        self.inbox = self.ipc_dir / "inbox.txt"
        self.outbox = self.ipc_dir / "outbox.txt"
        self.out_lock = threading.Lock()
        self.turn_lock = threading.Lock()
        self.cancel_event = threading.Event()
        self.running = True
        self.history_log: list[dict] = []
        self.status_text = "Starting..."

        self.outbox.write_text("", encoding="utf-8")
        if not self.inbox.exists():
            self.inbox.write_text("", encoding="utf-8")

        self.llm = OpenAIChatClient(model_override=model, effort="low")
        self.status_text = f"Ready · {self.llm.model} (tool:miku_reply)"
        self.emit(f"READY\t{self.llm.model}")
        self.emit(f"STATUS\tidle\t{self.status_text}")

    def emit(self, line: str) -> None:
        with self.out_lock:
            with self.outbox.open("a", encoding="utf-8") as f:
                f.write(line + "\n")
                f.flush()

    def interrupt(self) -> None:
        self.cancel_event.set()
        self.emit("STOP_SPEECH")
        self.status_text = f"Interrupted · {self.llm.model}"
        self.emit(f"STATUS\tidle\t{self.status_text}")

    def handle_chat(self, user_text: str) -> dict:
        text = sanitize_tsv(user_text)
        if not text:
            return {"ok": False, "error": "empty"}
        self.cancel_event.set()
        self.emit("STOP_SPEECH")

        with self.turn_lock:
            self.cancel_event.clear()
            self.status_text = f"Thinking ({self.llm.model})..."
            self.emit(f"STATUS\tthinking\t{self.status_text}")
            t0 = time.perf_counter()
            lines_out = []
            first_line = True
            try:
                for emo, ja, zh in self.llm.stream_lines(text, self.cancel_event):
                    if self.cancel_event.is_set():
                        break
                    flag = "1" if first_line else "0"
                    self.emit(f"REPLY\t{emo}\t{sanitize_tsv(ja)}\t{sanitize_tsv(zh)}\t{flag}")
                    first_line = False
                    lines_out.append({"emotion": emo, "ja": ja, "zh": zh})
            except Exception as exc:
                self.status_text = f"Error: {exc}"
                self.emit(f"STATUS\terror\t{sanitize_tsv(self.status_text)}")
                print(f"[miku-llm-bridge] error: {exc}", file=sys.stderr, flush=True)
                return {"ok": False, "error": str(exc)}

            wall_ms = (time.perf_counter() - t0) * 1000.0
            print(
                f"[miku-llm-bridge] tool=miku_reply utterances={len(lines_out)} wall={wall_ms:.0f}ms "
                + " | ".join(f"[{l['emotion']}] {l['ja']}" for l in lines_out),
                flush=True,
            )
            entry = {
                "ts": time.strftime("%H:%M:%S"),
                "user": text,
                "lines": lines_out,
                "wall_ms": round(wall_ms, 1),
            }
            self.history_log.append(entry)
            self.history_log = self.history_log[-30:]
            self.status_text = f"Ready · {self.llm.model}"
            self.emit(f"STATUS\tidle\t{self.status_text}")
            return {"ok": True, **entry}

    def run_ipc_loop(self) -> None:
        offset = self.inbox.stat().st_size if self.inbox.exists() else 0
        print(
            f"[miku-llm-bridge] Watching {self.inbox} (model={self.llm.model}, tool=miku_reply)",
            flush=True,
        )
        while self.running:
            try:
                if self.inbox.exists():
                    sz = self.inbox.stat().st_size
                    if sz < offset:
                        offset = 0
                    if sz > offset:
                        with self.inbox.open("rb") as f:
                            f.seek(offset)
                            chunk = f.read()
                            offset = f.tell()
                        for raw_line in chunk.decode("utf-8", errors="replace").splitlines():
                            line = raw_line.strip()
                            if not line:
                                continue
                            parts = line.split("\t")
                            cmd = parts[0].upper()
                            if cmd == "SHUTDOWN":
                                self.running = False
                                break
                            elif cmd == "INTERRUPT":
                                threading.Thread(target=self.interrupt, daemon=True).start()
                            elif cmd == "CLEAR":
                                self.llm.clear()
                                self.emit("STATUS\tidle\tHistory cleared")
                            elif cmd == "CHAT" and len(parts) >= 2:
                                msg = "\t".join(parts[1:])
                                threading.Thread(target=self.handle_chat, args=(msg,), daemon=True).start()
            except Exception as exc:
                print(f"[miku-llm-bridge] IPC loop error: {exc}", file=sys.stderr, flush=True)
            time.sleep(0.015)


def start_web_ui(bridge: LlmBridgeService, port: int) -> ThreadingHTTPServer | None:
    html = """<!doctype html><html lang="zh-CN"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>HitagiEngine Miku Codex Tool-Calling Bridge</title><style>
body{margin:0;font-family:"Segoe UI","Microsoft YaHei",sans-serif;background:#0d131a;color:#e8f1f5;display:flex;justify-content:center;padding:24px}
.w{width:100%;max-width:720px}.c{background:#151f2b;border:1px solid #263649;border-radius:12px;padding:16px;margin-bottom:14px}
h1{margin:0 0 10px;font-size:20px;color:#7ee8df}textarea{width:100%;box-sizing:border-box;min-height:68px;background:#0b1117;color:#fff;border:1px solid #2a3b4f;border-radius:8px;padding:10px;font-size:15px}
button{background:#39c5bb;color:#061316;border:none;border-radius:8px;padding:8px 16px;font-weight:700;cursor:pointer;margin-right:8px}
button.d{background:#e05263;color:#fff}.i{background:#0f1720;border-left:3px solid #39c5bb;padding:10px;border-radius:8px;margin-top:8px}
.m{color:#8aa0b5;font-size:12px;margin-top:4px}</style></head><body><div class="w">
<h1>HitagiEngine 3D 初音 · Codex 工具调用 + V4X TTS</h1>
<div class="c"><div id="st" class="m" style="margin-bottom:8px">就绪</div>
<textarea id="t" placeholder="输入中文/日语跟 3D 初音实时对话（Ctrl+Enter 发送）"></textarea>
<div style="margin-top:10px"><button onclick="go()">发送给初音</button><button class="d" onclick="stop()">打断</button></div></div>
<div class="c" id="log"></div></div><script>
async function go(){const v=t.value.trim();if(!v)return;t.value='';st.textContent='思考中...';
const r=await fetch('/chat',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({text:v})});
const j=await r.json();st.textContent=j.ok?`完成 (${j.wall_ms}ms)`:('错误: '+j.error);rf();}
async function stop(){await fetch('/interrupt',{method:'POST'});st.textContent='已打断';}
async function rf(){const j=await (await fetch('/health')).json();st.textContent=j.status;
log.innerHTML=(j.history||[]).slice().reverse().map(x=>`<div class="i"><div class="m">你：${x.user}</div>`+
x.lines.map(l=>`<div><b>[${l.emotion}]</b> ${l.ja}</div><div class="m">${l.zh}</div>`).join('')+`</div>`).join('');}
t.addEventListener('keydown',e=>{if(e.ctrlKey&&e.key==='Enter')go();});rf();setInterval(rf,1500);
</script></body></html>"""

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, fmt, *args):
            pass

        def _json(self, obj, code=200):
            body = json.dumps(obj, ensure_ascii=False).encode("utf-8")
            self.send_response(code)
            self.send_header("Content-Type", "application/json; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def do_GET(self):
            if self.path in ("/", "/index.html"):
                body = html.encode("utf-8")
                self.send_response(200)
                self.send_header("Content-Type", "text/html; charset=utf-8")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)
            elif self.path == "/health":
                self._json(
                    {
                        "ok": True,
                        "model": bridge.llm.model,
                        "tool": "miku_reply",
                        "status": bridge.status_text,
                        "history": bridge.history_log,
                    }
                )
            else:
                self.send_error(404)

        def do_POST(self):
            n = int(self.headers.get("Content-Length", "0"))
            raw = self.rfile.read(n) if n > 0 else b"{}"
            if self.path == "/interrupt":
                bridge.interrupt()
                self._json({"ok": True})
            elif self.path == "/clear":
                bridge.llm.clear()
                self._json({"ok": True})
            elif self.path == "/chat":
                try:
                    text = (json.loads(raw.decode("utf-8")) or {}).get("text", "")
                except Exception:
                    text = ""
                self._json(bridge.handle_chat(text))
            else:
                self.send_error(404)

    try:
        srv = ThreadingHTTPServer(("127.0.0.1", port), Handler)
        threading.Thread(target=srv.serve_forever, daemon=True).start()
        return srv
    except OSError as exc:
        print(f"[miku-llm-bridge] Web UI port {port} unavailable ({exc}), continuing in IPC-only mode", file=sys.stderr, flush=True)
        return None


def main() -> int:
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    if hasattr(sys.stderr, "reconfigure"):
        sys.stderr.reconfigure(encoding="utf-8", errors="replace")

    ap = argparse.ArgumentParser(description="OpenAI Codex tool-calling LLM bridge for HitagiEngine miku-showcase")
    ap.add_argument("--ipc-dir", required=True)
    ap.add_argument("--model", default=None)
    ap.add_argument("--web-port", type=int, default=18391)
    args = ap.parse_args()

    bridge = LlmBridgeService(Path(args.ipc_dir), args.model)
    srv = start_web_ui(bridge, args.web_port) if args.web_port > 0 else None
    if srv is not None:
        print(f"[miku-llm-bridge] Web chat UI ready at http://127.0.0.1:{args.web_port}", flush=True)
    try:
        bridge.run_ipc_loop()
    finally:
        if srv is not None:
            srv.shutdown()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
