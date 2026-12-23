#!/usr/bin/env python3
"""0.4.0 그림 중 잘못 잘리거나 지워진 것을 고친다.

    python3 tools/art_repair.py <0.4.0 의 assets 폴더> --out assets

- Explosion: 칸 경계가 그림 한가운데를 지나 옆 칸으로 넘어간 조각을 제 칸으로 모은다
- Smoke:     둘로 갈라진 장을 붙이고, 비어 버린 마지막 장은 앞 장을 흐려 만든다
- Slug:      배경색과 함께 지워진 바퀴·차체 안쪽·주포를 다시 그린다
- BG_Far:    능선 아래에 남은 파란 배경을 모래색으로 채운다
- Ground:    위아래의 빈 줄을 잘라 낸다(지면과 하늘 사이에 빈 띠가 생기던 원인)
- RECUT:     칸 경계가 몸을 지나는 시트. 이어진 덩어리를 찾아 한 칸에 하나씩 다시 담는다
"""
import argparse, json, os
from PIL import Image, ImageDraw

H = 128


def load(root, name):
    return Image.open(os.path.join(root, name + ".png")).convert("RGBA")


def save(out, name, frames):
    w = max(f.width for f in frames)
    sheet = Image.new("RGBA", (w * len(frames), H))
    os.makedirs(os.path.join(out, name), exist_ok=True)
    for i, f in enumerate(frames):
        cell = Image.new("RGBA", (w, H))
        cell.paste(f, ((w - f.width) // 2, (H - f.height) // 2))
        sheet.paste(cell, (w * i, 0))
        cell.save(os.path.join(out, name, f"{os.path.basename(name)}_{i:02d}.png"))
    sheet.save(os.path.join(out, name + ".png"))
    return w, len(frames)


def trim(im):
    return im.crop(im.getbbox())


def join(left, right):
    """세로 높이를 맞춘 두 조각을 빈틈 없이 붙인다."""
    left, right = trim(left), trim(right)
    im = Image.new("RGBA", (left.width + right.width, max(left.height, right.height)))
    im.paste(left, (0, (im.height - left.height) // 2))
    im.paste(right, (left.width, (im.height - right.height) // 2))
    return im


def fade(im, keep):
    """체크무늬로 솎아 사라지는 느낌을 낸다. 반투명은 쓰지 않는다."""
    im = im.copy(); px = im.load()
    for y in range(im.height):
        for x in range(im.width):
            if ((x // 4) * 7 + (y // 4) * 5) % 8 >= keep:
                px[x, y] = (0, 0, 0, 0)
    return im


def explosion(src):
    im = load(src, "WeaponSFX/Explosion"); cut = lambda a, b: im.crop((a, 0, b, H))
    ball = trim(cut(334, 429))
    # 네 번째 장의 오른쪽 조각은 크기가 다르게 잘려 있어 왼쪽 절반을 뒤집어 채운다
    half = ball.crop((0, 0, ball.width // 2, ball.height))
    fire = join(half, half.transpose(Image.FLIP_LEFT_RIGHT))
    smoke = trim(cut(469, 545))
    half = smoke.crop((0, 0, min(48, smoke.width), smoke.height))
    smoke = join(half, half.transpose(Image.FLIP_LEFT_RIGHT))
    flash = trim(cut(110, 180))
    half = flash.crop((flash.width - 45, 0, flash.width, flash.height))
    flash = join(half.transpose(Image.FLIP_LEFT_RIGHT), half)
    return [trim(cut(0, 60)), flash, trim(cut(203, 326)), fire, smoke, fade(smoke, 3)]


def smoke(src):
    im = load(src, "WeaponSFX/Smoke"); cut = lambda a, b: im.crop((a, 0, b, H))
    puff = join(cut(120, 187), cut(206, 252))
    ring = trim(cut(294, 430))
    small = puff.resize((puff.width * 3 // 4, puff.height * 3 // 4), Image.NEAREST)
    return [trim(cut(0, 95)), small, puff, ring, fade(ring, 4)]


def slug(src):
    im = load(src, "Vehicle/Player/Slug")
    out = Image.new("RGBA", (216, H)); d = ImageDraw.Draw(out)
    dark, line, steel, light = (46, 54, 14, 255), (20, 24, 8, 255), (96, 100, 84, 255), (150, 154, 132, 255)
    # 차체 안쪽(지워진 자리)을 어둡게 받친다
    d.polygon([(18, 44), (108, 44), (112, 74), (158, 84), (176, 92), (172, 112), (150, 108), (18, 104), (8, 92)], fill=dark)
    # 주포
    d.rectangle((104, 50, 204, 61), fill=line); d.rectangle((106, 52, 202, 59), fill=steel); d.rectangle((106, 53, 202, 54), fill=light)
    d.rectangle((196, 47, 212, 64), fill=line); d.rectangle((198, 49, 210, 62), fill=steel); d.rectangle((198, 50, 210, 52), fill=light)
    # 운전병 목·어깨
    d.polygon([(54, 30), (84, 30), (90, 46), (46, 46)], fill=dark)
    out.alpha_composite(im, (0, 0))
    for cx in (36, 116):   # 바퀴는 차체 앞에 그려 휠 하우스를 채운다
        cy, r = 107, 20
        d.ellipse((cx - r, cy - r, cx + r, cy + r), fill=line)
        d.ellipse((cx - r + 3, cy - r + 3, cx + r - 3, cy + r - 3), fill=(58, 58, 54, 255))
        d.ellipse((cx - 10, cy - 10, cx + 10, cy + 10), fill=line)
        d.ellipse((cx - 8, cy - 8, cx + 8, cy + 8), fill=steel)
        d.ellipse((cx - 3, cy - 3, cx + 3, cy + 3), fill=light)
    return [out]


def bg_far(src):
    im = load(src, "Map/BG_Far"); px = im.load()
    sand = lambda c: c[3] > 128 and c[0] > c[2] + 40
    for x in range(im.width):
        top = next((y for y in range(H) if px[x, y][3] > 128 and (sand(px[x, y]) or sum(px[x, y][:3]) < 150)), H - 1)
        for y in range(H):
            if y < top:
                px[x, y] = (0, 0, 0, 0)
            elif not (sand(px[x, y]) or (px[x, y][3] > 128 and sum(px[x, y][:3]) < 150)):
                band = min(3, (y - top) // 22)   # 아래로 갈수록 어두운 네 단
                px[x, y] = [(214, 142, 66, 255), (196, 124, 58, 255), (176, 108, 54, 255), (158, 96, 52, 255)][band]
    return [im]


def ground(src):
    im = load(src, "Map/Ground_Tile").crop((0, 31, 627, 116))
    base = Image.new("RGBA", im.size, (150, 96, 40, 255)); base.alpha_composite(im)
    return [base.resize((base.width * H // base.height, H), Image.NEAREST)]


def muzzle(src):
    im = load(src, "WeaponSFX/Muzzle")
    star = im.crop((136, 0, 206, H)); star = join(trim(star).transpose(Image.FLIP_LEFT_RIGHT), trim(star))
    return [trim(im.crop((0, 0, 60, H))), star, trim(im.crop((206, 0, 309, H)))]


def olive(im):
    """뛰는 그림만 군복이 형광 연두로 뽑혀 있어 다른 동작의 올리브색에 맞춘다."""
    px = im.load()
    for y in range(im.height):
        for x in range(im.width):
            r, g, b, a = px[x, y]
            if a and g > r * 1.08 and g > b * 1.4:
                px[x, y] = (int(r * 0.72), int(g * 0.58), int(b * 0.6 + g * 0.2), a)
    return im


RECUT = ["Map/BG_Mid", "Character/Enemy/Soldier/Soldier_Death", "Character/Enemy/Soldier/Soldier_Run",
         "Character/Enemy/Soldier/Grenadier", "Character/Player/Run", "Character/Player/Hit",
         "Character/Player/Fire", "Character/Player/Jump", "WeaponSFX/Impact"]


def recut(src, name, n):
    im = load(src, name); w = im.width; px = im.load()
    count = [sum(px[x, y][3] > 40 for y in range(H)) for x in range(w)]
    seen, blobs = set(), []
    for x0 in range(w):
        for y0 in range(H):
            if (x0, y0) in seen or px[x0, y0][3] <= 40:
                continue
            seen.add((x0, y0)); todo, blob = [(x0, y0)], []
            while todo:
                x, y = todo.pop(); blob.append((x, y))
                for q in ((x + i, y + j) for i in (-1, 0, 1) for j in (-1, 0, 1)):
                    if 0 <= q[0] < w and 0 <= q[1] < H and q not in seen and px[q][3] > 40:
                        seen.add(q); todo.append(q)
            blobs.append(blob)
    blobs.sort(key=len, reverse=True)
    big = [b for b in blobs if len(b) > 0.25 * len(blobs[-1 if len(blobs) < n else n - 1]) and len(b) > 300]
    while len(big) < n:   # 서로 닿아 한 덩어리가 된 것은 가장 가는 세로줄에서 가른다
        b = max(big, key=lambda b: max(p[0] for p in b) - min(p[0] for p in b))
        lo, hi = min(p[0] for p in b), max(p[0] for p in b); span = hi - lo
        in_col = [0] * w
        for p in b:
            in_col[p[0]] += 1
        parts = max(2, round(span / (w / n)))
        mid = lo + span // parts
        at = min(range(mid - 18, mid + 19), key=lambda x: in_col[x])
        big.remove(b); big += [[p for p in b if p[0] < at], [p for p in b if p[0] >= at]]
    big = sorted(sorted(big, key=len, reverse=True)[:n], key=lambda b: sum(p[0] for p in b) / len(b))
    mids = [sum(p[0] for p in b) / len(b) for b in big]
    used = {p for b in big for p in b}
    for b in blobs:       # 떨어진 조각은 가까운 몸에 붙인다. 아주 작은 티는 버린다
        if b[0] in used or len(b) < 25:
            continue
        c = sum(p[0] for p in b) / len(b)
        big[min(range(n), key=lambda i: abs(mids[i] - c))] += b
    half = max(max(abs(p[0] - m) for p in b) for b, m in zip(big, mids))
    out = []
    for b, m in zip(big, mids):
        cell = Image.new("RGBA", (int(half) * 2 + 4, H)); cp = cell.load()
        drop = 0 if name.startswith("WeaponSFX") else H - 1 - max(p[1] for p in b)   # 발바닥을 칸 아래에 맞춘다
        for x, y in b:
            cp[int(x - m + half + 1), y + drop] = px[x, y]
        out.append(olive(cell) if name.endswith("Jump") else cell)
    return out


def main():
    ap = argparse.ArgumentParser(); ap.add_argument("src"); ap.add_argument("--out", default="assets")
    a = ap.parse_args(); meta = os.path.join(a.out, "sprites.json"); m = json.load(open(meta))
    for name, fn in {"WeaponSFX/Explosion": explosion, "WeaponSFX/Smoke": smoke, "Vehicle/Player/Slug": slug, "Map/BG_Far": bg_far,
                     "Map/Ground_Tile": ground, "WeaponSFX/Muzzle": muzzle, **{r: (lambda src, r=r: recut(src, r, m[r]["frames"])) for r in RECUT}}.items():
        w, n = save(a.out, name, fn(a.src))
        m[name].update(frames=n, cell_w=w, cell_h=H); print(name, n, w)
    json.dump(m, open(meta, "w"), ensure_ascii=False, indent=2)


if __name__ == "__main__":
    main()
