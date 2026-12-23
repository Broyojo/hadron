/* Whether a font drawn without antialiasing is measured as it is drawn (findings #14x). On
 * Windows GetGlyphOutline's GGO_METRICS and GGO_BITMAP give the same black box and origin, and
 * GetCharABCWidths gives A = the origin's x and B = the black box's width, whatever the font's
 * quality. Wine hinted GGO_METRICS (and so the A and B widths) as for a grey glyph while it drew
 * the monochrome one, so for most glyphs of Arial at 10 to 20 pixels they named other columns and
 * rows than the bitmap's: Ultimate Custom Night's tooltips (Clickteam Fusion), which draw each
 * glyph alone and lay them out by these measurements, showed stray dots after every r.
 *
 * Wine also took the black box of a monochrome glyph from the outline's control box, rounded out,
 * which left empty columns: Arial's f at 16 pixels was 5 wide with nothing in its last column
 * (Windows: 4), and the tooltips had a dot next to every f.
 *
 * For each size and printable ASCII character of a NONANTIALIASED_QUALITY font, compares the
 * GGO_METRICS black box with the GGO_BITMAP one and the A and B widths with both, and counts the
 * glyphs whose bitmap has an empty first or last column. Prints each mismatch and the counts;
 * exits non-zero on a mismatch (the empty columns are only counted: Windows has a few).
 * Arial, 1034 glyphs: Windows 11 (build 26300) no mismatch, also at DEFAULT, ANTIALIASED and
 * CLEARTYPE quality, 10 with empty edge columns; Hadron 0.4.2 candidate 900 mismatches, 108 empty;
 * with Wine patches 0090 and 0091 no mismatch, 9 empty.
 *
 * Usage: gdi-mono-metrics.exe [face] [quality]
 * Build: i686-w64-mingw32-clang -O2 gdi-mono-metrics.c -o gdi-mono-metrics.exe -lgdi32 */
#include <stdio.h>
#include <stdlib.h>
#include <windows.h>

int main(int argc, char **argv)
{
    const char *face = argc > 1 ? argv[1] : "Arial";
    int quality = argc > 2 ? atoi(argv[2]) : NONANTIALIASED_QUALITY;
    MAT2 identity = {{0, 1}, {0, 0}, {0, 0}, {0, 1}};
    HDC dc = CreateCompatibleDC(NULL);
    static BYTE bits[1 << 16];
    int height, cases = 0, failures = 0, loose = 0;

    for (height = 10; height <= 20; height++)
    {
        HFONT font = CreateFontA(-height, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, quality, DEFAULT_PITCH, face);
        HGDIOBJ old = SelectObject(dc, font);
        WCHAR c;

        for (c = 0x21; c < 0x7f; c++)
        {
            GLYPHMETRICS bitmap, metrics;
            ABC abc;
            DWORD size, pitch, y;
            BYTE first = 0, last = 0;

            cases++;
            if ((size = GetGlyphOutlineW(dc, c, GGO_BITMAP, &bitmap, sizeof(bits), bits, &identity)) == GDI_ERROR
                || GetGlyphOutlineW(dc, c, GGO_METRICS, &metrics, 0, NULL, &identity) == GDI_ERROR
                || !GetCharABCWidthsW(dc, c, c, &abc))
            {
                printf("FAIL %d '%c': a call failed\n", height, (char)c);
                failures++;
                continue;
            }
            if (metrics.gmBlackBoxX != bitmap.gmBlackBoxX || metrics.gmBlackBoxY != bitmap.gmBlackBoxY
                || metrics.gmptGlyphOrigin.x != bitmap.gmptGlyphOrigin.x
                || metrics.gmptGlyphOrigin.y != bitmap.gmptGlyphOrigin.y
                || metrics.gmCellIncX != bitmap.gmCellIncX
                || abc.abcA != bitmap.gmptGlyphOrigin.x || abc.abcB != bitmap.gmBlackBoxX)
            {
                printf("FAIL %d '%c': bitmap %ux%u at %ld,%ld advance %d; metrics %ux%u at %ld,%ld advance %d; "
                       "ABC %d %u %d\n", height, (char)c,
                       bitmap.gmBlackBoxX, bitmap.gmBlackBoxY, bitmap.gmptGlyphOrigin.x,
                       bitmap.gmptGlyphOrigin.y, bitmap.gmCellIncX,
                       metrics.gmBlackBoxX, metrics.gmBlackBoxY, metrics.gmptGlyphOrigin.x,
                       metrics.gmptGlyphOrigin.y, metrics.gmCellIncX, abc.abcA, abc.abcB, abc.abcC);
                failures++;
            }
            pitch = bitmap.gmBlackBoxY ? size / bitmap.gmBlackBoxY : 0;
            for (y = 0; pitch && y < bitmap.gmBlackBoxY; y++)
            {
                first |= bits[y * pitch] & 0x80;
                last |= bits[y * pitch + (bitmap.gmBlackBoxX - 1) / 8] & (0x80 >> ((bitmap.gmBlackBoxX - 1) % 8));
            }
            if (size && (!first || !last)) loose++;
        }
        SelectObject(dc, old);
        DeleteObject(font);
    }
    printf("%s quality %d: %d of %d glyphs measured otherwise than drawn\n", face, quality, failures, cases);
    printf("%s quality %d: %d of %d glyphs with an empty first or last column\n", face, quality, loose, cases);
    return failures != 0;
}
