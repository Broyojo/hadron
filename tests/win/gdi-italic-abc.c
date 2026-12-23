/* Whether GDI's A and B widths hold a simulated italic glyph's ink (findings #135). Tahoma has no
 * italic, so CreateFont(..., italic) makes GDI slant the upright glyphs, which moves descenders
 * left and ascenders right of the outline's own side bearings. On Windows the A and B widths are
 * the slanted glyph's black box (A = GetGlyphOutline's origin x, B = its black box width), so a
 * program that caches each glyph in a cell of B pixels at A gets all of it. Wine measured the
 * upright glyph, and Source's captions (all of GLaDOS's lines are italic) lost the bottom left of
 * their descenders and the top right of their ascenders.
 *
 * For each character and size, draws it with ExtTextOut, finds the drawn pixels, and checks that
 * they lie in [A, A + B) from the pen and that A and B match the black box. Prints each case;
 * exits non-zero on a failure.
 * Windows 11 (build 26300, Tahoma italic): every case passes.
 *
 * Usage: gdi-italic-abc.exe [face]
 * Build: i686-w64-mingw32-clang -O2 gdi-italic-abc.c -o gdi-italic-abc.exe -lgdi32 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#ifndef ARRAY_SIZE
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#endif

int main(int argc, char **argv)
{
    static const int heights[] = {13, 26, 40, 52, 80};
    static const WCHAR chars[] = L"fgjpqyFTW";
    const char *face = argc > 1 ? argv[1] : "Tahoma";
    MAT2 identity = {{0, 1}, {0, 0}, {0, 0}, {0, 1}};
    HDC dc = CreateCompatibleDC(NULL);
    int failures = 0;
    unsigned int h, i;

    SetBkColor(dc, 0);
    SetTextColor(dc, RGB(255, 255, 255));
    SetBkMode(dc, OPAQUE);
    for (h = 0; h < ARRAY_SIZE(heights); h++)
    {
        int height = heights[h], W = height * 4, H = height * 3;
        const int ox = height, oy = height / 2;
        BITMAPINFO bi = {{sizeof(bi.bmiHeader), W, -H, 1, 32, BI_RGB}};
        void *bits;
        HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
        HFONT font = CreateFontA(-height, 0, 0, 0, FW_NORMAL, TRUE, FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                                 DEFAULT_PITCH, face);
        HGDIOBJ old_bmp = SelectObject(dc, bmp), old_font = SelectObject(dc, font);

        for (i = 0; chars[i]; i++)
        {
            ABC abc;
            GLYPHMETRICS gm;
            int x, y, minx = W, maxx = -1, ok;

            GetCharABCWidthsW(dc, chars[i], chars[i], &abc);
            GetGlyphOutlineW(dc, chars[i], GGO_METRICS, &gm, 0, NULL, &identity);
            memset(bits, 0, W * H * 4);
            ExtTextOutW(dc, ox, oy, 0, NULL, &chars[i], 1, NULL);
            GdiFlush();
            for (y = 0; y < H; y++)
                for (x = 0; x < W; x++)
                    if (((DWORD *)bits)[y * W + x] & 0xff)
                    {
                        if (x < minx) minx = x;
                        if (x > maxx) maxx = x;
                    }
            minx -= ox;
            maxx -= ox;
            ok = minx >= abc.abcA && maxx < abc.abcA + (int)abc.abcB
                 && abc.abcA == gm.gmptGlyphOrigin.x && abc.abcB == gm.gmBlackBoxX;
            printf("%s %2d '%lc': ABC %3d %3u %3d, black box %3u at %3ld, ink %3d..%3d\n",
                   ok ? "ok  " : "FAIL", height, chars[i], abc.abcA, abc.abcB, abc.abcC,
                   gm.gmBlackBoxX, gm.gmptGlyphOrigin.x, minx, maxx);
            if (!ok) failures++;
        }
        SelectObject(dc, old_font);
        SelectObject(dc, old_bmp);
        DeleteObject(font);
        DeleteObject(bmp);
    }
    printf("%d failures\n", failures);
    return failures != 0;
}
