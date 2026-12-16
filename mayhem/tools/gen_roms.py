#!/usr/bin/env python3
"""Generates the self-written test/seed ROMs used by the cen64 harnesses.

No Nintendo code is involved. A cart image is: a 0x40-byte header, a
"boot code" area 0x40..0x1000 that is zero except for 4 bytes chosen so its
CRC32 equals the NUS-6102 CIC checksum cen64 expects (si/cic.c), and our own
MIPS program at 0x1000, which the stub PIF ROM (mayhem/harness/pif_stub.h)
jumps to. Programs print through the IS Viewer at 0x13FF0000
(pi/is_viewer.c): words at +0x20, then the length at +0x14.

Usage: gen_roms.py <outdir> [tpak_cart.h]   (cart images *.z64, PIF images pif_*.rom)
"""

import os
import struct
import sys
import zlib

CRC_NUS_6102 = 0x90BB6CB5

R = {
    "zero": 0, "at": 1, "v0": 2, "v1": 3, "a0": 4, "a1": 5, "a2": 6, "a3": 7,
    "t0": 8, "t1": 9, "t2": 10, "t3": 11, "t4": 12, "t5": 13, "t6": 14, "t7": 15,
    "s0": 16, "s1": 17,
}


def r(op_funct, rs=0, rt=0, rd=0, sa=0):
    return (R[rs] if isinstance(rs, str) else rs) << 21 | (R[rt] if isinstance(rt, str) else rt) << 16 | \
        (R[rd] if isinstance(rd, str) else rd) << 11 | sa << 6 | op_funct


def i(op, rs, rt, imm):
    return op << 26 | R[rs] << 21 | R[rt] << 16 | (imm & 0xFFFF)


def lui(rt, imm): return i(0x0F, "zero", rt, imm)
def ori(rt, rs, imm): return i(0x0D, rs, rt, imm)
def addiu(rt, rs, imm): return i(0x09, rs, rt, imm)
def andi(rt, rs, imm): return i(0x0C, rs, rt, imm)
def sltiu(rt, rs, imm): return i(0x0B, rs, rt, imm)
def sw(rt, off, base): return i(0x2B, base, rt, off)
def lw(rt, off, base): return i(0x23, base, rt, off)
def bne(rs, rt, off): return i(0x05, rs, rt, off)
def beq(rs, rt, off): return i(0x04, rs, rt, off)
def addu(rd, rs, rt): return r(0x21, rs, rt, rd)
def subu(rd, rs, rt): return r(0x23, rs, rt, rd)
def or_(rd, rs, rt): return r(0x25, rs, rt, rd)
def sll(rd, rt, sa): return r(0x00, 0, rt, rd, sa)
def srl(rd, rt, sa): return r(0x02, 0, rt, rd, sa)
NOP = 0


def li(reg, val):
    return [lui(reg, val >> 16), ori(reg, reg, val & 0xFFFF)]


def is_print_words(text):
    """t0 must hold 0xB3FF0000. Prints text (<= 0xFDF bytes)."""
    raw = text.encode()
    pad = raw + b"\0" * (-len(raw) % 4)
    code = []
    for k in range(0, len(pad), 4):
        code += li("t1", struct.unpack(">I", pad[k:k + 4])[0])
        code.append(sw("t1", 0x20 + k, "t0"))
    code += [ori("t1", "zero", len(raw)), sw("t1", 0x14, "t0")]
    return code


def hex_nibbles(src, dst):
    """Packs 4 hex digits of the top nibbles of src (consumed) into dst."""
    code = [ori(dst, "zero", 0)]
    for _ in range(4):
        code += [
            srl("t3", src, 28), sll(src, src, 4),
            sltiu("t4", "t3", 10),          # t4 = digit < 10
            addiu("t3", "t3", ord("0") + 7),
            sll("t5", "t4", 3), subu("t3", "t3", "t5"), addu("t3", "t3", "t4"),
            sll(dst, dst, 8), or_(dst, dst, "t3"),
        ]
    return code


def halt():
    return [beq("zero", "zero", -1), NOP]


def prog_hello():
    return li("t0", 0xB3FF0000) + is_print_words("HELLO CEN64\n") + halt()


def prog_sum():
    # t2 = 1 + 2 + ... + 100, printed as "SUM=%08X\n".
    code = li("t0", 0xB3FF0000)
    code += [ori("t2", "zero", 0), ori("t1", "zero", 100)]
    code += [addu("t2", "t2", "t1"), addiu("t1", "t1", -1), bne("t1", "zero", -3), NOP]
    code += li("t6", struct.unpack(">I", b"SUM=")[0]) + [sw("t6", 0x20, "t0")]
    code += hex_nibbles("t2", "t6") + [sw("t6", 0x24, "t0")]
    code += hex_nibbles("t2", "t6") + [sw("t6", 0x28, "t0")]
    code += li("t6", 0x0A000000) + [sw("t6", 0x2C, "t0")]
    code += [ori("t1", "zero", 13), sw("t1", 0x14, "t0")]
    return code + halt()


def prog_pi_dma():
    # DMA 0x100 bytes of cart (0x10000000) to RDRAM 0, read back the word at
    # RDRAM 0 (the cart header magic), print it as "PI=%08X\n".
    code = li("t0", 0xB3FF0000) + li("s0", 0xA4600000)
    code += [sw("zero", 0x00, "s0")]                       # PI_DRAM_ADDR = 0
    code += li("t1", 0x10000000) + [sw("t1", 0x04, "s0")]  # PI_CART_ADDR
    code += [ori("t1", "zero", 0xFF), sw("t1", 0x0C, "s0")]  # PI_WR_LEN
    # wait while PI_STATUS busy (bits 0-1)
    code += [lw("t1", 0x10, "s0"), andi("t1", "t1", 3), bne("t1", "zero", -3), NOP]
    code += li("s1", 0xA0000000) + [lw("t2", 0, "s1")]
    code += li("t6", struct.unpack(">I", b"PI=\0")[0])
    # "PI=" + 8 hex digits + "\n" = 12 bytes; shift into place word-wise
    code += hex_nibbles("t2", "t7") + hex_nibbles("t2", "a0")
    # words: "PI=" d0 | d1 d2 d3 d4 | d5 d6 d7 \n
    code += [srl("t3", "t7", 24), or_("t6", "t6", "t3"), sw("t6", 0x20, "t0"),
             sll("t3", "t7", 8), srl("t4", "a0", 24), or_("t3", "t3", "t4"), sw("t3", 0x24, "t0"),
             sll("t3", "a0", 8), ori("t3", "t3", 0x0A), sw("t3", 0x28, "t0"),
             ori("t1", "zero", 12), sw("t1", 0x14, "t0")]
    return code + halt()


def prog_si_dma():
    # SI DMA PIF RAM -> RDRAM and back, then a controller status command.
    code = li("s0", 0xA4800000)
    code += [sw("zero", 0x00, "s0"), li("t1", 0x1FC007C0)[0], li("t1", 0x1FC007C0)[1],
             sw("t1", 0x04, "s0")]                      # SI_PIF_ADDR_RD64B
    code += [lw("t1", 0x18, "s0"), andi("t1", "t1", 3), bne("t1", "zero", -3), NOP]
    code += [sw("zero", 0x00, "s0"), li("t1", 0x1FC007C0)[0], li("t1", 0x1FC007C0)[1],
             sw("t1", 0x10, "s0")]                      # SI_PIF_ADDR_WR64B
    code += li("t0", 0xB3FF0000) + is_print_words("SI OK\n")
    return code + halt()


def joybus_block(cmd, addr, data=None):
    """One 64-byte PIF RAM image holding a single channel-0 pak command."""
    blk = bytearray(64)
    if cmd == 0x03:   # pak write: send 35 (cmd, addr, 32 data), receive 1
        payload = bytes([0x23, 0x01, 0x03, addr >> 8, addr & 0xFF]) + bytes([data]) * 32 + b"\0"
    else:             # pak read: send 3 (cmd, addr), receive 33
        payload = bytes([0x03, 0x21, 0x02, addr >> 8, addr & 0xFF]) + b"\0" * 33
    blk[:len(payload)] = payload
    blk[len(payload)] = 0xFE
    blk[0x3F] = 0x01
    return bytes(blk)


def tpak_blocks():
    """Transfer pak session: power on, then GB reads/writes across the MBC
    registers, ROM banks and external RAM banks (via tpak bank 0..3)."""
    blocks = [joybus_block(0x03, 0x8000, 0x84), joybus_block(0x03, 0xB000, 0x01),
              joybus_block(0x02, 0xB000), joybus_block(0x02, 0x8000)]
    cur = [None]

    def bank(b):
        if cur[0] != b:
            blocks.append(joybus_block(0x03, 0xA000, b))
            cur[0] = b

    def gbw(a, v):
        bank(a >> 14)
        blocks.append(joybus_block(0x03, 0xC000 + (a & 0x3FFF), v))

    def gbr(a):
        bank(a >> 14)
        blocks.append(joybus_block(0x02, 0xC000 + (a & 0x3FFF)))

    gbr(0x0100); gbr(0x0140)
    gbw(0x0000, 0x0A)
    for k in (1, 2, 3, 5, 0x10, 0x20, 0x7F, 0xFF):
        gbw(0x2000, k); gbr(0x4000); gbr(0x7FE0)
    gbw(0x3000, 1); gbr(0x4000); gbw(0x3000, 0)
    gbw(0x6000, 1); gbw(0x4000, 1); gbr(0x4000)
    for r in (0, 1, 3, 8, 0x0F):
        gbw(0x4000, r); gbr(0xA000); gbw(0xA000, 0x55); gbr(0xBFE0)
    gbw(0x6000, 0); gbw(0x6000, 1); gbw(0x4000, 0x08); gbr(0xA000)
    gbw(0x0000, 0x00); gbr(0xA000)
    blocks.append(joybus_block(0x03, 0x8000, 0xFE))
    return blocks


def prog_dd():
    """64DD IPL program (runs at 0xA6000000): reset the ASIC, then for a few
    tracks seek-read and run the buffer manager over a whole block, pulling
    each sector out of the DS buffer by PI DMA. Prints "DD OK"."""
    code = li("t0", 0xB3FF0000) + li("s0", 0xA5000500) + li("s1", 0xA4600000)
    code += li("t1", 0xAAAA0000) + [sw("t1", 0x20, "s0")]          # HARD_RESET
    code += [lw("t1", 0x40, "s0"), lw("t1", 0x08, "s0")]          # ID, status
    code += li("t1", 0x00090000) + [sw("t1", 0x08, "s0")]          # CLR_RESET
    code += li("t1", 0x00080000) + [sw("t1", 0x08, "s0")]          # CLR_DSK_CHNG
    for track in (0x0000, 0x1123):
        code += li("t1", track << 16) + [sw("t1", 0x00, "s0")]   # DATA = track
        code += li("t1", 0x00010001) + [sw("t1", 0x08, "s0")]    # SEEK_READ
        code += li("t1", 0x01000000) + [sw("t1", 0x10, "s0")]    # MECHA int reset
        code += li("t1", 0x82000000) + [sw("t1", 0x10, "s0")]    # BM start, 2 blocks
        code += [ori("t5", "zero", 0x58)]
        loop = len(code)
        code += [sw("zero", 0x00, "s1")]                         # PI_DRAM_ADDR
        code += li("t1", 0x05000400) + [sw("t1", 0x04, "s1")]    # PI_CART_ADDR = DS
        code += [ori("t1", "zero", 0xFF), sw("t1", 0x0C, "s1")]  # PI_WR_LEN
        code += [lw("t1", 0x10, "s1"), andi("t1", "t1", 3), bne("t1", "zero", -3), NOP]
        code += [lw("t1", 0x08, "s0"), lw("t1", 0x1C, "s0")]
        code += [addiu("t5", "t5", -1)]
        code += [bne("t5", "zero", loop - len(code) - 1), NOP]
        code += li("t1", 0x10000000) + [sw("t1", 0x10, "s0"), sw("zero", 0x10, "s0")]  # BM reset
    code += is_print_words("DD OK\n")
    return code + halt()


TPAK_DATA_ROM = 0x2000   # cart offset of the joybus blocks


def eeprom_blocks():
    """PIF RAM images for channel 4 (EEPROM): status, write block 1, read
    blocks 0..3, then RTC status. Four empty entries skip channels 0-3."""
    out = []
    def blk(payload):
        b = bytearray(64)
        p = bytes(4) + payload
        b[:len(p)] = p
        b[len(p)] = 0xFE
        b[0x3F] = 0x01
        out.append(bytes(b))
    blk(bytes([0x01, 0x03, 0x00, 0, 0, 0]))
    blk(bytes([0x0A, 0x01, 0x05, 0x01]) + b"CEN64SAV" + b"\0")
    for k in range(4):
        blk(bytes([0x02, 0x08, 0x04, k]) + bytes(8))
    blk(bytes([0x01, 0x03, 0x06, 0, 0, 0]))
    blk(bytes([0x02, 0x09, 0x07, 0x00]) + bytes(9))
    return out


def sram_dma():
    """PI DMA RDRAM -> SRAM/FlashRAM (0x08000000) and back."""
    code = li("s0", 0xA4600000)
    for cart_addr, reg in ((0x08000000, 0x08), (0x08000000, 0x0C), (0x08000100, 0x0C)):
        code += [sw("zero", 0x00, "s0")] + li("t1", cart_addr) + [sw("t1", 0x04, "s0")]
        code += [ori("t1", "zero", 0x7F), sw("t1", reg, "s0")]
        code += [lw("t1", 0x10, "s0"), andi("t1", "t1", 3), bne("t1", "zero", -3), NOP]
    return code


def prog_tpak(nblocks, msg="TPAK DONE\n", extra=()):
    code = li("t0", 0xB3FF0000) + li("s0", 0xA4600000) + li("s1", 0xA4800000)
    # PI DMA the command blocks from cart to RDRAM 0x100000
    code += li("t1", 0x00100000) + [sw("t1", 0x00, "s0")]
    code += li("t1", 0x10000000 + TPAK_DATA_ROM) + [sw("t1", 0x04, "s0")]
    code += li("t1", nblocks * 64 - 1) + [sw("t1", 0x0C, "s0")]
    code += [lw("t1", 0x10, "s0"), andi("t1", "t1", 3), bne("t1", "zero", -3), NOP]
    # for each block: SI DMA RDRAM->PIF (runs the command), then PIF->RDRAM
    code += li("t2", 0x00100000) + [ori("t5", "zero", nblocks)]
    code += li("t6", 0x1FC007C0) + li("t7", 0x00200000)
    loop = len(code)
    code += [sw("t2", 0x00, "s1"), sw("t6", 0x10, "s1"),          # WR64B
             lw("t1", 0x18, "s1"), andi("t1", "t1", 3), bne("t1", "zero", -3), NOP,
             sw("t7", 0x00, "s1"), sw("t6", 0x04, "s1"),          # RD64B
             lw("t1", 0x18, "s1"), andi("t1", "t1", 3), bne("t1", "zero", -3), NOP,
             addiu("t2", "t2", 64), addiu("t5", "t5", -1)]
    code += [bne("t5", "zero", loop - len(code) - 1), NOP]
    code += list(extra)
    code += is_print_words(msg)
    return code + halt()


def gb_rom(cart_type, rom_code, ram_code, size):
    rom = bytearray((k * 7 + 3) & 0xFF for k in range(size))
    rom[0x134:0x144] = b"CEN64 FUZZ SEED\0"
    rom[0x147] = cart_type
    rom[0x148] = rom_code
    rom[0x149] = ram_code
    return bytes(rom)


def c_array(name, data):
    lines = ["// Generated by mayhem/tools/gen_roms.py; do not edit.",
             "static const unsigned char %s[%d] = {" % (name, len(data))]
    for k in range(0, len(data), 16):
        lines.append("  " + ", ".join("0x%02X" % b for b in data[k:k + 16]) + ",")
    lines.append("};")
    return "\n".join(lines) + "\n"


def forge_crc(region, target):
    """Sets region[-4:] so that crc32(region) == target."""
    # CRC32 forging by running the reflected CRC backwards over the last 4 bytes.
    table = []
    for n in range(256):
        c = n
        for _ in range(8):
            c = (c >> 1) ^ 0xEDB88320 if c & 1 else c >> 1
        table.append(c)
    rev = {t >> 24: k for k, t in enumerate(table)}
    state = zlib.crc32(bytes(region[:-4])) ^ 0xFFFFFFFF
    want = target ^ 0xFFFFFFFF
    idx = []
    c = want
    for _ in range(4):
        k = rev[c >> 24]
        idx.append(k)
        c = ((c ^ table[k]) << 8) & 0xFFFFFFFF
    idx.reverse()
    c = state
    out = []
    for k in idx:
        b = (c ^ k) & 0xFF
        out.append(b)
        c = (c >> 8) ^ table[(c ^ b) & 0xFF]
    region[-4:] = bytes(out)
    assert zlib.crc32(bytes(region)) == target
    return region


def cart(program, rom_id=b"ZZZ", region=b"E", size=0x2000):
    rom = bytearray(size)
    rom[0:4] = b"\x80\x37\x12\x40"
    rom[0x08:0x0C] = struct.pack(">I", 0x80001000)
    rom[0x20:0x34] = b"CEN64 FUZZ SEED".ljust(20)
    rom[0x3B:0x3E] = rom_id
    rom[0x3E:0x3F] = region
    boot = forge_crc(bytearray(0x1000 - 0x40), CRC_NUS_6102)
    rom[0x40:0x1000] = boot
    code = b"".join(struct.pack(">I", w & 0xFFFFFFFF) for w in program)
    rom[0x1000:0x1000 + len(code)] = code
    return bytes(rom)


def pif(program):
    """A PIF boot ROM image (0x7C0 bytes) whose code runs from reset at 0xBFC00000."""
    code = b"".join(struct.pack(">I", w & 0xFFFFFFFF) for w in program)
    return code.ljust(0x7C0, b"\0")


def main():
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    roms = {
        "hello.z64": cart(prog_hello()),
        "sum.z64": cart(prog_sum()),
        "pi_dma.z64": cart(prog_pi_dma()),
        "si_dma.z64": cart(prog_si_dma()),
        "pif_hello.rom": pif(prog_hello()),
        "pif_sum.rom": pif(prog_sum()),
        "pif_pi_dma.rom": pif(prog_pi_dma()),
        "pif_si_dma.rom": pif(prog_si_dma()),
        "dd_ipl.n64": b"".join(struct.pack(">I", w & 0xFFFFFFFF) for w in prog_dd()),
        "dd_hello.n64": b"".join(struct.pack(">I", w & 0xFFFFFFFF) for w in prog_hello()),
    }
    blocks = tpak_blocks()
    tp = bytearray(cart(prog_tpak(len(blocks)), size=TPAK_DATA_ROM + 64 * len(blocks)))
    tp[TPAK_DATA_ROM:] = b"".join(blocks)
    roms["tpak_cart.z64"] = bytes(tp)
    eb = eeprom_blocks()
    for rid, reg in ((b"CLB", b"E"), (b"N3D", b"J"), (b"CP2", b"J"), (b"CFZ", b"E"), (b"CDZ", b"J")):
        sv = bytearray(cart(prog_tpak(len(eb), "SAVE OK\n", sram_dma()), rom_id=rid, region=reg,
                            size=TPAK_DATA_ROM + 64 * len(eb)))
        sv[TPAK_DATA_ROM:] = b"".join(eb)
        roms["save_%s.z64" % rid.decode().lower()] = bytes(sv)
    # ROM size codes match the file sizes (code n = 2^(n+1) banks of 16 KiB).
    for t, rc, sz in ((0x00, 0, 0x8000), (0x01, 0, 0x8000), (0x03, 1, 0x10000),
                      (0x05, 0, 0x8000), (0x13, 1, 0x10000), (0x1B, 1, 0x10000)):
        roms["gb_%02x.gb" % t] = gb_rom(t, rc, 3, sz)
    for name, data in roms.items():
        with open(os.path.join(out, name), "wb") as f:
            f.write(data)
    if len(sys.argv) > 2:   # C header with the transfer pak driver cart
        with open(sys.argv[2], "w") as f:
            f.write(c_array("tpak_cart", roms["tpak_cart.z64"]))


if __name__ == "__main__":
    main()
