#!/usr/bin/env python3
"""Builds the demo video from the recorded terminal sessions (demo/casts) and a synthetic
voice-over (demo/narration.json). Each scene lasts as long as the longer of its narration and
its recording; the recording plays with its real timing and then holds its last screen.
Run with a Python that has pyte and Pillow:  python3 tools/make_video.py
Narration uses the HyperFrames CLI's `tts` command: set HYPERFRAMES to its executable and
TTS_PYTHON to the Python environment it should use for speech (only needed for lines not yet
in demo/tts-cache).
Scenes are terminal recordings (cast), video clips or named slices of one (demo/clips), or text cards.
Output: demo/out/blockmap-demo.mp4 (1920x1080, 30 fps) and demo/out/captions.srt.
"""
import hashlib, json, os, subprocess, sys, wave
import pyte
from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
DEMO = os.path.join(ROOT, "demo")
OUT = os.path.join(DEMO, "out")
CACHE = os.path.join(DEMO, "tts-cache")
HF = os.environ.get("HYPERFRAMES", "hyperframes")
TTS_PY = os.environ.get("TTS_PYTHON", "")
W, H, FPS = 1920, 1080, 30
FONT = "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf"
FONT_B = "/usr/share/fonts/truetype/dejavu/DejaVuSansMono-Bold.ttf"
SANS = "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"
SANS_B = "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"
BG, PANEL, BAR, FG, DIM = (13, 17, 23), (22, 27, 34), (33, 38, 45), (201, 209, 217), (139, 148, 158)
ANSI = {"red": (255, 123, 114), "yellow": (227, 179, 65), "brown": (227, 179, 65), "magenta": (210, 168, 255), "default": FG,
        "green": (126, 231, 135), "blue": (121, 192, 255), "cyan": (118, 227, 234), "white": (240, 246, 252)}
LEAD, TAIL = 0.4, 0.9                 # silence before the voice; hold after the later of voice and recording


def tts(text, voice, speed):
    os.makedirs(CACHE, exist_ok=True)
    path = os.path.join(CACHE, hashlib.sha1(f"{voice}|{speed}|{text}".encode()).hexdigest()[:16] + ".wav")
    if not os.path.exists(path):
        if not TTS_PY:
            sys.exit("narration line not in demo/tts-cache: set HYPERFRAMES (the hyperframes CLI) and TTS_PYTHON "
                     "(the Python it uses for speech) to synthesise it")
        env = dict(os.environ, HYPERFRAMES_PYTHON=TTS_PY, HYPERFRAMES_NO_TELEMETRY="1", HYPERFRAMES_NO_UPDATE_CHECK="1",
                   HYPERFRAMES_SKIP_SKILLS="1", DO_NOT_TRACK="1")
        r = subprocess.run([HF, "tts", text, "-o", path, "-v", voice, "-s", str(speed), "--json"], env=env,
                           capture_output=True, text=True)
        if r.returncode != 0 or not os.path.exists(path):
            sys.exit(f"tts failed: {r.stdout[-400:]} {r.stderr[-400:]}")
    with wave.open(path) as w:
        return path, w.getnframes() / w.getframerate()


def load_cast(name):
    lines = open(os.path.join(DEMO, "casts", f"{name}.cast")).read().splitlines()
    head = json.loads(lines[0])
    return head, [json.loads(l) for l in lines[1:]]


class Term:
    """Replays a cast into a pyte screen and draws it."""
    def __init__(self, name):
        self.head, self.events = load_cast(name)
        self.screen = pyte.Screen(self.head["width"], self.head["height"])
        self.stream = pyte.Stream(self.screen)
        self.i = 0
        self.duration = self.events[-1][0] if self.events else 0

    def advance(self, t):
        changed = False
        while self.i < len(self.events) and self.events[self.i][0] <= t:
            self.stream.feed(self.events[self.i][2])
            self.i += 1
            changed = True
        return changed


def fit_font(path, cols, width):
    size = 40
    while size > 10:
        f = ImageFont.truetype(path, size)
        if f.getlength("M" * cols) <= width:
            return f, size
        size -= 1
    return ImageFont.truetype(path, 10), 10


def draw_terminal(img, term, title):
    d = ImageDraw.Draw(img)
    x0, y0, x1, y1 = 40, 40, W - 40, H - 190
    d.rounded_rectangle([x0, y0, x1, y1], 14, fill=PANEL)
    d.rounded_rectangle([x0, y0, x1, y0 + 44], 14, fill=BAR)
    d.rectangle([x0, y0 + 30, x1, y0 + 44], fill=BAR)
    for k, c in enumerate([(255, 95, 86), (255, 189, 46), (39, 201, 63)]):
        d.ellipse([x0 + 20 + k * 26, y0 + 14, x0 + 36 + k * 26, y0 + 30], fill=c)
    tf = ImageFont.truetype(SANS, 20)
    d.text(((x0 + x1) / 2, y0 + 22), title, fill=DIM, font=tf, anchor="mm")
    cols, rows = term.head["width"], term.head["height"]
    font, size = fit_font(FONT, cols, x1 - x0 - 48)
    bold = ImageFont.truetype(FONT_B, size)
    lh = int(size * 1.32)
    tx, ty = x0 + 24, y0 + 62
    buf = term.screen.buffer
    for r in range(rows):
        line = buf[r]
        x = tx
        run, run_fg, run_b = "", None, False
        for c in range(cols):
            ch = line[c]
            fg = ANSI.get(ch.fg, FG) if ch.fg != "default" else FG
            if (fg, ch.bold) != (run_fg, run_b) and run:
                d.text((x, ty + r * lh), run, fill=run_fg, font=bold if run_b else font)
                x += font.getlength(run)
                run = ""
            run_fg, run_b = fg, ch.bold
            run += ch.data
        if run.strip():
            d.text((x, ty + r * lh), run, fill=run_fg, font=bold if run_b else font)
    cy, cx = term.screen.cursor.y, term.screen.cursor.x
    d.rectangle([tx + cx * font.getlength("M"), ty + cy * lh + 2, tx + (cx + 1) * font.getlength("M"), ty + cy * lh + size + 4],
                fill=(88, 166, 255))


CLIPS = os.path.join(DEMO, "clips")
CW, CH, CY = 1664, 936, 0            # a clip is drawn at this size near the top, so captions get their own strip


def probe(path):
    return float(subprocess.run(["ffprobe", "-v", "error", "-show_entries", "format=duration", "-of", "csv=p=0", path],
                                capture_output=True, text=True, check=True).stdout)


def clip_span(sc):
    """(file, start, length) of a clip scene; a 'shot' is a named slice from <clip>.shots.json."""
    path = os.path.join(CLIPS, sc["clip"])
    if "shot" not in sc:
        return path, 0.0, probe(path)
    marks = json.load(open(os.path.splitext(path)[0] + ".shots.json"))
    i = next(k for k, m in enumerate(marks) if m["name"] == sc["shot"])
    start = max(0.0, marks[i]["t"])
    return path, start, marks[i + 1]["t"] - start


class Clip:
    """Frames of a video slice, scaled; holds the last frame when the slice runs out."""
    def __init__(self, sc):
        path, start, length = clip_span(sc)
        self.p = subprocess.Popen(["ffmpeg", "-loglevel", "error", "-ss", f"{start:.3f}", "-t", f"{length:.3f}", "-i", path,
                                   "-vf", f"fps={FPS},scale={CW}:{CH}:flags=lanczos", "-f", "rawvideo", "-pix_fmt", "rgb24", "-"],
                                  stdout=subprocess.PIPE)
        self.last, self.n = None, 0

    def next(self):
        buf = self.p.stdout.read(CW * CH * 3) if self.p else b""
        if len(buf) == CW * CH * 3:
            self.last = Image.frombytes("RGB", (CW, CH), buf)
            self.n += 1
            return True
        if self.p:
            self.p.stdout.close(); self.p.wait(); self.p = None
        return False


def draw_clip(clip, footer):
    edge = clip.last.getpixel((2, 2))             # the clip's own background colour, so no frame shows around it
    img = Image.new("RGB", (W, H), edge)
    img.paste(clip.last, ((W - CW) // 2, CY))
    if footer:
        ImageDraw.Draw(img).text((W / 2, CY + CH - 46), footer, fill=DIM, font=ImageFont.truetype(SANS, 26), anchor="mm")
    return img


def draw_card(img, lines):
    d = ImageDraw.Draw(img)
    big = ImageFont.truetype(SANS_B, 120)
    mid = ImageFont.truetype(SANS, 44)
    small = ImageFont.truetype(SANS, 32)
    d.text((W / 2, H / 2 - 120), lines[0], fill=(240, 246, 252), font=big, anchor="mm")
    for k, s in enumerate(lines[1:]):
        d.text((W / 2, H / 2 + 10 + k * 64), s, fill=FG if k == 0 else DIM, font=mid if k == 0 else small, anchor="mm")


def caption_chunks(text, dur):
    """Split narration into caption lines of up to ~70 characters, timed by length."""
    words, chunks, cur = text.split(), [], ""
    for w in words:
        if len(cur) + len(w) + 1 > 70 and cur:
            chunks.append(cur)
            cur = w
        else:
            cur = (cur + " " + w).strip()
        if cur.endswith((".", "?", ":")) and len(cur) > 30:
            chunks.append(cur)
            cur = ""
    if cur:
        chunks.append(cur)
    total = sum(len(c) for c in chunks)
    t, out = 0.0, []
    for c in chunks:
        d = dur * len(c) / total
        out.append((t, t + d, c))
        t += d
    return out


def draw_caption(img, text):
    if not text:
        return
    d = ImageDraw.Draw(img)
    f = ImageFont.truetype(SANS, 40)
    wdt = f.getlength(text)
    d.rounded_rectangle([W / 2 - wdt / 2 - 24, H - 140, W / 2 + wdt / 2 + 24, H - 70], 12, fill=(0, 0, 0))
    d.text((W / 2, H - 105), text, fill=(255, 255, 255), font=f, anchor="mm")


def srt_time(t):
    ms = int(round(t * 1000))
    return f"{ms // 3600000:02d}:{ms // 60000 % 60:02d}:{ms // 1000 % 60:02d},{ms % 1000:03d}"


def main():
    spec = json.load(open(os.path.join(DEMO, "narration.json")))
    os.makedirs(OUT, exist_ok=True)
    plan, t = [], 0.0
    for sc in spec["scenes"]:
        wav, vdur = tts(sc.get("speak", sc["text"]), spec["voice"], spec["speed"])
        cdur = load_cast(sc["cast"])[1][-1][0] if "cast" in sc else clip_span(sc)[2] if "clip" in sc else 0
        dur = max(LEAD + vdur, cdur) + TAIL
        plan.append(dict(sc, wav=wav, vdur=vdur, start=t, dur=dur))
        t += dur
    total = t
    print(f"{len(plan)} scenes, {total:.1f} s")
    for p in plan:
        print(f"  {int(p['start']) // 60}:{int(p['start']) % 60:02d}  {p['id']}")

    # Audio: each voice clip placed at its scene start + LEAD.
    inputs, filt = [], []
    for k, p in enumerate(plan):
        inputs += ["-i", p["wav"]]
        ms = int((p["start"] + LEAD) * 1000)
        filt.append(f"[{k}:a]aresample=48000,adelay={ms}|{ms}[a{k}]")
    mix = "".join(f"[a{k}]" for k in range(len(plan)))
    filt.append(f"{mix}amix=inputs={len(plan)}:normalize=0,apad=whole_dur={total:.3f},loudnorm=I=-16:TP=-1.5:LRA=11[out]")
    audio = os.path.join(OUT, "voice.wav")
    subprocess.run(["ffmpeg", "-y", "-loglevel", "error"] + inputs + ["-filter_complex", ";".join(filt), "-map", "[out]",
                    "-ar", "48000", "-ac", "2", audio], check=True)

    # Captions file.
    with open(os.path.join(OUT, "captions.srt"), "w") as f:
        n = 1
        for p in plan:
            for a, b, c in caption_chunks(p["text"], p["vdur"]):
                f.write(f"{n}\n{srt_time(p['start'] + LEAD + a)} --> {srt_time(p['start'] + LEAD + b)}\n{c}\n\n")
                n += 1

    # Video frames, piped to ffmpeg.
    video = os.path.join(OUT, "video.mp4")
    ff = subprocess.Popen(["ffmpeg", "-y", "-loglevel", "error", "-f", "rawvideo", "-pix_fmt", "rgb24", "-s", f"{W}x{H}",
                           "-r", str(FPS), "-i", "-", "-c:v", "libx264", "-preset", "medium", "-crf", "18",
                           "-pix_fmt", "yuv420p", video], stdin=subprocess.PIPE)
    frames = 0
    for p in plan:
        term = Term(p["cast"]) if "cast" in p else None
        clip = Clip(p) if "clip" in p else None
        title = term.head["title"].replace("blockmap demo: ", "root@blockmap · ") if term else ""
        caps = caption_chunks(p["text"], p["vdur"])
        last_key, last_img = None, None
        nfr = int(round(p["dur"] * FPS))
        for fi in range(nfr):
            lt = fi / FPS
            if term:
                term.advance(lt)
            cap = next((c for a, b, c in caps if a <= lt - LEAD < b), "")
            blink = (fi // 15) % 2
            if clip:
                clip.next()
            key = (term.i if term else clip.n if clip else -1, cap, blink)
            if key != last_key:
                img = draw_clip(clip, p.get("footer")) if clip else Image.new("RGB", (W, H), BG)
                if clip:
                    pass
                elif term:
                    draw_terminal(img, term, title)
                    if not blink:
                        pass
                else:
                    draw_card(img, p["card"])
                draw_caption(img, cap)
                last_img, last_key = img.tobytes(), key
            ff.stdin.write(last_img)
            frames += 1
    ff.stdin.close()
    if ff.wait() != 0:
        sys.exit("ffmpeg (video) failed")

    final = os.path.join(OUT, "blockmap-demo.mp4")
    subprocess.run(["ffmpeg", "-y", "-loglevel", "error", "-i", video, "-i", audio, "-c:v", "copy", "-c:a", "aac",
                    "-b:a", "192k", "-shortest", "-metadata", "comment=Narration is AI-generated (Kokoro TTS). Terminal recordings are unedited runs on QNX SDP 8.0 in QEMU.",
                    final], check=True)
    print(f"{frames} frames -> {final}")


if __name__ == "__main__":
    main()
