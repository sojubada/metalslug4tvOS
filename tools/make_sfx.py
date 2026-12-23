#!/usr/bin/env python3
"""아케이드풍 효과음을 합성해 WAV 로 쓴다 (표준 라이브러리만 사용).

  python3 tools/make_sfx.py assets/sfx

녹음 자료를 쓰지 않고 파형을 직접 만든다 — 잡음 버스트에 포락선을 씌우고
톤을 섞는 방식이라 8비트 게임기 소리에 가깝게 나온다.
"""
import array
import math
import os
import random
import struct
import sys

RATE = 22050


def write_wav(path, samples):
    """16비트 모노 WAV."""
    data = array.array("h", (max(-32767, min(32767, int(s * 32767))) for s in samples))
    raw = data.tobytes()
    with open(path, "wb") as f:
        f.write(b"RIFF" + struct.pack("<I", 36 + len(raw)) + b"WAVE")
        f.write(b"fmt " + struct.pack("<IHHIIHH", 16, 1, 1, RATE, RATE * 2, 2, 16))
        f.write(b"data" + struct.pack("<I", len(raw)) + raw)


def env(i, n, attack=0.005, decay=1.0, curve=2.0):
    """0→1 로 빠르게 올랐다가 곡선으로 떨어지는 포락선."""
    t = i / n
    a = min(1.0, t / max(1e-6, attack))
    d = max(0.0, 1.0 - t / decay) ** curve
    return a * d


def noise(n, seed=1):
    rnd = random.Random(seed)
    return [rnd.uniform(-1.0, 1.0) for _ in range(n)]


def lowpass(buf, cut):
    """한 극 저역통과. cut 이 작을수록 둔탁해진다."""
    out, prev = [], 0.0
    for s in buf:
        prev += cut * (s - prev)
        out.append(prev)
    return out


def shoot():
    """소총 발사 — 짧은 잡음 탁음에 하강 톤을 얹는다."""
    n = int(RATE * 0.11)
    nz = lowpass(noise(n, 7), 0.45)
    out = []
    for i in range(n):
        e = env(i, n, 0.002, 1.0, 2.6)
        tone = math.sin(2 * math.pi * (760 - 560 * i / n) * i / RATE)
        out.append((nz[i] * 0.75 + tone * 0.35) * e * 0.55)
    return out


def grenade_throw():
    n = int(RATE * 0.18)
    return [math.sin(2 * math.pi * (300 + 520 * i / n) * i / RATE)
            * env(i, n, 0.01, 1.0, 1.6) * 0.32 for i in range(n)]


def explosion():
    """폭발 — 둔탁한 잡음에 저주파 쿵 소리를 섞는다."""
    n = int(RATE * 0.75)
    nz = lowpass(noise(n, 11), 0.10)
    nz2 = lowpass(noise(n, 23), 0.30)
    out = []
    for i in range(n):
        e = env(i, n, 0.004, 1.0, 1.9)
        boom = math.sin(2 * math.pi * (110 - 70 * i / n) * i / RATE)
        out.append((nz[i] * 0.85 + nz2[i] * 0.3 + boom * 0.55) * e * 0.72)
    return out


def jump():
    n = int(RATE * 0.16)
    return [(1.0 if math.sin(2 * math.pi * (330 + 430 * i / n) * i / RATE) > 0 else -1.0)
            * env(i, n, 0.006, 1.0, 2.2) * 0.26 for i in range(n)]


def hit():
    """피격 — 거친 잡음에 하강 사각파."""
    n = int(RATE * 0.26)
    nz = lowpass(noise(n, 31), 0.25)
    out = []
    for i in range(n):
        e = env(i, n, 0.003, 1.0, 1.7)
        sq = 1.0 if math.sin(2 * math.pi * (420 - 300 * i / n) * i / RATE) > 0 else -1.0
        out.append((nz[i] * 0.5 + sq * 0.5) * e * 0.5)
    return out


def pickup():
    """아이템 — 두 음 상승 아르페지오."""
    n = int(RATE * 0.22)
    out = []
    for i in range(n):
        f = 660 if i < n * 0.45 else 990
        out.append(math.sin(2 * math.pi * f * i / RATE) * env(i, n, 0.005, 1.0, 1.1) * 0.3)
    return out


def slug_board():
    """장갑차 탑승 — 묵직한 금속음."""
    n = int(RATE * 0.35)
    nz = lowpass(noise(n, 41), 0.18)
    out = []
    for i in range(n):
        e = env(i, n, 0.004, 1.0, 1.5)
        out.append((nz[i] * 0.6 + math.sin(2 * math.pi * 150 * i / RATE) * 0.5) * e * 0.45)
    return out


def game_over():
    """하강 3음."""
    n = int(RATE * 0.9)
    out = []
    for i in range(n):
        t = i / n
        f = 440 if t < 0.33 else (330 if t < 0.66 else 220)
        out.append(math.sin(2 * math.pi * f * i / RATE) * env(i, n, 0.01, 1.0, 0.8) * 0.3)
    return out


NOTE = {n: i for i, n in enumerate(["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"])}


def freq(name):
    """'A4' → 440.0"""
    return 440.0 * 2 ** ((NOTE[name[:-1]] - 9 + (int(name[-1]) - 4) * 12) / 12)


def song(bpm, lead, bass, drums, echo=0.0):
    """세 성부 반복곡. lead·bass 는 '음:길이(16분음표)' 줄, drums 는 16칸 무늬.
    끝의 여운은 앞으로 돌려 더해 반복되는 자리가 튀지 않게 한다."""
    step = int(RATE * 60 / bpm / 4)
    total = sum(int(t.split(":")[1]) for t in lead.split())
    assert total == sum(int(t.split(":")[1]) for t in bass.split()), "성부 길이가 다르다"
    n = total * step
    buf = [0.0] * n

    def voice(line, duty, vol, decay):
        pos = 0
        for tok in line.split():
            name, ln = tok.split(":"); ln = int(ln) * step
            if name != "-":
                f = freq(name)
                for i in range(int(ln * 0.94)):
                    ph = (f * i / RATE) % 1.0
                    e = min(1.0, i / 60) * max(0.0, 1 - i / ln * decay)
                    buf[(pos + i) % n] += (1.0 if ph < duty else -1.0) * vol * e
            pos += ln

    voice(lead, 0.25, 0.13, 0.55)
    voice(bass, 0.5, 0.12, 0.7)
    snare, hat = lowpass(noise(step * 2, 5), 0.6), noise(step, 9)
    for s16 in range(total):
        c = drums[s16 % len(drums)]
        at = s16 * step
        if c == "K":
            for i in range(step * 2):
                buf[(at + i) % n] += math.sin(2 * math.pi * (45 * i / RATE + 2.2 * (1 - math.exp(-i / 500)))) * 0.42 * (1 - i / step / 2) ** 1.5
        elif c == "S":
            for i in range(step * 2):
                buf[(at + i) % n] += snare[i] * 0.30 * (1 - i / step / 2) ** 3
        if c in "Kh":
            for i in range(step // 2):
                buf[(at + i) % n] += hat[i] * 0.05 * (1 - 2 * i / step) ** 2
    if echo:
        d = step * 3
        buf = [buf[i] + echo * buf[i - d] for i in range(n)]
    peak = max(abs(v) for v in buf)
    return [v / peak * 0.8 for v in buf]


def bgm_stage():
    """진군곡. 새로 지은 가락이다."""
    a = "D4:2 F4:2 A4:4 G4:2 F4:2 E4:4 F4:2 G4:2 A4:2 D5:2 C5:6 A4:2 "
    b = "A#4:4 A4:2 G4:2 F4:4 D4:4 E4:2 F4:2 G4:2 E4:2 A4:8 "
    c = "D5:4 C5:2 A4:2 A#4:4 G4:4 C5:4 A#4:2 G4:2 A4:4 F4:4 "
    d = "G4:2 A4:2 A#4:2 C5:2 D5:4 A4:4 G4:2 F4:2 E4:2 C#4:2 D4:6 -:2 "
    walk = lambda r, f: f"{r}:2 {r}:1 {r}:1 {f}:2 {r}:2 "
    ab = walk("D2", "A2") * 2 + walk("F2", "C3") * 2 + walk("A#1", "F2") * 2 + walk("C2", "G2") + walk("A1", "E2")
    cd = walk("A#1", "F2") + walk("G1", "D2") + walk("C2", "G2") + walk("F2", "C3") + walk("G1", "D2") + walk("D2", "A2") + walk("A1", "E2") + walk("D2", "A2")
    return song(132, (a + b) * 2 + c + d + a + b, ab * 2 + cd + ab, "KhhhShhKKhKhShhS", 0.25)


def bgm_boss():
    """보스전. 빠르고 낮은 단조 반복."""
    a = "E4:1 E4:1 G4:2 E4:1 E4:1 A#4:2 A4:2 G4:2 E4:2 D#4:2 "
    b = "E4:1 E4:1 G4:2 B4:2 D5:2 C5:2 B4:2 G4:2 F#4:2 "
    c = "C5:4 B4:4 A#4:4 A4:4 G4:2 F#4:2 F4:2 E4:2 D#4:4 B3:4 "
    run = lambda r: f"{r}:1 " * 8
    return song(158, (a + b) * 2 + c, (run("E2") * 2 + run("E2") + run("D2")) * 2 + run("C2") + run("A#1") + run("G1") + run("B1"),
                "KhKhShKhKhKhShSS", 0.2)


def clear():
    """스테이지 클리어 팡파르."""
    out = song(150, "D4:2 F4:2 A4:2 D5:4 A4:2 D5:12", "D2:2 D2:2 D2:2 D2:4 A2:2 D2:12", "h", 0.2)
    return [v * 0.6 for v in out]


SFX = {
    "shoot": shoot, "grenade": grenade_throw, "explosion": explosion,
    "jump": jump, "hit": hit, "pickup": pickup,
    "slug": slug_board, "gameover": game_over,
    "clear": clear, "bgm_stage": bgm_stage, "bgm_boss": bgm_boss,
}


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else "assets/sfx"
    os.makedirs(out, exist_ok=True)
    for name, fn in SFX.items():
        path = os.path.join(out, f"{name}.wav")
        write_wav(path, fn())
        print(f"  {name}.wav  {os.path.getsize(path)//1024}KB")
    print(f"{len(SFX)}개 생성 -> {out}")


if __name__ == "__main__":
    main()
