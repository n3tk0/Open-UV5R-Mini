/* Open-UV5R-Mini: 5x7 font, ASCII 0x20..0x5F (lowercase is drawn as uppercase), and the Latin-1 capitals 0xC0..0xDF
 * (not in the core image). Strings are read as UTF-8 (FONT_Next); a lone byte of 0x80 and up is taken as Latin-1. */
#ifndef UI_FONT_H
#define UI_FONT_H

#include <stdint.h>

#define FONT_FIRST 0x20
#define FONT_LAST  0x5F

extern const uint8_t gFont5x7[FONT_LAST - FONT_FIRST + 1][5];

#define FONT_LATIN_FIRST 0xC0
#define FONT_LATIN_LAST  0xDF
extern const uint8_t gFont5x7Latin[FONT_LATIN_LAST - FONT_LATIN_FIRST + 1][5];

/* the character a font draws for c: the capital of a small letter; '?' for what no font has */
static inline unsigned char FONT_Fold(unsigned char c)
{
	if ((c >= 'a' && c <= 'z') || (c >= 0xE0 && c <= 0xFE && c != 0xF7))
		return (unsigned char)(c - 0x20);
	if (c == 0xFF)                       /* y with two dots has no Latin-1 capital */
		return 'Y';
	if ((c >= FONT_FIRST && c <= FONT_LAST) || (c >= FONT_LATIN_FIRST && c <= FONT_LATIN_LAST))
		return c;
	return '?';
}

/* The next character of a string, folded, and *s moved past it. Every text function reads with this, so text from anywhere
 * (a source file, a phone's message) shows as it is written, as far as the fonts have the letters. A character the fonts
 * do not have is one '?', however many bytes it takes. */
static inline unsigned char FONT_Next(const char **s)
{
	const unsigned char *p = (const unsigned char *)*s;
	unsigned c = *p++;

	if (c >= 0xC2 && c <= 0xF4 && (*p & 0xC0) == 0x80) {
		unsigned next = *p, more = c >= 0xF0 ? 3u : c >= 0xE0 ? 2u : 1u;

		while (more-- && (*p & 0xC0) == 0x80)
			p++;
		c = c == 0xC3 ? 0xC0u + (next & 0x3Fu) : '?';
	}
	*s = (const char *)p;
	return FONT_Fold((unsigned char)c);
}

/* how many characters a string is on the screen: what to centre and pad by, in place of its length in bytes */
static inline unsigned FONT_Length(const char *s)
{
	unsigned n = 0;

	while (s && *s) {
		(void)FONT_Next(&s);
		n++;
	}
	return n;
}

/* of a folded character, its place in a table of 0x20..0x5F then 0xC0..0xDF */
static inline unsigned FONT_Index(unsigned char c) { return c <= FONT_LAST ? (unsigned)c - FONT_FIRST : (unsigned)c - FONT_LATIN_FIRST + 64u; }

/* of a folded character, the plain letter, for what only has those (a font of one's own, the PC's copy of the screen) */
static inline char FONT_Plain(unsigned char c)
{
	return c < FONT_LATIN_FIRST ? (char)c : "AAAAAAACEEEEIIIIDNOOOOOXOUUUUYPS"[c - FONT_LATIN_FIRST];
}

#endif
