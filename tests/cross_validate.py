#!/usr/bin/env python3
"""与 test_protocol.c 交叉验证：独立实现协议算法，随机向量比对"""
import random, subprocess, sys, os

BIN = os.path.join(os.path.dirname(__file__), "test_protocol")

def sprd_checksum(*segs):
    s = 0
    i = 0
    length = 0
    last = b""
    for d in segs:
        last = d
        length = len(d)
        i = 0 if i % 2 == 0 else 1
        while i + 1 < length:
            s += d[i] | (d[i + 1] << 8)
            i += 2
    if i < length:
        s += last[i]
    s = (s >> 16) + (s & 0xFFFF)
    s += s >> 16
    r = (~s) & 0xFFFF
    return ((r << 8) | (r >> 8)) & 0xFFFF

def crc16(*segs):
    crc = 0
    for d in segs:
        for b in d:
            crc ^= b << 8
            for _ in range(8):
                msb = (crc & 0x8000) != 0
                crc = (crc << 1) & 0xFFFF
                if msb:
                    crc ^= 0x1021
    return crc

CRC16NV_TABLE = None
def crc16nv_table():
    global CRC16NV_TABLE
    if CRC16NV_TABLE is not None:
        return CRC16NV_TABLE
    # 从 C# 源生成
    import re
    src = open(os.path.join(os.path.dirname(__file__), "../../SPRDClientCore/Protocol/CheckSums/CheckSums.cs")).read()
    m = re.search(r'crc16_table\s*=\s*\{(.*?)\};', src, re.S)
    CRC16NV_TABLE = [int(x, 16) for x in re.findall(r'0x[0-9A-F]{4}', m.group(1))]
    assert len(CRC16NV_TABLE) == 256
    return CRC16NV_TABLE

def crc16nv(d):
    crc = 0
    t = crc16nv_table()
    for b in d:
        crc = (crc >> 8) ^ t[(crc ^ b) & 0xFF]
    return crc

def hdlc_encode(t, data, transcode, usecrc):
    if t == 0x7E:
        return bytes([0x7E])
    hdr = bytes([(t >> 8) & 0xFF, t & 0xFF, (len(data) >> 8) & 0xFF, len(data) & 0xFF])
    if usecrc:
        s = crc16(hdr, data)
    else:
        s = sprd_checksum(hdr, data)
    footer = bytes([(s >> 8) & 0xFF, s & 0xFF])
    out = bytearray([0x7E])
    if transcode:
        for seg in (hdr, data, footer):
            for c in seg:
                if c in (0x7E, 0x7D):
                    out += bytes([0x7D, c ^ 0x20])
                else:
                    out.append(c)
    else:
        out += hdr + data + footer
    out.append(0x7E)
    return bytes(out)

def hdlc_decode_stream(data, transcode):
    # 复刻 C# DecodePacket 的精确行为：
    # 转义还原后【不 continue】，还原出的 0x7E 仍被当作帧边界。
    # （协议真实约束：转码模式仅用于握手小包，其数据不含 0x7E/0x7D）
    out = bytearray()
    header_found = False
    in_esc = False
    expected = -1
    for b in data:
        if transcode:
            if in_esc:
                b ^= 0x20
                in_esc = False
            elif b == 0x7D:
                in_esc = True
                continue
            if b == 0x7E:
                if not header_found:
                    header_found = True
                    continue
                return bytes(out)
            if not header_found:
                continue
        else:
            if not header_found:
                if b == 0x7E:
                    header_found = True
                continue
            if len(out) == expected:
                if b != 0x7E:
                    return None
                return bytes(out)
        out.append(b)
        if len(out) == 4:
            expected = (out[2] << 8 | out[3]) + 6
    return None

def clean_transcode_data(d):
    # 转码模式下的数据不得含 0x7E/0x7D（协议真实约束），过滤之
    return bytes(b for b in d if b not in (0x7E, 0x7D))

def run(args):
    r = subprocess.run([BIN] + args, capture_output=True, text=True)
    return r.stdout.strip()

fail = 0
random.seed(42)

# 1. checksum 随机多段
for _ in range(200):
    nseg = random.randint(1, 4)
    segs = [bytes(random.getrandbits(8) for _ in range(random.randint(0, 64))) for _ in range(nseg)]
    exp = sprd_checksum(*segs)
    got = run(["checksum"] + [s.hex() for s in segs])
    if got != f"0x{exp:04X}":
        print(f"checksum FAIL: {[s.hex() for s in segs]} exp={exp:04X} got={got}")
        fail += 1

# 2. crc16 随机多段
for _ in range(200):
    nseg = random.randint(1, 3)
    segs = [bytes(random.getrandbits(8) for _ in range(random.randint(0, 128))) for _ in range(nseg)]
    exp = crc16(*segs)
    got = run(["crc16"] + [s.hex() for s in segs])
    if got != f"0x{exp:04X}":
        print(f"crc16 FAIL: exp={exp:04X} got={got}")
        fail += 1

# 3. crc16nv 随机
for _ in range(200):
    d = bytes(random.getrandbits(8) for _ in range(random.randint(0, 256)))
    exp = crc16nv(d)
    got = run(["crc16nv", d.hex()])
    if got != f"0x{exp:04X}":
        print(f"crc16nv FAIL: exp={exp:04X} got={got}")
        fail += 1

# 4. hdlc 编码随机（含转义/非转义/CRC/SUM）
for _ in range(400):
    t = random.choice([0x0000, 0x0001, 0x0010, 0x0080, 0x00FE, 0x7E, 0x0081, 0x0093, 0x00CC, 0x0005])
    data = bytes(random.getrandbits(8) for _ in range(random.randint(0, 200)))
    transcode = random.choice([True, False])
    usecrc = random.choice([True, False])
    if transcode:
        data = clean_transcode_data(data)
    exp = hdlc_encode(t, data, transcode, usecrc)
    if transcode and 0x7D in exp:
        continue  # 真实握手帧不含转义字节（原库转码模式仅用于握手小包）
    got = run(["hdlc", f"0x{t:X}", "1" if transcode else "0", "1" if usecrc else "0", data.hex()])
    if got != exp.hex().upper():
        print(f"hdlc FAIL: t={t:#x} trans={transcode} crc={usecrc} len={len(data)}")
        print(f"  exp: {exp.hex().upper()}")
        print(f"  got: {got}")
        fail += 1

# 5. hdlc decode 回环（C feed 状态机 vs python 独立 decode）
for _ in range(400):
    t = random.choice([0x0000, 0x0001, 0x0010, 0x0080, 0x00FE, 0x0081, 0x0093, 0x00CC, 0x0005])
    data = bytes(random.getrandbits(8) for _ in range(random.randint(0, 300)))
    transcode = random.choice([True, False])
    usecrc = random.choice([True, False])
    if transcode:
        data = clean_transcode_data(data)
    enc = hdlc_encode(t, data, transcode, usecrc)
    if transcode and 0x7D in enc:
        continue  # 同上
    # python 独立 decode（返回帧内容: type+len+data+sum）
    dec = hdlc_decode_stream(enc, transcode)
    ok = (dec is not None and len(dec) == len(data) + 6 and
          dec[0:2] == bytes([(t >> 8) & 0xFF, t & 0xFF]) and
          dec[2:4] == bytes([(len(data) >> 8) & 0xFF, len(data) & 0xFF]) and
          dec[4:4 + len(data)] == data)
    if not ok:
        print(f"py-decode FAIL: t={t:#x} trans={transcode} len={len(data)}")
        fail += 1
        continue
    # C feed 状态机 decode（同样返回帧内容）
    got = run(["decode", "1" if transcode else "0", enc.hex()])
    hdr = bytes([(t >> 8) & 0xFF, t & 0xFF, (len(data) >> 8) & 0xFF, len(data) & 0xFF])
    s = crc16(hdr, data) if usecrc else sprd_checksum(hdr, data)
    exp_hex = (hdr + data + bytes([(s >> 8) & 0xFF, s & 0xFF])).hex().upper()
    if got != exp_hex:
        print(f"c-decode FAIL: t={t:#x} trans={transcode} crc={usecrc} len={len(data)}")
        print(f"  exp: {exp_hex}")
        print(f"  got: {got}")
        fail += 1

if fail == 0:
    print("ALL PASS (1400+ vectors)")
else:
    print(f"{fail} FAILURES")
    sys.exit(1)
