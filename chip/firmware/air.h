/* SPDX-License-Identifier: GPL-2.0-only */
/* What it takes to send a packet, for the transmitter (../tx/tx.c) and for the receiver that answers (stream.c): tuning, the amplifier, the
 * pieces a packet is put together from. The way onto the air follows cyw43-fun's cyw_radio.c (MIT, (c) 2026 Vladimir Smitka). */
#define LIB ((const u32 *)0x28000)	/* 8192 words */
#define PICK ((const u32 *)0x30000)	/* 1248 words of 32 bits */
/* What all packets have in common: 0 symbols before the ones above, 1 how many of those, 2 PSM step | 65536 / step - 1 << 16, 3 their SF, 4 1: the
 * chirps run downwards, 5 where the last one before them ends, in chips; from 8 on the first symbols, as the PSM wants them */
#define HEAD ((const u32 *)0x32000)
#define ROM(f, ...) ((u32 (*)(u32, ...))((f) | 1))(__VA_ARGS__)
#define MEM_ADDR R32(0x160)
#define MEM_DATA R32(0x164)
#define REPORT R16(0x4c4)
#define ASK R16(0x4c6)
#define LEAD 8000	/* cycles, 49 us: the amplifier goes on so long before a packet */
#define MAKE 5500	/* 34 us: a packet's making takes at most (it was 11, for the longest) */
#define WDOG (*(volatile u32 *)0x18000634)
#define phy_struct ((u32 *)0x36000)
#define PH ((u32)phy_struct)
#define P8(p, o) (*(u8 *)((u8 *)(p) + (o)))
#define P16(p, o) (*(u16 *)((u8 *)(p) + (o)))
#define P32(p, o) (*(u32 *)((u8 *)(p) + (o)))
static const u8 all_regs[31] = {0x62, 0x53, 0x54, 0x57, 0x58, 0x64, 0x51, 0x5c, 0x5d, 0x5a, 0x5b, 0x63, 0x56, 0x59, 0x61, 0x55,
				0x5f, 0x52, 0x4e, 0x4f, 0x4d, 0x4c, 0x4a, 0x4b, 0x48, 0x49, 0x45, 0x46, 0x18, 0x3c, 0x86};
static const u16 ratio_regs[10] = {0x657, 0x658, 0x980, 0x981, 0x984, 0x985, 0x986, 0x9b1, 0x9ae, 0x9ad};
static void spin(u32 c) { u32 t = CYC; while (CYC - t < c); }
static u32 tune(const u16 *v)	/* 1: the oscillator has locked */
{
	u32 i, t;
	for (i = 0; i < 31; i++) radio_w(all_regs[i], v[i]);
	radio_m(0x3d, 0x1000, 0); radio_m(0x71, 0x1000, 0); radio_m(0x72, 0x2000, 0);
	radio_m(0x8a, 0x100, 0x100); radio_m(0x1b, 0x700, 0); radio_m(0x51, 1, 0); spin(200); radio_m(0x51, 1, 1);
	radio_m(0xa0, 0x100, 0x100); radio_m(0x42, 0x10, 0); radio_m(0xa0, 0x200, 0x200); radio_m(0x42, 0x20, 0); spin(200);
	radio_m(0x42, 0x10, 0x10); radio_m(0x42, 0x20, 0x20); spin(200); radio_m(0x42, 0x80, 0x80); radio_m(0x42, 0x40, 0x40);
	for (t = CYC; !(radio_r(0x65) & 1) && CYC - t < 400000;);
	radio_m(0x8a, 0x100, 0);
	for (i = 0; i < 10; i++) phy_w(ratio_regs[i], v[32 + i]);
	return radio_r(0x65) & 1;
}
static void table(u32 id, u32 at, const void *from, u32 count, u32 bits) { u32 d[5] = {(u32)from, count, id, at, bits}; ROM(0x874960, PH, d); }
/* Degrees C, by cyw43-fun's scale (the firmware's own); 0.15 ms, and only between packets. The sensor is read through the way samples come in, which
 * bit 1 of 0x492 opens: without it no measurement ends, and what is read is an old one or nonsense. 999: it has not ended */
static int temperature(void)
{
	u32 a = phy_r(0x4a4), b = phy_r(0x480), c = phy_r(0x6da), m = R16(0x492); int raw;
	R16(0x492) = m | 2; phy_m(0x4d0, 0x20, 0); raw = (short)ROM(0x8738ac, PH, 1); spin(3300);
	R16(0x492) = m; phy_w(0x4a4, a); phy_w(0x480, b); phy_w(0x6da, c); return phy_r(0x4d0) & 0x20 ? 999 : (26127 - 161 * raw + 128) >> 8;
}
#define WATCH 17000	/* 0.5 s of its about 34 kHz */
#define BAND(v) ((v)[15] >= 2398 && (v)[15] <= 2480)
/* The firmware's own control of the power has the last word on gain and corrections. As the ROM's 0x87358c(phy, 0) switches it off */
static void power_control_off(void)
{
	phy_m(0x6da, 0x40, 0); phy_m(0x6a3, 0x10, 0x10); phy_m(0x637, 0x3000, 0); phy_m(0x4d0, 4, 0); phy_m(0x478, 3, 0); phy_w(0x46e, 0); phy_w(0x4a4, 0);
}
static void fixes(u32 carrier, u32 iq)	/* bit 31 of each: use it. carrier: i << 8 | q; iq: a | b << 16, 10 bits each */
{
	u16 v[2] = {iq & 0x3ff, (iq >> 16) & 0x3ff}; u32 c = carrier & 0xffff;
	phy_m(0x9a5, 2, 2);	/* off since the last play_on(): the tables would not take it */
	if (carrier >> 31) table(0, 98, &c, 1, 16);
	if (iq >> 31) table(0, 96, v, 2, 16);
	phy_m(0x631, 0x14, (carrier >> 31 ? 0x10 : 0) | (iq >> 31 ? 4 : 0));
}
static u32 play_on(void)	/* the pieces' registers are set already */
{
	phy_m(0x9a5, 2, 0); phy_m(0x49c, 1, 1); phy_m(0x440, 1, 0); phy_m(0x6d6, 3, 0); phy_m(0x6da, 0x8088, 0x8088);
	phy_m(0x642, 0xff, 0); phy_w(0x640, 0xffff); phy_w(0x641, 0); phy_m(0x63f, 1, 1); spin(330);
	ROM(0x874478, PH, 1, 1); phy_m(0x63f, 2, 2);
	u16 was = R16(0x492) & ~0x1832; R16(0x492) = 0; return was | 0x802;	/* what starts the player: the PSM writes it */
}
static void play_off(void)	/* also when it is off: the ROM's list puts receiving back */
{
	phy_w(0x547, 2); R16(0x492) &= ~0x832; ROM(0x874478, PH, 0, 0); phy_m(0x63f, 2, 2); spin(330);
	ROM(0x86bfa8, PH, 0x89dc12, 0xb); phy_m(0x440, 1, 1); phy_m(0x49c, 1, 0); (void)phy_r(0x49c);
}
/* The symbols from their values, after the head's: value << (16 - SF), 1 if downwards, and the frequency's jump at the border before each, in
 * chips << 18: the PSM corrects the phase by it */
static void payload(const u32 *p)
{
	u32 i, sf = HEAD[3], down = HEAD[4], s = 1u << sf, last = HEAD[5];
	for (i = 0; i < HEAD[1]; i++) {
		u32 v = (p[1 + i / 4] >> (8 * (i & 3))) & 0xff, end = v ? v : s;
		MEM_DATA = v << (16 - sf) | down << 16 | ((down ? s - v : v) - last) << 18;
		last = down ? s - end : end;
	}
}
/* What receiving and sending both set in the PHY: the gain's, and the way the samples come in */
static const u16 kept[9] = {0x4b1, 0x4fa, 0x53c, 0x9ac, 0x979, 0x4b0, 0x4f9, 0x53d, 0x6da};
