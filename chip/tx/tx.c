/* SPDX-License-Identifier: GPL-2.0-only */
/* The transmitter on the chip's CPU: packets on their slots, each put together by the PSM (seq.psm). It tunes, switches the amplifier on
 * just before a packet and off after it, and hops. As in a radio's module, what goes out is what is newest when its time has come: the host
 * (cyw43_tx.cpp) keeps a few packets in store, so that there always is one, and hands over each a second time with the newest sticks at
 * the last moment (b[5]). A slot without a packet stays empty, and after a second of that it ends. The way onto the air follows cyw43-fun's
 * cyw_radio.c (MIT, (c) 2026 Vladimir Smitka).
 *
 * What keeps it from staying on the air: the chip's watchdog resets it half a second after the last slot was begun; nothing is sent when
 * the oscillator has not locked, outside the band, late, or with the chip too hot; and the PSM is stopped before the transmitter is, so it cannot start it again. */
#include "../firmware/d11.h"
#include "../firmware/air.h"
/* 1 PSM bytes, 2 digital gain, 3 cycles a slot, 4 the start's delay, 5 1 + the number of the packet whose newest version lies in the
 * second half of the places, 6 the amplifier (PHY 0x4b5 | 0x4fb << 16), 7 status, 8 sent, 9 bus fault, 10 oscillator, 11 PSM words wrong, 15 dry: the transmitter
 * stays off, 16 the most degrees C, 17 18 19 its temperature: now, the highest, before the first packet, 21 library words wrong, 25 26 fixes(),
 * 27 cycles play_on() took, 28 left out or not in tune, 29 packets the host has put in, 30 late, 31 stop, 32 empty, 33 slots, 34 least cycles to
 * spare, 35 the time: see tell(), 36 sent in their newest version, 37 38 39 most cycles a retune, a packet's making and play_off() took;
 * for listen(): 40 bytes of samples so far, 41 words of them a time, 42 a word of the gain table, 43 bytes of the filter program, 44 times it did not come to an end,
 * 45 46 most cycles until it hears and until all is the transmitter's again, 47 bytes from one time's samples to the next's */
#define CTL ((volatile u32 *)0x25000)
#define FREQ ((const u16 *)0x37000)	/* 48 u16 a frequency, as a first tune */
#define PSM ((const u32 *)0x22000)
#define PKT ((const u32 *)0x23000)	/* (in the 32 KiB that CTL is in too: the host's way to others is longer.) 64 places of 16 words: 0 frequency (NONE: leave it out), from 1 on the symbols' values, 4 a word. Number k is
					 * in place k & 31, its newest version in 32 more */
#define NONE 0xffffffff
#define LISTEN 0x80000000	/* with a frequency, one of the second 80: nothing is sent in this slot, what comes in is kept */
#define DDC ((const u32 *)0x3b000)	/* the receiver's filter (firmware/ddc.py, the short one) */
#define HEARD ((u32 *)0x40000)	/* 32768 words round and round: 5 MS/s, bytes I Q I Q */
#define TUNE 20000	/* 0.12 ms: and a retune (44 us) */
#define BEFORE(c) ((int)(t0 - (c) - CYC))	/* cycles until so many before the slot's packet */
static void most(u32 i, u32 v) { if (v > CTL[i]) CTL[i] = v; }
/* For the host, which has no other look at this clock: the slot it is in (its last 8 bits), and the cycles / 16 until its packet begins (24 bits, signed).
 * 0 while the program has something else to do: an old one would lead astray */
static void tell(u32 k, u32 t0) { CTL[35] = k << 24 | (((int)(t0 - CYC) >> 4) & 0xffffff); }
/* The receiver for one slot, as firmware/stream.c has it, in a quarter of the sample memory: words 0 to 1023 the capture, to 2047 the filter's output. The tones that lay
 * there are put back after it, and the PSM's program. A receiver's answer begins some 0.2 ms after the packet before it has ended */
static void listen(const u16 *v, u32 k, u32 t0)
{
	volatile u32 *b = CTL, *addr = &R32(0x130), *data = &R32(0x134); u16 was[9]; u32 i, rd = 0, w = b[40], g = b[42], t = CYC;
	for (i = 0; i < 9; i++) was[i] = phy_r(kept[i]);
	R32(0x120) = 0x04000500;
	tune(v);
	phy_m(0x6da, 0x120, 0x120); phy_m(0x4b1, 0xb800, (g >> 20 & 1) << 15 | (g >> 12 & 7) << 11); phy_m(0x4fa, 0xf00, (g >> 16 & 15) << 8);
	phy_m(0x53c, 0x1e0f, (g >> 4 & 15) << 9 | (g >> 8 & 15)); phy_m(0x9ac, 0x3c1, (g & 15) << 6 | 1); phy_m(0x979, 0x1ff, 1);
	phy_m(0x4b0, 0x1400, 0x1400); phy_m(0x4f9, 0x80, 0x80); phy_m(0x53d, 9, 9);
	MEM_ADDR = 1 << 24; (void)MEM_ADDR; for (i = 0; i < b[43] / 4; i++) MEM_DATA = DDC[i];
	MEM_ADDR = 1 << 24 | 1 << 16; (void)MEM_ADDR; MEM_DATA = 0;
	for (i = 0x7d0; i < 0x7ee; i++) if (i != 0x7df && i != 0x7e7) phy_w(i, 0);
	R16(0x552) = 0; R16(0x554) = 1023; phy_w(0x7d1, 8); R16(0x492) = (R16(0x492) & ~0x32) | 0x12; phy_w(0x7d4, 0x8012);
	phy_m(0x7d0, 1, 1); phy_m(0x7d0, 2, 2); phy_m(0x7d0, 2, 0); phy_w(0x7e9, 0x161); phy_m(0x7d5, 1, 1);
	ASK = 0; REPORT = 0; R32(0x120) = 0x04000506; R32(0x120) = 0x04000502;
	most(45, CYC - t);
	while (rd < b[41]) {
		u32 *q = HEARD + (((w >> 2) + rd) & 32767);
		for (i = 0; ((REPORT - rd) & 0xffff) < 64 && ++i < 40000;);
		if (i == 40000) {				/* it stands still: silence for the rest, not what was heard before */
			for (b[44]++; rd < b[41]; rd++) HEARD[((w >> 2) + rd) & 32767] = 0;
			break;
		}
		*addr = 0x1000 + ((rd * 4) & 0xfff);
		for (i = 8; i--; q += 8) { q[0] = *data; q[1] = *data; q[2] = *data; q[3] = *data; q[4] = *data; q[5] = *data; q[6] = *data; q[7] = *data; }
		rd += 64; b[40] = w + 4 * rd; tell(k, t0);
	}
	b[40] = w + b[47]; t = CYC;	/* (the host reads whole blocks: what is left of the last one is old) */
	ASK = 1; for (i = 0; i < 20000 && ASK != 2; i++);	/* stopped while it reads a sample it can hang the bus */
	R32(0x120) = 0x04000500;
	phy_m(0x7d0, 1, 0); phy_w(0x7e9, 0); phy_m(0x7d5, 1, 0); R16(0x492) &= ~0x32;
	for (i = 0; i < 9; i++) phy_w(kept[i], was[i]);
	*addr = 0; for (i = 0; i < 2048; i++) *data = LIB[i];
	MEM_ADDR = 1 << 24; (void)MEM_ADDR; for (i = 0; i < b[1] / 4; i++) MEM_DATA = PSM[i];
	most(46, CYC - t);
}
__attribute__((section(".text.entry"))) int entry(void)
{
	u32 i, k, guard, t0, warm, bad = 0, locked, tuned = PKT[0], none = 0; static const u32 silence; volatile u32 *b = CTL; u32 digital = b[2];
	*(volatile u32 *)0xE000EDFC |= 1 << 24; *(volatile u32 *)0xE0001000 |= 1;
	if (R32(0x120) & 1) { R32(0x120) &= ~1u; for (i = 0; i < 200 && !(R32(0x128) & 1); i++) udelay(50); if (i == 200) { b[7] = 0x300; return 0xbad; } }	/* the MAC does not stop */
	guard = guard_on(); WDOG = WATCH;
	power_control_off();
	b[7] = 1; locked = tune(FREQ + 48 * PKT[0]); b[10] = radio_r(0x65);
	for (i = 0; i < 1024; i++) phy_struct[i] = 0;
	P32(PH, 0x38) = PH + 0x800; P32(PH, 0x40) = PH + 0x400; P32(PH, 0x44) = D11; P16(PH, 0x52) = 0x1006; P32(PH, 0xdc) = 37400000;
	R32(0x120) = 0x04000500; spin(16000);
	MEM_ADDR = 1 << 24; (void)MEM_ADDR; for (i = 0; i < b[1] / 4; i++) MEM_DATA = PSM[i];
	MEM_ADDR = 1 << 25; (void)MEM_ADDR; for (i = 0; i < b[1] / 4; i++) bad += MEM_DATA != PSM[i];
	MEM_ADDR = 1 << 24 | 1 << 16 | 0x200; (void)MEM_ADDR; for (i = 0; i < 1248; i++) MEM_DATA = PICK[i];
	b[11] = bad; b[7] = 2;
	R16(0x4f0) |= 0x40; phy_m(0x6da, 0x2000, 0x2000); R16(0x492) &= ~0x32; R32(0x130) = 0; for (i = 0; i < 8192; i++) R32(0x134) = LIB[i];
	R32(0x130) = 0; for (i = k = 0; i < 8192; i++) k += R32(0x134) != LIB[i];
	b[21] = k; bad += k;
	phy_w(0x4b5, b[6]); phy_w(0x4fb, b[6] >> 16); phy_m(0x439, 0x780, 7 << 7); phy_m(0x4b0, 0x80, 0x80); phy_m(0x43a, 0x40, 0x40);
	table(0, 0x63, &digital, 1, 16); table(0, 0x73, &digital, 1, 16); table(0x15, 0, &silence, 1, 32);
	fixes(b[25], b[26]); b[12] = faulted(); b[7] = 3;
	b[17] = b[18] = b[19] = temperature();
	t0 = CYC + 400000; warm = CYC;
	b[34] = 0xffffffff;
	for (k = 0; !b[31] && !bad; k++, t0 += b[3], b[33] = k) {
		const u32 *p = PKT + 16 * (k & 31);
		DEADMAN = 0xffffffff;
		if (BEFORE(LEAD + MAKE) < 0) { b[30]++; continue; }	/* too late for this slot: leave it out, the next is on time */
		while ((int)(b[29] - k) <= 0 && BEFORE(LEAD + MAKE + TUNE) > 0 && !b[31]) tell(k, t0);
		WDOG = WATCH; b[35] = 0;
		if (b[31]) break;
		if ((int)(b[29] - k) <= 0) {			/* nothing there to send */
			b[32]++;
			if ((none += b[3] >> 10) > 160000) { b[7] = 0x400; break; }	/* a second without the host: the end */
			continue;
		}
		none = 0;
		if (CYC - warm > 81600000 && p[0] == tuned) { warm = CYC; b[17] = temperature(); if ((int)b[17] > (int)b[18]) b[18] = b[17]; }	/* every half second */
		if ((int)b[17] >= (int)b[16]) { b[7] = 0x500; break; }
		if (p[0] == NONE) { b[28]++; continue; }
		if (p[0] & LISTEN) { b[35] = 0; listen(FREQ + 48 * (80 + (p[0] & 127)), k, t0); tuned = NONE; b[35] = 0; continue; }
		if (p[0] != tuned || !locked) { i = CYC; locked = tune(FREQ + 48 * p[0]); tuned = p[0]; most(37, CYC - i); }
		if (!locked || !BAND(FREQ + 48 * p[0]) || !b[4]) { b[28]++; continue; }	/* never out of tune */
		R32(0x120) = 0x04000500; spin(1000);
		MEM_ADDR = 1 << 24 | 1 << 16 | 8; (void)MEM_ADDR; for (i = 0; i < HEAD[0]; i++) MEM_DATA = HEAD[8 + i];
		while (BEFORE(LEAD + MAKE) > 0) tell(k, t0);
		i = CYC; b[35] = 0;
		if (b[5] == k + 1 && p[16 * 32] == p[0]) { p += 16 * 32; b[36]++; }
		payload(p);
		MEM_ADDR = 1 << 24 | 1 << 16; (void)MEM_ADDR; MEM_DATA = (HEAD[0] + HEAD[1]) << 16; MEM_DATA = 0; MEM_DATA = (HEAD[2] & 0xffff) | (b[15] ? 0 : 0x4547u << 16); MEM_DATA = 0; MEM_DATA = HEAD[2] & 0xffff0000;
		ASK = 0; REPORT = 0; R32(0x120) = 0x04000506; R32(0x120) = 0x04000502;
		{ u32 t = CYC; while (REPORT != 1 && CYC - t < 200000); }
		if (REPORT != 1) { b[7] = 0x100 + REPORT; break; }
		most(38, CYC - i);
		if (BEFORE(LEAD) < 0) { b[30]++; continue; }
		if ((u32)BEFORE(LEAD) < b[34]) b[34] = BEFORE(LEAD);	/* the least time left before a packet */
		while (BEFORE(LEAD) > 0);			/* the amplifier only now: before the packet it has just the carrier's rest to send */
		b[27] = CYC; i = b[15] ? 0 : play_on(); b[27] = CYC - b[27]; MEM_ADDR = 1 << 24 | 1 << 16 | 3; (void)MEM_ADDR; MEM_DATA = i;
		while (BEFORE(0) > 0);
		MEM_ADDR = 1 << 16 | 1; (void)MEM_ADDR; R16(0x164) = b[4];
		while (REPORT != 2 && BEFORE(0) > -4000000) tell(k, t0);
		i = REPORT; R32(0x120) = 0x04000500; b[35] = 0;		/* first the PSM, or it could switch the player on again */
		{ u32 t = CYC; play_off(); most(39, CYC - t); } b[8]++;
		if (i != 2) { b[7] = 0x200 + i; break; }
	}
	R32(0x120) = 0x04000500; play_off(); WDOG = 0; b[9] = faulted(); if (b[7] == 3) b[7] = 4; guard_off(guard);
	return 0x600d;
}
