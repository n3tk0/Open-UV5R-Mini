/* PC test of the reading of text (src/ui/font.h). */
#include <stdio.h>
#include <string.h>
#include "ui/font.h"

static int fails;

/* text reads as these folded characters */
static void reads(const char *text, const char *as, const char *what)
{
	char got[32];
	unsigned n = 0;
	const char *s = text;

	while (*s && n < sizeof got - 1)
		got[n++] = (char)FONT_Next(&s);
	got[n] = 0;
	int ok = !strcmp(got, as) && FONT_Length(text) == strlen(as);
	fails += !ok;
	printf("%s %s\n", ok ? "ok  " : "FAIL", what);
}

int main(void)
{
	reads("Hello", "HELLO", "small letters are capitals");
	reads("\xC3\x85\xC3\xA5", "\xC5\xC5", "UTF-8: A with a ring, both cases");
	reads("\xC5\xE5!", "\xC5\xC5!", "Latin-1 bytes, the same");
	reads("\xC3\x9F\xC3\xBF", "\xDFY", "sharp s, y with two dots");
	reads("a\xE2\x82\xAC" "b", "A?B", "a euro sign is one question mark");
	reads("\xF0\x9F\x98\x80.", "?.", "an emoji is one");
	reads("\xC4\x85" "x", "?X", "a letter of another alphabet is one");
	reads("\xC3", "\xC3", "a cut-off string does not run past its end");
	printf(fails ? "latin_host: %d FAILED\n" : "latin_host: all passed\n", fails);
	return fails != 0;
}
