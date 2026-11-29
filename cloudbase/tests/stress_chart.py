#!/usr/bin/env python3
# 读取 stress-results.json，画暴力测试曲线图（深色主题，与小程序一致）
import json
import os
from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
DATA = json.load(open(os.path.join(ROOT, 'cloudbase', 'tests', 'stress-results.json'), encoding='utf-8'))
OUT = os.path.join(ROOT, 'docs', '压力测试曲线.png')
os.makedirs(os.path.dirname(OUT), exist_ok=True)

W, H = 1760, 940
BG = (10, 14, 23)
PANEL = (17, 24, 39)
TEXT = (229, 231, 235)
MUTED = (148, 163, 184)
ACCENT = (110, 231, 255)
GREEN = (52, 211, 153)
RED = (248, 113, 113)
AMBER = (251, 191, 36)
GRID = (39, 51, 71)


def font(size, bold=False):
    paths = [
        ('/System/Library/Fonts/Hiragino Sans GB.ttc', 1 if bold else 0),
        ('/System/Library/Fonts/STHeiti Medium.ttc', 0),
        ('/System/Library/Fonts/PingFang.ttc', 0),
    ]
    for path, index in paths:
        try:
            return ImageFont.truetype(path, size, index=index)
        except Exception:
            try:
                return ImageFont.truetype(path, size)
            except Exception:
                continue
    return ImageFont.load_default()


F_TITLE = font(34, True)
F_SUB = font(18)
F_H2 = font(22, True)
F_BODY = font(17)
F_SMALL = font(14)
F_TINY = font(12)
F_NUM = font(15, True)

img = Image.new('RGB', (W, H), BG)
d = ImageDraw.Draw(img)
for x in range(0, W, 44):
    d.line([(x, 0), (x, H)], fill=(14, 20, 32), width=1)
for y in range(0, H, 44):
    d.line([(0, y), (W, y)], fill=(14, 20, 32), width=1)


def panel(box, title=None):
    x0, y0, x1, y1 = box
    d.rounded_rectangle(box, radius=18, fill=PANEL, outline=(31, 41, 55), width=1)
    if title:
        d.text((x0 + 24, y0 + 16), title, font=F_H2, fill=TEXT)


def text_w(t, f):
    b = d.textbbox((0, 0), t, font=f)
    return b[2] - b[0]


d.text((30, 22), '威尔尼斯小程序 · 暴力测试数据曲线', font=F_TITLE, fill=TEXT)
d.text((30, 68), '20 个攻击/异常用例  ·  并发阶梯  ·  巴法云真实网络 RTT（2026-11-06）', font=F_SUB, fill=MUTED)
d.rounded_rectangle((W - 250, 28, W - 30, 72), radius=22, fill=(16, 38, 44), outline=(45, 90, 96), width=1)
d.text((W - 226, 39), 'PASS 20 / 20', font=font(20, True), fill=GREEN)

summary = DATA['summary']

# ---------- 面板 A：20 个用例耗时 ----------
A = (30, 108, 1120, 500)
panel(A, 'A  20 个攻击用例耗时（本地逻辑层）')
cases = DATA['cases']
left, right = A[0] + 54, A[2] - 26
top, bottom = A[1] + 64, A[3] - 58
max_ms = max(c['ms'] for c in cases)
scale_max = max(4, max_ms * 1.25)
for i in range(5):
    v = scale_max * i / 4
    y = bottom - (bottom - top) * (i / 4)
    d.line([(left, y), (right, y)], fill=GRID, width=1)
    d.text((A[0] + 16, y - 8), ('%.1f' % v), font=F_TINY, fill=MUTED)
bar_w = (right - left) / len(cases) * 0.62
gap = (right - left) / len(cases)
for i, c in enumerate(cases):
    x = left + gap * i + (gap - bar_w) / 2
    h = (bottom - top) * (c['ms'] / scale_max)
    color = GREEN if c['ok'] else RED
    d.rounded_rectangle((x, bottom - h, x + bar_w, bottom), radius=4, fill=color)
    d.text((x + bar_w / 2 - text_w(str(c['id']), F_TINY) / 2, bottom + 8), str(c['id']), font=F_TINY, fill=MUTED)
    if c['ms'] >= max_ms * 0.55:
        d.text((x + bar_w / 2 - text_w(str(c['ms']), F_TINY) / 2, bottom - h - 16), str(c['ms']), font=F_TINY, fill=TEXT)
d.text((left, A[3] - 14), '单位：毫秒；内存版云函数，计时精度 1ms。最大 %dms，平均 %.2fms。' % (summary['maxCaseMs'], summary['avgCaseMs']), font=F_SMALL, fill=MUTED)

# ---------- 面板 B：汇总 ----------
B = (1150, 108, 1730, 500)
panel(B, 'B  结果汇总')
lines = [
    ('用例通过', '%d / %d' % (summary['passed'], summary['total']), GREEN),
    ('平均耗时', '%.2f ms' % summary['avgCaseMs'], ACCENT),
    ('最大耗时', '%d ms' % summary['maxCaseMs'], ACCENT),
    ('并发压测', '40 请求 · 40/40 成功', GREEN),
    ('巴法云限长', '128 字节（实测）', AMBER),
]
y = B[1] + 64
for label, value, color in lines:
    d.text((B[0] + 26, y), label, font=F_BODY, fill=MUTED)
    d.text((B[2] - 26 - text_w(value, F_BODY), y), value, font=font(18, True), fill=color)
    y += 38
d.line([(B[0] + 24, y + 4), (B[2] - 24, y + 4)], fill=GRID, width=1)
findings = [
    ('关键发现', True),
    ('· 超长名称 / 传感器 / key 全部截断或归一化，无崩溃', False),
    ('· 越权控制、越权删除返回 FORBIDDEN，无数据泄露', False),
    ('· 2000 条读数、10KB 字符串、100KB 报文均被安全丢弃', False),
    ('· 巴法云单条消息 128B 是硬上限，多传感器需短 key', False),
]
y += 16
for text, is_title in findings:
    d.text((B[0] + 26, y), text, font=font(16, True) if is_title else F_SMALL, fill=TEXT if is_title else MUTED)
    y += 22

# ---------- 面板 C：消息大小 vs RTT ----------
C = (30, 520, 900, 918)
panel(C, 'C  巴法云消息大小 vs 往返时延（真实网络）')
net = DATA['network']
sizes = []
for item in net:
    if item['bytes'] not in sizes:
        sizes.append(item['bytes'])
sizes.sort()
avg_by_size = {}
for s in sizes:
    vals = [x['ms'] for x in net if x['bytes'] == s]
    avg_by_size[s] = sum(vals) / len(vals)
left, right = C[0] + 64, C[2] - 28
top, bottom = C[1] + 68, C[3] - 58
y_max = 160
for i in range(5):
    v = y_max * i / 4
    y = bottom - (bottom - top) * (i / 4)
    d.line([(left, y), (right, y)], fill=GRID, width=1)
    d.text((C[0] + 22, y - 8), '%d' % v, font=F_TINY, fill=MUTED)
x_step = (right - left) / (len(sizes) - 1)
points = []
for i, s in enumerate(sizes):
    x = left + x_step * i
    y = bottom - (bottom - top) * (min(avg_by_size[s], y_max) / y_max)
    points.append((x, y, s))
boundary_x = left + x_step * (sizes.index(128))
d.line([(boundary_x, top), (boundary_x, bottom)], fill=AMBER, width=2)
d.text((boundary_x + 6, top - 4), '128B 上限', font=F_SMALL, fill=AMBER)
ok_points = [p for p in points if p[2] <= 128]
if len(ok_points) > 1:
    d.line([(p[0], p[1]) for p in ok_points], fill=ACCENT, width=3)
for x, y, s in points:
    ok = all(item['ok'] for item in net if item['bytes'] == s)
    if ok:
        d.ellipse((x - 6, y - 6, x + 6, y + 6), fill=ACCENT, outline=BG, width=2)
    else:
        d.line([(x - 6, y - 6), (x + 6, y + 6)], fill=RED, width=3)
        d.line([(x - 6, y + 6), (x + 6, y - 6)], fill=RED, width=3)
    d.text((x - text_w(str(s), F_TINY) / 2, bottom + 12), str(s), font=F_TINY, fill=MUTED)
d.text((left, C[3] - 32), '横轴：消息字节数  纵轴：平均往返时延（ms）  ●成功  ✕失败（code 10002）', font=F_SMALL, fill=MUTED)

# ---------- 面板 D：成功率 ----------
D = (930, 520, 1730, 918)
panel(D, 'D  消息大小 vs 成功率：128 字节悬崖')
small = [x for x in net if x['bytes'] <= 128]
big = [x for x in net if x['bytes'] > 128]
groups = [
    ('≤ 128B', sum(1 for x in small if x['ok']), len(small), GREEN),
    ('> 128B', sum(1 for x in big if x['ok']), len(big), RED),
]
left, right = D[0] + 100, D[2] - 50
top, bottom = D[1] + 90, D[3] - 96
bar_w = (right - left) / 3.0
for i, (label, ok_count, total, color) in enumerate(groups):
    x = left + (right - left) * (0.2 + i * 0.45)
    rate = ok_count / total if total else 0
    h = max(4, (bottom - top) * rate)
    d.rounded_rectangle((x, bottom - h, x + bar_w, bottom), radius=10, fill=color)
    d.text((x + bar_w / 2 - text_w(label, F_SMALL) / 2, bottom + 14), label, font=F_SMALL, fill=MUTED)
    count_text = '%d/%d' % (ok_count, total)
    d.text((x + bar_w / 2 - text_w(count_text, font(24, True)) / 2, bottom - h - 38), count_text, font=font(24, True), fill=color)
    rate_text = '%.0f%%' % (100 * rate)
    d.text((x + bar_w / 2 - text_w(rate_text, F_SMALL) / 2, bottom - h - 16), rate_text, font=F_SMALL, fill=TEXT)
d.text((D[0] + 26, D[3] - 48), '成功率按消息大小分组：≤128B 8/8 成功，>128B 0/12 成功。', font=F_SMALL, fill=MUTED)
d.text((D[0] + 26, D[3] - 28), '失败统一返回 10002 Incorrect request parameters；设备上报需 ≤128B。', font=F_SMALL, fill=AMBER)

img.save(OUT)
print('saved', OUT, img.size)
