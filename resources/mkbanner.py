from PIL import Image, ImageDraw, ImageFont
import os
import random

os.chdir(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))

W, H = 256, 128
img = Image.new("RGB", (W, H), (18, 18, 24))
d = ImageDraw.Draw(img)
# subtle vertical gradient
for y in range(H):
    t = y / (H - 1)
    d.line([(0, y), (W, y)], fill=(int(18 + 12 * t), int(18 + 12 * t), int(24 + 14 * t)))

# browser window graphic, left side
x0, y0, x1, y1 = 14, 26, 110, 102
d.rounded_rectangle([x0, y0, x1, y1], radius=8, fill=(14, 14, 20), outline=(70, 70, 90), width=3)
d.rounded_rectangle([x0, y0, x1, y0 + 20], radius=8, fill=(45, 45, 58))
d.rectangle([x0, y0 + 12, x1, y0 + 20], fill=(45, 45, 58))
for i, c in enumerate([(255, 95, 86), (255, 189, 46), (39, 201, 63)]):
    d.ellipse([x0 + 8 + i * 14, y0 + 6, x0 + 16 + i * 14, y0 + 14], fill=c)
# text lines inside the window
random.seed(7)
yy = y0 + 28
while yy < y1 - 8:
    lw = random.randint(30, x1 - x0 - 20)
    if yy > y0 + 60:
        lw = random.randint(15, 40)
    d.rectangle([x0 + 10, yy, x0 + 10 + lw, yy + 4], fill=(150, 150, 165))
    yy += 10

# pixel-style title, right side, auto-scaled to fit x=126..250
font = ImageFont.load_default()


def ptext(pos, s, fill, max_w, max_scale=4):
    w1 = int(font.getlength(s)) + 1
    scale = min(max_scale, max(1, max_w // w1))
    t = Image.new("RGB", (w1 + 2, 20), (0, 0, 0))
    td = ImageDraw.Draw(t)
    td.text((1, 0), s, font=font, fill=(255, 255, 255))
    bbox = t.getbbox()
    t = t.crop(bbox)
    t = t.resize((t.width * scale, t.height * scale), Image.NEAREST)
    mask = t.convert("L")
    assert pos[0] + t.width <= 256, (s, t.size)
    img.paste(Image.new("RGB", t.size, fill), (pos[0], pos[1]), mask)
    return t.size


ptext((126, 30), "BROWSER", (245, 245, 250), 124)
ptext((126, 66), "3DS", (120, 200, 255), 124)
img.save("resources/banner.png")
print("saved", img.size)

# 1 second of silence: the Home Menu plays a tune when the tile is
# picked, and bannertool wants an audio file. 44100 Hz stereo 16-bit.
import wave
with wave.open("resources/banner.wav", "wb") as w:
    w.setnchannels(2)
    w.setsampwidth(2)
    w.setframerate(44100)
    w.writeframes(b"\0" * 44100 * 2 * 2 * 1)
print("saved banner.wav")
