#ifndef GLYPH_TEXT_INTERNAL_H
#define GLYPH_TEXT_INTERNAL_H

/* Recognize the UTF-8 punctuation used by the UI. Leave all other bytes
 * alone so the bitmap renderer still accepts its single-byte character set. */
static inline int next_text_char(const char **text)
{
    const unsigned char *p = (const unsigned char *)*text;
    if (p[0] == 0xe2 && p[1] == 0x80 && (p[2] == 0x94 || p[2] == 0xa6)) {
        *text += 3;
        return p[2] == 0x94 ? 0x2014 : 0x2026;
    }
    (*text)++;
    return p[0];
}

#endif
