/* SPDX-License-Identifier: GPL-2.0-only */
/* The receiver on the chip's CPU (Cortex-M3), called once through hook.S; it keeps the CPU until it is told to stop, so
 * the Wi-Fi firmware stands still meanwhile and has to be started again after it.
 *
 *   radio -> capture ring, 20 MS/s -> PSM (ddc.py) -> its output ring -> this loop -> 256 KiB ring in RAM -> SDIO -> host
 *
 * And it can answer, between two packets that it hears: at a given sample it stops the capture, sends a packet that lies ready, and goes on.
 * The samples of that time are zeros, so that their count, by which it is told everything, goes on as the time does. The way samples come in
 * and the tones a packet is made of then share the sample memory: the two rings there are 1024 words in place of 4096, and that in RAM 128 KiB.
 * What keeps it from staying on the air is as in ../tx/tx.c: the chip's watchdog, half a second; the band; the oscillator; the temperature; and an
 * answer goes out once, at its time or not at all.
 *
 * It tunes, sets the gain, loads the PSM, starts the capture, moves the samples and hops: at once, or at a given sample
 * from a queue, to 0.4 us. The control block, its offsets and the frequency table are src/cyw43.cpp's.
 *
 * Capture, tuning and gain follow cyw43-fun (chip/cyw_radio.c, MIT, (c) 2026 Vladimir Smitka); that the oscillator needs
 * only the seven registers below when it stays in the band, and shorter calibration times, was measured here. */
#include "d11.h"
#include "air.h"

struct control {
	volatile u32 stop, written;		/* written: bytes in the RAM ring, free running */
	volatile u32 late, max_behind;		/* this loop behind the PSM, in words */
	volatile u32 hop_seq, hop_done, hop_freq, hop_at;	/* hop now: ++hop_seq; hop_at: the word it began at */
	volatile u32 hop_cycles, source, answers, cal;	/* answers: it is to answer */
	volatile u32 gain, fault, error, psm_bytes;
	volatile u32 psm_lag, unused2, rested, unused3;
	volatile u32 queued, unused4, hopped, unused5;
	volatile u32 asked, answered, sent, left;	/* answers handed over, and seen to; of those: sent; left out: late, not in tune, or too hot */
	volatile u32 delay, stages, digital, dry;	/* as tx.c's 4, 6, 2 and 15 */
	volatile u32 carrier, iq, seq_bytes, turn;	/* turn: so many words before an answer it turns to it */
	volatile u32 hot, temp, temp_most, wrong;	/* degrees C; words that did not arrive as they were */
	volatile u32 to_ready, to_back, spare, state;	/* cycles, the most: from the last sample until all is ready to send, and from the packet's end to the next
							 * sample; the least that were left before it; 0x200 + n: a packet did not end as it should, 0x300: the MAC did not stop: no more of them */
};
struct hop { volatile u32 word, freq; };
struct done { volatile u32 word, info; };	/* info: cycles | calibration code << 16 */
struct freq { u16 radio[7], pad, phy[10], pad2[2]; };	/* for a hop */

#define CTL ((struct control *)0x25000)
#define FREQ ((const struct freq *)0x25100)
#define QUEUE ((struct hop *)0x25e00)
#define LOG ((struct done *)0x25f00)
#define PSM ((const u32 *)0x22000)
struct answer { volatile u32 word, freq, values[14]; };	/* word: where the packet begins, counted as the hops are; freq: which of AIR; values: air.h's payload() */
#define ANSWERS ((struct answer *)0x33000)
#define AIR ((const u16 *)0x37000)		/* 48 u16 a frequency to send on, as a first tune */
#define SEQ ((const u32 *)0x3a000)		/* the PSM's program for sending */
#define TUNE ((const u16 *)0x24000)		/* 31 radio values and, from 32 on, 10 of the PHY: the first tune */
#define RING ((u32 *)0x28000)
#define RING_WORDS 65536u
#define RING2 ((u32 *)0x48000)			/* with answers */
#define RING2_WORDS 32768u
#define BLOCK 64u

static const u8 hop_regs[7] = {0x3c, 0x45, 0x46, 0x86, 0x55, 0x4e, 0x4f};
static u16 v8a, v51, v42;

static void set_gain(u32 v)	/* a word of the chip's own gain table: switch, LNA1, LNA2, gm, TIA, digital; 4 bits each */
{
	phy_m(0x6da, 0x120, 0x120);
	phy_m(0x4b1, 0xb800, (v >> 20 & 1) << 15 | (v >> 12 & 7) << 11);
	phy_m(0x4fa, 0xf00, (v >> 16 & 15) << 8);
	phy_m(0x53c, 0x1e0f, (v >> 4 & 15) << 9 | (v >> 8 & 15));
	phy_m(0x9ac, 0x3c1, (v & 15) << 6 | 1);
	phy_m(0x979, 0x1ff, 1);
	phy_m(0x4b0, 0x1400, 0x1400);
	phy_m(0x4f9, 0x80, 0x80);
	phy_m(0x53d, 9, 9);
}

static u32 hop(u32 f)	/* 7 to 12 us */
{
	const struct freq *v = FREQ + f;
	u32 k, t = CYC;

	for (k = 0; k < 7; k++)
		radio_w(hop_regs[k], v->radio[k]);
	radio_w(0x8a, v8a | 0x100);	/* the oscillator's calibration, from its start */
	radio_w(0x51, v51 & ~1);
	radio_w(0x51, v51);
	radio_w(0x42, v42 & ~0x10);
	radio_w(0x42, v42 & ~0x30);
	radio_w(0x42, v42 & ~0x20);
	radio_w(0x42, v42);
	for (k = 0; k < 10; k++)
		phy_fast(ratio_regs[k], v->phy[k]);
	while (!(radio_r(0x65) & 1) && CYC - t < 16000);
	radio_w(0x8a, v8a);
	t = CYC - t;
	CTL->hop_cycles = t;
	CTL->cal = radio_r(0x66);
	return t | CTL->cal << 16;
}

/* The samples: how many words so far, and where in the PSM's ring the next one is */
static u32 words, written, rd, *ring, ring_mask, small;
static volatile u32 *const addr = &R32(0x130), *const data = &R32(0x134);
#define NOW (words + ((REPORT - rd) & 0xffff))		/* words the PSM has made */
#define CYCLES(w) ((w) * 1632 / 25)			/* of so many words: 65.28 each. For less than 26 ms */

/* The time in which it does not hear: a block of zeros for each that has gone by since `gone` */
static u32 gone, blocks;
static void silence(void)
{
	while (CYC - gone >= CYCLES((blocks + 1) * BLOCK)) {
		u32 k, *q = ring + ((written >> 2) & ring_mask);
		for (k = 0; k < BLOCK; k++) q[k] = 0;
		blocks++; words += BLOCK; written += 4 * BLOCK;
		CTL->written = written;
	}
}

static void load(const u32 *p, u32 bytes) { u32 i; MEM_ADDR = 1 << 24; (void)MEM_ADDR; for (i = 0; i < bytes / 4; i++) MEM_DATA = p[i]; }
static void run(void) { ASK = 0; REPORT = 0; R32(0x120) = 0x04000506; R32(0x120) = 0x04000502; }	/* the PSM, from its program's start */
static int rest(void)	/* a PSM stopped while it reads a sample can hang the bus */
{
	u32 i;
	ASK = 1;
	for (i = 0; i < 20000 && ASK != 2; i++);
	return ASK == 2;
}

static void capture(void)	/* round and round in the sample memory, from its word 0 on */
{
	u32 i;
	for (i = 0x7d0; i < 0x7ee; i++)
		if (i != 0x7df && i != 0x7e7)
			phy_w(i, 0);
	R16(0x552) = 0;
	R16(0x554) = small ? 1023 : 4095;
	phy_w(0x7d1, CTL->source);
	R16(0x492) = (R16(0x492) & ~0x32) | 0x12;
	phy_w(0x7d4, 0x8012);
	phy_m(0x7d0, 1, 1);
	phy_m(0x7d0, 2, 2);
	phy_m(0x7d0, 2, 0);
	phy_w(0x7e9, 0x161);
	phy_m(0x7d5, 1, 1);
}
static void no_capture(void)
{
	R32(0x120) = 0x04000500;
	phy_m(0x7d0, 1, 0);
	phy_w(0x7e9, 0);
	phy_m(0x7d5, 1, 0);
	R16(0x492) &= ~0x32;
}

/* For sending, once, as in ../tx/tx.c: what the ROM's functions want to know of the PHY, the tones, the choice of their starts, the amplifier */
static void phy_known(void)
{
	u32 i;
	for (i = 0; i < 1024; i++) phy_struct[i] = 0;
	P32(PH, 0x38) = PH + 0x800; P32(PH, 0x40) = PH + 0x400; P32(PH, 0x44) = D11; P16(PH, 0x52) = 0x1006; P32(PH, 0xdc) = 37400000;
}
static void picks_in(void) { u32 i; MEM_ADDR = 1 << 24 | 1 << 16 | 0x200; (void)MEM_ADDR; for (i = 0; i < 1248; i++) MEM_DATA = PICK[i]; }
static u32 tones_in(void)	/* how many words did not arrive as they were */
{
	u32 i, k;
	R32(0x130) = 0; for (i = 0; i < 8192; i++) R32(0x134) = LIB[i];
	R32(0x130) = 0; for (i = k = 0; i < 8192; i++) k += R32(0x134) != LIB[i];
	return k;
}
static void amplifier(u32 stages, u32 digital)	/* stages: PHY 0x4b5 | 0x4fb << 16 */
{
	static const u32 silence;
	phy_w(0x4b5, stages); phy_w(0x4fb, stages >> 16); phy_m(0x439, 0x780, 7 << 7); phy_m(0x4b0, 0x80, 0x80); phy_m(0x43a, 0x40, 0x40);
	table(0, 0x63, &digital, 1, 16); table(0, 0x73, &digital, 1, 16); table(0x15, 0, &silence, 1, 32);
}

/* Dry: the player runs, for what it leaves behind (STEADY), without the transmitter: neither the ROM's list for sending nor PHY 0x547, and the amplifier's
 * stages are off */
static u32 quiet_on(void)
{
	phy_m(0x9a5, 2, 0); phy_m(0x49c, 1, 1); phy_m(0x440, 1, 0); phy_m(0x6da, 0x8088, 0x8088);
	u32 was = R16(0x492) & ~0x1832; R16(0x492) = 0; return was | 0x802;
}

/* After one start of the player in five the samples slip, until it has run again: one of the 40 a us is lost or doubled every 1.25 us, and no packet can be
 * read. Found by the samples' rate with the oscillator at 2448 MHz, where all slips go one way: 1 or 2 % wrong. With this bit of PHY 0x9a5, set once the
 * samples come, the rate was right whatever the player had left (MEASURED, as is all of this; what the bit is called nobody says). Off to send */
#define STEADY 0x80

static u16 sends[9];	/* `kept`, as sending has them */
static u32 freq, warm;
#define UNTIL(c) ((int)(t0 - (c) - CYC))

/* The answer that begins at cycle t0, and everything around it. queued hops that come due meanwhile are done at the end */
static void answer(const struct answer *a, u32 t0)
{
	struct control *b = CTL;
	const u16 *v = AIR + 48 * a->freq;
	u32 i, t, locked;

	i = (REPORT - rd) & 0xffff;
	gone = t = CYC - CYCLES(i) - 600; blocks = 0;	/* (what the PSM has begun of a block is given up: < 26 us. It says 4 us late how far it is: MEASURED) */
	phy_m(0x9a5, STEADY, 0);
	rest();
	no_capture();
	for (i = 0; i < 9; i++) phy_w(kept[i], sends[i]);
	locked = tune(v);
	silence();
	*addr = 0; for (i = 0; i < 2048; i++) *data = LIB[i];
	silence();
	load(SEQ, b->seq_bytes);
	MEM_ADDR = 1 << 24 | 1 << 16 | 8; (void)MEM_ADDR; for (i = 0; i < HEAD[0]; i++) MEM_DATA = HEAD[8 + i];
	payload((const u32 *)&a->freq);			/* (its first word is the frequency) */
	MEM_ADDR = 1 << 24 | 1 << 16; (void)MEM_ADDR; MEM_DATA = (HEAD[0] + HEAD[1]) << 16; MEM_DATA = 0; MEM_DATA = (HEAD[2] & 0xffff) | (b->dry ? 0 : 0x4547u << 16); MEM_DATA = 0; MEM_DATA = HEAD[2] & 0xffff0000;
	silence();
	run();
	{ u32 s = CYC; while (REPORT != 1 && CYC - s < 40000); }
	t = CYC - t; if (t > b->to_ready) b->to_ready = t;
	i = UNTIL(LEAD);
	if (locked && BAND(v) && b->delay && REPORT == 1 && (int)i > 0 && (int)b->temp < (int)b->hot && !b->stop) {
		if (i < b->spare) b->spare = i;
		WDOG = WATCH;
		while (UNTIL(LEAD) > 0) silence();
		i = b->dry ? quiet_on() : play_on();
		MEM_ADDR = 1 << 24 | 1 << 16 | 3; (void)MEM_ADDR; MEM_DATA = i;
		while (UNTIL(0) > 0);
		MEM_ADDR = 1 << 16 | 1; (void)MEM_ADDR; R16(0x164) = b->delay;
		while (REPORT != 2 && UNTIL(0) > -4000000) silence();
		i = REPORT; t = CYC;
		R32(0x120) = 0x04000500;		/* first the PSM, or it could switch the player on again */
		play_off();
		WDOG = 0;
		b->sent++;
		if (i != 2) b->state = 0x200 + i;
	} else {
		t = CYC; b->left++;
		R32(0x120) = 0x04000500;
	}
	if (CYC - warm > 81600000) { warm = CYC; b->temp = temperature(); if ((int)b->temp > (int)b->temp_most) b->temp_most = b->temp; }	/* every half second */

	/* and back */
	silence();
	set_gain(b->gain);
	radio_w(0x53, 10); radio_w(0x63, 9);		/* (as in entry()) */
	while (b->hopped != b->queued && (int)(words - QUEUE[b->hopped & 31].word) >= 0) {
		struct done *l = LOG + (b->hopped & 31);
		freq = QUEUE[b->hopped & 31].freq; l->word = words; l->info = 0; b->hopped++;
	}
	hop(freq);
	capture();
	load(PSM, b->psm_bytes);
	MEM_ADDR = 1 << 24 | 1 << 16; (void)MEM_ADDR; MEM_DATA = 0;
	silence();
	i = gone + CYCLES((blocks + 1) * BLOCK);	/* where the next block begins */
	while ((int)(CYC - i) < 0);
	silence();
	rd = 0;
	run();
	phy_m(0x9a5, STEADY, STEADY);
	t = CYC - t; if (t > b->to_back) b->to_back = t;
}

__attribute__((section(".text.entry"))) int entry(void)
{
	struct control *b = CTL;
	u32 i, k, guard, done = 0, answered = 0, gain = b->gain, seq = b->hop_seq;

	*(volatile u32 *)0xE000EDFC |= 1 << 24;		/* the cycle counter */
	*(volatile u32 *)0xE0001000 |= 1;
	if (R32(0x120) & 1) {				/* the MAC: off, and wait until it is */
		R32(0x120) &= ~1u;
		for (i = 0; i < 200 && !(R32(0x128) & 1); i++)
			udelay(50);
		if (i == 200)
			b->state = 0x300;		/* it does not stop: then nothing is sent */
	}
	guard = guard_on();
	small = b->answers;
	ring = small ? RING2 : RING; ring_mask = (small ? RING2_WORDS : RING_WORDS) - 1;
	words = written = rd = 0; freq = b->hop_freq;
	if (small)
		power_control_off();
	tune(TUNE);

	/* the PSM: its microcode stopped, our program in, its shared memory cleared */
	R32(0x120) = 0x04000500;
	spin(16000);
	load(PSM, b->psm_bytes);
	MEM_ADDR = 1 << 25;
	(void)MEM_ADDR;
	for (i = k = 0; i < b->psm_bytes / 4; i++)
		k += MEM_DATA != PSM[i];
	b->error = k;
	MEM_ADDR = 1 << 24 | 1 << 16;
	(void)MEM_ADDR;
	for (i = 0; i < 2048; i++)
		MEM_DATA = 0;

	R16(0x4f0) |= 0x40;
	phy_w(0x6da, phy_r(0x6da) | 0x2000);
	if (small) {				/* all for sending, and how the PHY is then */
		phy_known();
		R16(0x492) &= ~0x32;
		b->wrong = tones_in();
		picks_in();
		if (b->dry)
			b->stages = b->digital = 0;
		amplifier(b->stages, b->digital);
		fixes(b->carrier, b->iq);
		phy_m(0x9a5, 2, 0);		/* else the samples come at 5.1 MS/s */
		b->temp = b->temp_most = temperature();
		warm = CYC;
		b->spare = 0xffffffff;
		for (i = 0; i < 9; i++)
			sends[i] = phy_r(kept[i]);
	}
	if (gain)
		set_gain(gain);
	capture();
	radio_w(0x53, 10);				/* shorter calibration times, for the hops */
	radio_w(0x63, 9);
	v8a = radio_r(0x8a) & ~0x100;
	radio_w(0x1b, radio_r(0x1b) & ~0x700);
	v51 = radio_r(0x51) | 1;
	radio_w(0xa0, radio_r(0xa0) | 0x300);
	v42 = radio_r(0x42) | 0xf0;
	spin(60000);					/* the ring is full */

	run();

	while (!b->stop && !b->error) {
		u32 behind, wait = 0, *q = ring + ((written >> 2) & ring_mask);

		DEADMAN = 0xffffffff;
		do
			behind = (REPORT - rd) & 0xffff;
		while (behind < BLOCK && ++wait < 400000 && !b->stop);
		if (behind < BLOCK) {
			if (!b->stop)
				b->error = 0x10000;	/* the PSM stands still */
			break;
		}
		if (behind > b->max_behind)
			b->max_behind = behind;
		if (behind > (small ? 1024 : 4096))
			b->late++;
		*addr = small ? 0x1000 + ((rd * 4) & 0xfff) : 0x4000 + ((rd * 4) & 0x3fff);	/* a read of the data goes on to the next word */
		for (k = BLOCK / 8; k; k--) {
			q[0] = *data;
			q[1] = *data;
			q[2] = *data;
			q[3] = *data;
			q[4] = *data;
			q[5] = *data;
			q[6] = *data;
			q[7] = *data;
			q += 8;
		}
		rd += BLOCK;
		words += BLOCK;
		written += 4 * BLOCK;
		b->written = written;

		if (b->gain != gain) {
			gain = b->gain;
			set_gain(gain);
		}
		if (b->hop_seq != seq) {		/* at once; what was queued is void */
			seq = b->hop_seq;
			b->hop_at = NOW;
			hop(freq = b->hop_freq);
			b->hopped = done = b->queued;
			b->hop_done = seq;
		}
		while (done != b->queued) {
			struct hop *h = QUEUE + (done & 31);
			struct done *l = LOG + (done & 31);

			if ((int)(NOW - h->word) < -(int)BLOCK - 8)
				break;			/* not before the next round */
			while ((int)(NOW - h->word) < 0);
			l->word = NOW;
			l->info = hop(freq = h->freq);
			b->hopped = ++done;
		}
		while (answered != b->asked) {
			const struct answer *a = ANSWERS + (answered & 7);
			int left = a->word - NOW;

			if (left > (int)(b->turn + BLOCK + 8))
				break;			/* not before the next round */
			if (left >= (int)(b->turn - BLOCK) && !b->state && !b->wrong) {
				while ((left = a->word - NOW) > (int)b->turn);
				answer(a, CYC + CYCLES(left));
				done = b->hopped;
			} else {
				b->left++;		/* too late */
			}
			b->answered = ++answered;
		}
	}

	b->rested = rest();
	MEM_ADDR = 1 << 16;
	(void)MEM_ADDR;
	b->psm_lag = MEM_DATA;				/* farthest behind | times lapped << 16 */
	no_capture();
	b->fault = faulted();
	guard_off(guard);
	return 0x600d;
}
