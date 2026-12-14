#!/usr/bin/env python3
"""Render the hmclock text faces with the real font blitter (host preview)."""
import os, re, struct
from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, "..", "src", "epd")

def load(name):
    txt = open(os.path.join(SRC, name + ".h"), encoding="utf-8").read()
    m = re.search(r"\{\s*(.*?)\};", txt, re.S)
    data = bytes(int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]{2})", m.group(1)))
    cnt = struct.unpack_from("<H", data, 0)[0]
    glyphs = {}
    for i in range(cnt):
        cp, off = struct.unpack_from("<HH", data, 2 + i * 4)
        glyphs[cp] = off
    return data, glyphs

FONTS = {k: load(k) for k in ("sfont", "sfontm", "sfontd", "font50", "font66")}

def adv(font, cp):
    data, g = FONTS[font]
    off = g.get(cp)
    return data[off] if off is not None else 4

def width(font, s):
    return sum(adv(font, ord(c)) for c in s)

def blit(img, font, x, y, s):
    data, g = FONTS[font]
    for c in s:
        cp = ord(c)
        off = g.get(cp)
        if off is None:
            x += 4
            continue
        a, bw, bh = data[off], data[off+1], data[off+2]
        bx = data[off+3] - 256 if data[off+3] > 127 else data[off+3]
        by = data[off+4] - 256 if data[off+4] > 127 else data[off+4]
        lsize = (bw + 7) // 8
        p = off + 5
        for r in range(bh):
            for c2 in range(bw):
                if data[p + (c2 >> 3)] & (0x80 >> (c2 & 7)):
                    px, py = x + bx + c2, y + by + r
                    if 0 <= px < img.width and 0 <= py < img.height:
                        img.putpixel((px, py), 0)
            p += lsize
        x += a
    return x

def center(img, font, y, s):
    blit(img, font, (img.width - width(font, s)) // 2, y, s)

def wrap(font, s, maxw):
    out, cur = [], ""
    for word in s.split(" "):
        t = word if not cur else cur + " " + word
        if width(font, t) <= maxw or not cur:
            cur = t
        else:
            out.append(cur)
            cur = word
    if cur:
        out.append(cur)
    return out

def frame(w, h):
    return Image.new("1", (w, h), 1)

def round_box(im, x1, y1, x2, y2, color=0):
    d = ImageDraw.Draw(im)
    d.line([x1+1, y1, x2-1, y1], fill=color)
    d.rectangle([x1, y1+1, x2, y2-1], fill=color)
    d.line([x1+1, y2, x2-1, y2], fill=color)

def round_rect(im, x1, y1, x2, y2, color=0):
    d = ImageDraw.Draw(im)
    d.line([x1+1, y1, x2-1, y1], fill=color)
    d.line([x1+1, y2, x2-1, y2], fill=color)
    d.line([x1, y1+1, x1, y2-1], fill=color)
    d.line([x2, y1+1, x2, y2-1], fill=color)

def face0(w, h, today):
    im = frame(w, h)
    d = ImageDraw.Draw(im)
    blit(im, "sfont", 6, 2, "Chủ Nhật, 13/12/2026")
    pct = "3.05V"
    blit(im, "sfont", w-24-4-width("sfont", pct), 2, pct)
    d.rectangle([w-24, 4, w-10, 12], outline=0)
    d.rectangle([w-8, 7, w-6, 9], fill=0)
    d.rectangle([w-24+12-7, 6, w-24+12, 10], fill=0)
    div_top = 19 if h >= 120 else 17
    div_bot = h - (24 if h >= 120 else 22)
    d.line([6, div_top, w-7, div_top], fill=0)
    big = 3 if (w >= 5*54+12 and (div_bot - div_top) >= 72) else 1
    bh = 66 if big == 3 else 50
    cy = max(div_top + 1, div_top + ((div_bot - div_top) - bh)//2 - 1)
    center(im, "font66" if big == 3 else "font50", cy, "12:34")
    d.line([6, div_bot, w-7, div_bot], fill=0)
    sy = min(h - 15, div_bot + 4)
    round_box(im, 6, sy-1, 28, sy+14, 0)
    blit_color(im, "sfont", 9, sy, "ÂM", 1)
    blit(im, "sfont", 32, sy, "25/11 · 27°C")
    right_x = w - 6
    bx = right_x - 34
    round_box(im, bx, sy-1, right_x, sy+14, 0)
    blit_color(im, "sfont", bx+6, sy, "BLE", 1)
    right_x = bx - 5
    sbuf = "Ngủ 22-6"
    sw = width("sfont", sbuf) + 8
    round_rect(im, right_x-sw, sy-1, right_x, sy+14, 0)
    blit(im, "sfont", right_x-sw+4, sy, sbuf)
    return im

def blit_color(img, font, x, y, s, color):
    data, g = FONTS[font]
    for c in s:
        cp = ord(c)
        off = g.get(cp)
        if off is None:
            x += 4
            continue
        a, bw, bh = data[off], data[off+1], data[off+2]
        bx = data[off+3] - 256 if data[off+3] > 127 else data[off+3]
        by = data[off+4] - 256 if data[off+4] > 127 else data[off+4]
        lsize = (bw + 7) // 8
        p = off + 5
        for r in range(bh):
            for c2 in range(bw):
                if data[p + (c2 >> 3)] & (0x80 >> (c2 & 7)):
                    px, py = x + bx + c2, y + by + r
                    if 0 <= px < img.width and 0 <= py < img.height:
                        img.putpixel((px, py), color)
            p += lsize
        x += a
    return x

def face1(w, h, today):
    im = frame(w, h)
    blit(im, "sfont", 6, 2, "Tháng 12 / 2026")
    clk_w = width("sfont", "12:34")
    px = w - 6 - (clk_w + 10)
    round_box(im, px, 1, w-6, 15, 0)
    blit_color(im, "sfont", px+5, 1, "12:34", 1)
    cell = w // 7
    wy = 21 if h >= 120 else 18
    gy = 39 if h >= 120 else 35
    round_box(im, 4, wy, w-5, wy+14, 0)
    for i, s in enumerate(["T2", "T3", "T4", "T5", "T6", "T7", "CN"]):
        blit_color(im, "sfont", i*cell + (cell-width("sfont", s))//2, wy, s, 1)
    rh = max(9, min(14, (h-gy)//6))
    dfont = "sfontd" if h < 120 else "sfont"
    fh = 9 if h < 120 else 13
    first = 2
    col0 = (first + 6) % 7
    for dnum in range(1, 32):
        idx = col0 + dnum - 1
        r, c = idx // 7, idx % 7
        y = gy + r*rh
        if y + fh > h:
            break
        s = str(dnum)
        x = c*cell + (cell-width(dfont, s))//2
        if dnum == 13:
            by1 = (y + 1) if h < 120 else (y - 1)
            by2 = (y + rh - 1) if h < 120 else (y + 12)
            round_box(im, c*cell+3, by1, (c+1)*cell-4, by2, 0)
            blit_color(im, dfont, x, y, s, 1)
        else:
            blit(im, dfont, x, y, s)
    return im

def face3(w, h):
    im = frame(w, h)
    d = ImageDraw.Draw(im)
    d.rectangle([0, 0, w-1, 16], fill=0)
    blit_color(im, "sfont", 6, 1, "SỰ KIỆN", 1)
    blit_color(im, "sfont", w-6-width("sfont", "12:34"), 1, "12:34", 1)
    cx2 = w - 6
    cx1 = cx2 - 70
    round_rect(im, cx1, 20, cx2, 59, 0)
    lines = wrap("sfont", "Sinh nhật mẹ", cx1-12)[:2]
    for i, ln in enumerate(lines):
        blit(im, "sfont", 6, 22 + i*16, ln)
    s = "42"
    nw = width("sfontm", s)
    label = "ngày nữa"
    lw = width("sfont", label)
    blit(im, "sfontm", cx1+(cx2-cx1-nw)//2, 21, s)
    blit(im, "sfont", cx1+(cx2-cx1-lw)//2, 44, label)
    d.line([6, 62, w-7, 62], fill=0)
    ny = 66
    nlines = max(1, min(3, (h-ny)//16))
    note = wrap("sfont", "Ghi chú: Mua bánh kem và quà tặng. Nhớ đặt bàn trước.", w-12)[:nlines]
    for i, ln in enumerate(note):
        blit(im, "sfont", 6, ny + i*16, ln)
    return im

def face4(w, h):
    im = frame(w, h)
    d = ImageDraw.Draw(im)
    cx2 = w - 6
    cx1 = cx2 - 74
    left_w = cx1 - 12
    div_bot = h - 24
    round_box(im, 6, 3, 28, 17, 0)
    blit_color(im, "sfont", 9, 3, "ÂM", 1)
    blit(im, "sfont", 32, 3, "25/11")
    vbuf = "3.05V"
    blit(im, "sfont", cx1-6-width("sfont", vbuf), 3, vbuf)
    d.line([6, 20, cx1-6, 20], fill=0)
    clk_w = width("sfontm", "12:34")
    blit(im, "sfontm", 6+(left_w-clk_w)//2, 26, "12:34")
    st = "27°C · BLE nối"
    blit(im, "sfont", 6+(left_w-width("sfont", st))//2, 57, st)
    round_rect(im, cx1, 3, cx2, div_bot-5, 0)
    round_box(im, cx1, 3, cx2, 18, 0)
    mstr = "THÁNG 12"
    blit_color(im, "sfont", cx1+(cx2-cx1-width("sfont", mstr))//2, 3, mstr, 1)
    dstr = "13"
    blit(im, "sfontm", cx1+(cx2-cx1-width("sfontm", dstr))//2, 22, dstr)
    wd = "Chủ Nhật"
    blit(im, "sfont", cx1+(cx2-cx1-width("sfont", wd))//2, 52, wd)
    d.line([6, div_bot-1, w-7, div_bot-1], fill=0)
    cell = w // 7
    y = div_bot + 4
    for i, s in enumerate(["T2", "T3", "T4", "T5", "T6", "T7", "CN"]):
        tw = width("sfont", s)
        if i == 6:
            round_box(im, i*cell+3, y-1, (i+1)*cell-4, y+14, 0)
            blit_color(im, "sfont", i*cell+(cell-tw)//2, y, s, 1)
        else:
            blit(im, "sfont", i*cell+(cell-tw)//2, y, s)
    return im

def face5(w, h):
    im = frame(w, h)
    d = ImageDraw.Draw(im)
    div_bot = h - 24
    big = 3 if (w >= 5*54+12 and div_bot >= 72) else 1
    bh = 66 if big == 3 else 50
    cy = max(4, (div_bot - bh)//2)
    center(im, "font66" if big == 3 else "font50", cy, "12:34")
    d.line([10, div_bot, w-11, div_bot], fill=0)
    center(im, "sfont", div_bot+4, "CN 13/12 · 25/11 · 27°C · 3.05V")
    return im

def face6(w, h):
    im = frame(w, h)
    d = ImageDraw.Draw(im)
    d.rectangle([0, 0, w-1, 16], fill=0)
    blit_color(im, "sfont", 6, 1, "GHI CHÚ", 1)
    rt = "12:34 · 27°C · 3.05V"
    blit_color(im, "sfont", w-6-width("sfont", rt), 1, rt, 1)
    ny = 20
    lines = max(1, min(6, (h-ny)//16))
    for i, ln in enumerate(wrap("sfont", "Mua cà phê, kiểm tra đồng hồ e-ink lúc 8 giờ tối và chuẩn bị đồ đi làm sáng mai.", w-12)[:lines]):
        blit(im, "sfont", 6, ny + i*16, ln)
    return im

def draw_progress_bar(im, x, y, w, h, val, maxv):
    d = ImageDraw.Draw(im)
    round_rect(im, x, y, x+w-1, y+h-1, 0)
    fill = int(((w - 4) * val) // max(1, maxv))
    if fill > 0:
        d.rectangle([x+2, y+2, x+2+fill-1, y+h-3], fill=0)

def face7(w, h):
    im = frame(w, h)
    d = ImageDraw.Draw(im)
    d.rectangle([0, 0, w-1, 16], fill=0)
    blit_color(im, "sfont", 6, 1, "ĐẾM NGƯỢC", 1)
    rt = "12:34 · 3.05V"
    blit_color(im, "sfont", w-6-width("sfont", rt), 1, rt, 1)
    center(im, "font50", 20, "18:00")
    draw_progress_bar(im, 12, 74, w-24, 9, 7, 25)
    center(im, "sfont", h-16, "Đang chạy · 18/25 phút")
    return im

def face8(w, h):
    im = frame(w, h)
    d = ImageDraw.Draw(im)
    d.rectangle([0, 0, w-1, 16], fill=0)
    blit_color(im, "sfont", 6, 1, "TIẾN ĐỘ", 1)
    blit_color(im, "sfont", w-6-width("sfont", "12:34"), 1, "12:34", 1)
    bx, bw = 56, w - 56 - 44
    blit(im, "sfont", 6, 22, "Ngày")
    draw_progress_bar(im, bx, 24, bw, 9, 754, 1440)
    t1 = "52%"
    blit(im, "sfont", w-6-width("sfont", t1), 22, t1)
    blit(im, "sfont", 6, 40, "Tháng")
    draw_progress_bar(im, bx, 42, bw, 9, 13, 31)
    t2 = "13/31"
    blit(im, "sfont", w-6-width("sfont", t2), 40, t2)
    blit(im, "sfont", 6, 58, "Năm")
    draw_progress_bar(im, bx, 60, bw, 9, 347, 365)
    t3 = "347/365"
    blit(im, "sfont", w-6-width("sfont", t3), 58, t3)
    d.line([6, h-22, w-7, h-22], fill=0)
    center(im, "sfont", h-17, "Pin 3.05V · 27°C · Fix 0s")
    return im

def face9(w, h):
    im = frame(w, h)
    d = ImageDraw.Draw(im)
    d.rectangle([0, 0, w-1, 16], fill=0)
    blit_color(im, "sfont", 6, 1, "GIỜ KÉP", 1)
    rt = "27°C · 3.05V"
    blit_color(im, "sfont", w-6-width("sfont", rt), 1, rt, 1)
    cw = (w - 18) // 2
    lx1, lx2 = 6, 6 + cw - 1
    rx1, rx2 = lx2 + 6, lx2 + 6 + cw - 1
    round_rect(im, lx1, 22, lx2, h-5, 0)
    round_box(im, lx1, 22, lx2, 36, 0)
    blit_color(im, "sfont", lx1+(cw-width("sfont", "VIỆT NAM"))//2, 22, "VIỆT NAM", 1)
    blit(im, "sfontm", lx1+(cw-width("sfontm", "12:34"))//2, 43, "12:34")
    blit(im, "sfont", lx1+(cw-width("sfont", "13/12/2026"))//2, h-22, "13/12/2026")
    round_rect(im, rx1, 22, rx2, h-5, 0)
    round_box(im, rx1, 22, rx2, 36, 0)
    blit_color(im, "sfont", rx1+(cw-width("sfont", "TOKYO"))//2, 22, "TOKYO", 1)
    blit(im, "sfontm", rx1+(cw-width("sfontm", "14:34"))//2, 43, "14:34")
    blit(im, "sfont", rx1+(cw-width("sfont", "Hôm nay (+2h)"))//2, h-22, "Hôm nay (+2h)")
    return im

for w, h in ((250, 128), (212, 104), (296, 128)):
    for n, f in ((0, face0), (1, face1), (3, face3), (4, face4), (5, face5), (6, face6), (7, face7), (8, face8), (9, face9)):
        im = f(w, h, "Chủ Nhật 13/12/2026") if n in (0, 1) else f(w, h)
        im.resize((w*3, h*3), Image.NEAREST).save(os.path.join(HERE, f"preview_face{n}_{w}x{h}.png"))
print("done")

