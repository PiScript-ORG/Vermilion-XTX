/* SPDX-License-Identifier: MIT */
/*
 * card.h: the way to a card that is not simulated: the boot kext's display door (src/vermilion-boot/PhxDisplaySession.h) and
 * the few of its other functions the program needs. card_iokit.c is the real one, test/card_sim.cpp runs the kext's own code
 * on the simulated card. All return 0 = done, else an error that card_error() can name.
 */
#ifndef DCX_CARD_H
#define DCX_CARD_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
struct card {
	bool real_time;
	int (*open)(uint64_t *mc_base, uint64_t *room_off, uint64_t *room_size, uint64_t *window);	/* window: how much of VRAM the CPU sees */
	uint32_t (*read)(uint32_t dword);
	int (*write)(uint32_t dword, uint32_t value);
	int (*command)(const uint32_t w[16], uint64_t *vram_off);			/* into the display processor's queue */
	int (*memory)(uint64_t off, const void *bytes, uint32_t len);			/* its memory, before it runs */
	int (*watermarks)(const void *bytes, uint32_t len);
	int (*vram_read)(uint64_t vram_off, uint32_t *words, uint32_t n);
	int (*dal)(uint32_t id, uint32_t arg, uint32_t *answer, uint32_t *arg_after);	/* message to the power controller */
	int (*firmware)(uint32_t type, const void *bytes, uint32_t len);			/* through the security processor */
	int (*dark)(uint64_t vram_off, uint64_t len);					/* zeroes, for a picture */
	int (*lit)(const void *table, uint32_t len);
	int (*heads)(void);								/* macOS makes a screen for every monitor of the table: how many it has, < 0 = cannot */
	void (*close)(void);
	const char *(*error)(int e);
	int (*wait_hint)(uint32_t dword, uint32_t mask, uint32_t want);			/* the simulated card only, else NULL */
	uint8_t *(*vbios)(size_t *size);						/* the card's video BIOS as the PC has it, NULL = not there */
};
extern const struct card *card;
void card_backend_use(uint64_t mc_base, uint64_t room_off, uint64_t room_size);	/* card.c: Display Core on `card` from here on */
bool card_backend_failed(void);							/* something was refused or did not answer */
#ifdef __cplusplus
}
#endif
#endif
