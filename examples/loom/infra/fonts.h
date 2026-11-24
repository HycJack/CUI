/* The typeface the program borrows from the system.
 *
 * CUI embeds three Latin faces (Inter, Geist) and Lucide for icons. None of
 * them has a CJK glyph, and a missing glyph is not a box here: a font with no
 * coverage for a codepoint reports zero advance, so Chinese, Japanese and
 * Korean text draws as nothing at all — the bytes are in the buffer, the line
 * is there, the characters are just not painted. The fix is a fallback face,
 * and an 18 MB system font is not something to link into the program, so it is
 * found at startup and handed to the four text roles. */
#ifndef LOOM_FONTS_H
#define LOOM_FONTS_H

#include <cui/cui.h>

/* Load the first system face that can draw CJK and register it as the fallback
 * of every text role. Returns the path it used, or NULL when this system has
 * none of the faces it knows — the window still runs, non-Latin text is blank. */
const char *loom_fonts_install(cui_ctx *ui);

/* The path loom_fonts_install() settled on, or NULL. For the devtools panel. */
const char *loom_fonts_face(void);

#endif
