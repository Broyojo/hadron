## plain-hid

manifest SMI/2013/WindowsSettings highResolutionScrollingAware: none (14007)
manifest SMI/2013/WindowsSettings ultraHighResolutionScrollingAware: none (14007)
manifest SMI/2017/WindowsSettings highResolutionScrollingAware: none (14007)
manifest SMI/2017/WindowsSettings ultraHighResolutionScrollingAware: none (14007)

| # | gesture | messages (down + after lift) | deltas | sum | notches added up | delta/120 per message | interval ms (median) | last message after lift ms | raw input wheel |
|---|---|---|---|---|---|---|---|---|---|
| 1 | slow 10 mm/1 s | 24 (23 + 1) | 4 4 5 4 5 4 4 5 ... 4 5 4 44 | 145 | 1.21 | 0 | 23.5 | 1 | 33 msgs, sum 145 |
| 2 | slow 3 mm/0.5 s | 5 (5 + 0) | 4 4 5 4 5 | 22 | 0.18 | 0 | 40.0 | -15 | 5 msgs, sum 22 |
| 3 | 30 mm/300 ms | 42 (34 + 8) | 194 39 40 40 39 40 40 39 ... 22 13 9 5 | 1733 | 14.44 | 1 | 8.3 | 123 | 42 msgs, sum 1733 |
| 4 | 30 mm/400 ms eased stop | 38 (38 + 0) | 136 27 31 30 31 40 35 40 ... 17 18 4 5 | 1424 | 11.87 | 1 | 8.0 | -20 | 39 msgs, sum 1424 |
| 5 | fling 60 mm/150 ms | 69 (13 + 56) | 471 181 207 239 260 291 317 349 ... 17 9 5 4 | 27957 | 232.97 | 201 | 15.9 | 894 | 70 msgs, sum 27957 |
| 6 | 80 mm/200 ms | 58 (24 + 34) | 533 269 265 269 264 269 265 264 ... 26 18 13 5 | 15544 | 129.53 | 109 | 15.8 | 549 | 58 msgs, sum 15544 |
| 7 | up 30 mm/300 ms | 42 (34 + 8) | -194 -39 -40 -40 -39 -40 -40 -39 ... -18 -8 -5 -4 | -1719 | -14.32 | -1 | 8.2 | 133 | 42 msgs, sum -1719 |
| 8 | sideways 30 mm/300 ms | 42 (34 + 8) | -198 -40 -39 -40 -35 -40 -40 -39 ... -22 -13 -9 -5 | -1733 | -14.44 | -1 | 8.4 | 122 | 42 msgs, sum -1733 |

## win7-hid

manifest SMI/2013/WindowsSettings highResolutionScrollingAware: none (14007)
manifest SMI/2013/WindowsSettings ultraHighResolutionScrollingAware: none (14007)
manifest SMI/2017/WindowsSettings highResolutionScrollingAware: none (14007)
manifest SMI/2017/WindowsSettings ultraHighResolutionScrollingAware: none (14007)

| # | gesture | messages (down + after lift) | deltas | sum | notches added up | delta/120 per message | interval ms (median) | last message after lift ms | raw input wheel |
|---|---|---|---|---|---|---|---|---|---|
| 1 | slow 10 mm/1 s | 33 (33 + 0) | 4 4 5 4 5 4 4 5 ... 5 4 5 4 | 145 | 1.21 | 0 | 23.9 | -15 | 33 msgs, sum 145 |
| 2 | slow 3 mm/0.5 s | 5 (5 + 0) | 4 4 5 4 5 | 22 | 0.18 | 0 | 40.6 | -14 | 5 msgs, sum 22 |
| 3 | 30 mm/300 ms | 41 (34 + 7) | 194 39 40 40 39 40 40 39 ... 27 17 14 9 | 1733 | 14.44 | 1 | 8.3 | 114 | 41 msgs, sum 1733 |
| 4 | 30 mm/400 ms eased stop | 39 (39 + 0) | 136 27 31 30 31 40 35 40 ... 13 9 5 4 | 1437 | 11.97 | 1 | 7.8 | -15 | 39 msgs, sum 1437 |
| 5 | fling 60 mm/150 ms | 69 (14 + 55) | 471 181 207 239 260 291 317 349 ... 26 13 14 4 | 27838 | 231.98 | 199 | 16.0 | 878 | 69 msgs, sum 27838 |
| 6 | 80 mm/200 ms | 59 (24 + 35) | 533 269 265 269 264 269 265 264 ... 22 18 13 4 | 15517 | 129.31 | 108 | 15.8 | 557 | 59 msgs, sum 15517 |
| 7 | up 30 mm/300 ms | 42 (34 + 8) | -194 -39 -40 -40 -39 -40 -40 -39 ... -18 -13 -5 -4 | -1737 | -14.47 | -1 | 8.3 | 132 | 42 msgs, sum -1737 |
| 8 | sideways 30 mm/300 ms | 41 (35 + 6) | -211 -40 -40 -39 -40 -35 -40 -40 ... -31 -18 -13 -9 | -1746 | -14.55 | -1 | 8.1 | 85 | 41 msgs, sum -1746 |

## win10-hid

manifest SMI/2013/WindowsSettings highResolutionScrollingAware: none (14007)
manifest SMI/2013/WindowsSettings ultraHighResolutionScrollingAware: none (14007)
manifest SMI/2017/WindowsSettings highResolutionScrollingAware: none (14007)
manifest SMI/2017/WindowsSettings ultraHighResolutionScrollingAware: none (14007)

| # | gesture | messages (down + after lift) | deltas | sum | notches added up | delta/120 per message | interval ms (median) | last message after lift ms | raw input wheel |
|---|---|---|---|---|---|---|---|---|---|
| 1 | slow 10 mm/1 s | 33 (33 + 0) | 4 4 5 4 5 4 4 5 ... 5 4 5 4 | 145 | 1.21 | 0 | 23.9 | -14 | 33 msgs, sum 145 |
| 2 | slow 3 mm/0.5 s | 5 (5 + 0) | 4 4 5 4 5 | 22 | 0.18 | 0 | 41.1 | -1 | 5 msgs, sum 22 |
| 3 | 30 mm/300 ms | 36 (28 + 8) | 194 39 40 40 39 40 40 39 ... 18 9 4 5 | 1724 | 14.37 | 3 | 7.5 | 133 | 42 msgs, sum 1724 |
| 4 | 30 mm/400 ms eased stop | 34 (34 + 0) | 136 27 26 35 36 35 35 40 ... 9 9 4 5 | 1424 | 11.87 | 2 | 7.8 | -24 | 39 msgs, sum 1424 |
| 5 | fling 60 mm/150 ms | 70 (14 + 56) | 471 181 207 239 260 291 317 349 ... 18 13 4 5 | 27847 | 232.06 | 199 | 15.9 | 889 | 70 msgs, sum 27847 |
| 6 | 80 mm/200 ms | 56 (21 + 35) | 533 534 269 264 269 529 494 512 ... 35 22 13 5 | 30828 | 256.90 | 230 | 15.9 | 567 | 63 msgs, sum 30828 |
| 7 | up 30 mm/300 ms | 41 (33 + 8) | -194 -79 -40 -39 -40 -40 -39 -40 ... -22 -13 -5 -4 | -1728 | -14.40 | -1 | 8.3 | 125 | 42 msgs, sum -1728 |
| 8 | sideways 30 mm/300 ms | 42 (34 + 8) | -198 -40 -39 -40 -35 -40 -40 -39 ... -22 -17 -9 -5 | -1733 | -14.44 | -1 | 8.1 | 138 | 42 msgs, sum -1733 |

## ultratrue13-hid

manifest SMI/2013/WindowsSettings highResolutionScrollingAware: none (14007)
manifest SMI/2013/WindowsSettings ultraHighResolutionScrollingAware: true
manifest SMI/2017/WindowsSettings highResolutionScrollingAware: none (14007)
manifest SMI/2017/WindowsSettings ultraHighResolutionScrollingAware: none (14007)

| # | gesture | messages (down + after lift) | deltas | sum | notches added up | delta/120 per message | interval ms (median) | last message after lift ms | raw input wheel |
|---|---|---|---|---|---|---|---|---|---|
| 1 | slow 10 mm/1 s | 33 (33 + 0) | 4 4 5 4 5 4 4 5 ... 5 4 5 4 | 145 | 1.21 | 0 | 23.9 | -13 | 33 msgs, sum 145 |
| 2 | slow 3 mm/0.5 s | 5 (5 + 0) | 4 4 5 4 5 | 22 | 0.18 | 0 | 40.4 | -15 | 5 msgs, sum 22 |
| 3 | 30 mm/300 ms | 43 (34 + 9) | 194 39 40 40 39 40 40 39 ... 17 14 4 5 | 1733 | 14.44 | 1 | 8.3 | 129 | 43 msgs, sum 1733 |
| 4 | 30 mm/400 ms eased stop | 39 (39 + 0) | 136 27 31 30 31 40 35 40 ... 13 5 8 5 | 1424 | 11.87 | 1 | 8.2 | -15 | 39 msgs, sum 1424 |
| 5 | fling 60 mm/150 ms | 80 (10 + 70) | 471 181 296 282 256 1001 582 1323 ... 67 39 27 4 | 147407 | 1228.39 | 1196 | 15.9 | 1095 | 83 msgs, sum 147407 |
| 6 | 80 mm/200 ms | 59 (24 + 35) | 533 269 265 269 264 269 265 264 ... 18 9 8 5 | 15447 | 128.72 | 106 | 15.9 | 557 | 59 msgs, sum 15447 |
| 7 | up 30 mm/300 ms | 42 (34 + 8) | -194 -39 -40 -40 -39 -40 -40 -39 ... -18 -13 -9 -4 | -1728 | -14.40 | -1 | 8.1 | 125 | 42 msgs, sum -1728 |
| 8 | sideways 30 mm/300 ms | 42 (34 + 8) | -198 -40 -39 -40 -35 -40 -40 -39 ... -22 -18 -9 -4 | -1728 | -14.40 | -1 | 8.2 | 119 | 42 msgs, sum -1728 |

## hires13-hid

manifest SMI/2013/WindowsSettings highResolutionScrollingAware: true
manifest SMI/2013/WindowsSettings ultraHighResolutionScrollingAware: none (14007)
manifest SMI/2017/WindowsSettings highResolutionScrollingAware: none (14007)
manifest SMI/2017/WindowsSettings ultraHighResolutionScrollingAware: none (14007)

| # | gesture | messages (down + after lift) | deltas | sum | notches added up | delta/120 per message | interval ms (median) | last message after lift ms | raw input wheel |
|---|---|---|---|---|---|---|---|---|---|
| 1 | slow 10 mm/1 s | 3 (3 + 0) | 40 40 40 | 120 | 1.00 | 0 | 205.0 | -124 | 3 msgs, sum 120 |
| 2 | slow 3 mm/0.5 s | 0 (0 + 0) | - | 0 | 0.00 | 0 | 0.0 | 0 | 0 msgs, sum 0 |
| 3 | 30 mm/300 ms | 38 (33 + 5) | 160 40 40 40 40 40 40 40 ... 80 40 40 40 | 1720 | 14.33 | 1 | 8.2 | 107 | 39 msgs, sum 1720 |
| 4 | 30 mm/400 ms eased stop | 31 (31 + 0) | 120 40 40 40 40 40 40 40 ... 40 40 40 40 | 1400 | 11.67 | 1 | 8.3 | -34 | 31 msgs, sum 1400 |
| 5 | fling 60 mm/150 ms | 66 (14 + 52) | 440 200 200 240 240 320 320 320 ... 40 40 40 40 | 27800 | 231.67 | 209 | 15.9 | 828 | 66 msgs, sum 27800 |
| 6 | 80 mm/200 ms | 52 (16 + 36) | 520 280 240 280 280 800 1040 560 ... 80 80 40 40 | 30440 | 253.67 | 236 | 15.9 | 588 | 57 msgs, sum 30440 |
| 7 | up 30 mm/300 ms | 39 (34 + 5) | -160 -40 -40 -40 -40 -40 -40 -40 ... -40 -40 -40 -40 | -1720 | -14.33 | -1 | 8.2 | 115 | 39 msgs, sum -1720 |
| 8 | sideways 30 mm/300 ms | 38 (33 + 5) | -160 -40 -40 -40 -40 -40 -40 -40 ... -40 -40 -40 -40 | -1720 | -14.33 | -1 | 8.4 | 122 | 39 msgs, sum -1720 |

## hiresultrafalse13-hid

manifest SMI/2013/WindowsSettings highResolutionScrollingAware: true
manifest SMI/2013/WindowsSettings ultraHighResolutionScrollingAware: false
manifest SMI/2017/WindowsSettings highResolutionScrollingAware: none (14007)
manifest SMI/2017/WindowsSettings ultraHighResolutionScrollingAware: none (14007)

| # | gesture | messages (down + after lift) | deltas | sum | notches added up | delta/120 per message | interval ms (median) | last message after lift ms | raw input wheel |
|---|---|---|---|---|---|---|---|---|---|
| 1 | slow 10 mm/1 s | 3 (3 + 0) | 40 40 40 | 120 | 1.00 | 0 | 200.8 | -126 | 3 msgs, sum 120 |
| 2 | slow 3 mm/0.5 s | 0 (0 + 0) | - | 0 | 0.00 | 0 | 0.0 | 0 | 0 msgs, sum 0 |
| 3 | 30 mm/300 ms | 39 (34 + 5) | 160 40 40 40 40 40 40 40 ... 40 40 40 40 | 1760 | 14.67 | 1 | 8.1 | 126 | 39 msgs, sum 1760 |
| 4 | 30 mm/400 ms eased stop | 31 (31 + 0) | 120 40 40 40 40 40 40 40 ... 40 40 40 40 | 1400 | 11.67 | 1 | 8.2 | -47 | 31 msgs, sum 1400 |
| 5 | fling 60 mm/150 ms | 66 (14 + 52) | 440 200 200 240 240 320 320 320 ... 40 40 40 40 | 27800 | 231.67 | 210 | 15.9 | 827 | 66 msgs, sum 27800 |
| 6 | 80 mm/200 ms | 55 (24 + 31) | 520 280 240 280 280 240 280 240 ... 80 40 40 40 | 15400 | 128.33 | 113 | 15.8 | 496 | 55 msgs, sum 15400 |
| 7 | up 30 mm/300 ms | 39 (34 + 5) | -160 -40 -40 -40 -40 -40 -40 -40 ... -40 -40 -40 -40 | -1720 | -14.33 | -1 | 8.1 | 111 | 39 msgs, sum -1720 |
| 8 | sideways 30 mm/300 ms | 39 (34 + 5) | -160 -40 -40 -40 -40 -40 -40 -40 ... -40 -40 -40 -40 | -1720 | -14.33 | -1 | 8.1 | 108 | 39 msgs, sum -1720 |

## ultrafalse13-hid

manifest SMI/2013/WindowsSettings highResolutionScrollingAware: none (14007)
manifest SMI/2013/WindowsSettings ultraHighResolutionScrollingAware: false
manifest SMI/2017/WindowsSettings highResolutionScrollingAware: none (14007)
manifest SMI/2017/WindowsSettings ultraHighResolutionScrollingAware: none (14007)

| # | gesture | messages (down + after lift) | deltas | sum | notches added up | delta/120 per message | interval ms (median) | last message after lift ms | raw input wheel |
|---|---|---|---|---|---|---|---|---|---|
| 1 | slow 10 mm/1 s | 1 (1 + 0) | 120 | 120 | 1.00 | 1 | 0.0 | -127 | 1 msgs, sum 120 |
| 2 | slow 3 mm/0.5 s | 0 (0 + 0) | - | 0 | 0.00 | 0 | 0.0 | 0 | 0 msgs, sum 0 |
| 3 | 30 mm/300 ms | 14 (12 + 2) | 120 120 120 120 120 120 120 120 120 120 120 120 120 120 | 1680 | 14.00 | 14 | 24.0 | 69 | 14 msgs, sum 1680 |
| 4 | 30 mm/400 ms eased stop | 11 (11 + 0) | 120 120 120 120 120 120 120 120 120 120 120 | 1320 | 11.00 | 11 | 3.0 | -79 | 11 msgs, sum 1320 |
| 5 | fling 60 mm/150 ms | 71 (13 + 58) | 360 240 240 240 240 240 360 720 ... 120 120 120 120 | 36240 | 302.00 | 302 | 16.0 | 957 | 72 msgs, sum 36240 |
| 6 | 80 mm/200 ms | 52 (24 + 28) | 480 240 240 360 240 240 240 240 ... 120 120 120 120 | 15360 | 128.00 | 128 | 15.8 | 477 | 52 msgs, sum 15360 |
| 7 | up 30 mm/300 ms | 14 (12 + 2) | -120 -120 -120 -120 -120 -120 -120 -120 -120 -120 -120 -120 -120 -120 | -1680 | -14.00 | -14 | 24.2 | 72 | 14 msgs, sum -1680 |
| 8 | sideways 30 mm/300 ms | 14 (12 + 2) | -120 -120 -120 -120 -120 -120 -120 -120 -120 -120 -120 -120 -120 -120 | -1680 | -14.00 | -14 | 24.1 | 32 | 14 msgs, sum -1680 |

## plain, rev1

| # | gesture | messages (down + after lift) | deltas | sum | notches added up | delta/120 per message | interval ms (median) | last message after lift ms | raw input wheel |
|---|---|---|---|---|---|---|---|---|---|
| 1 | slow 10 mm/1 s | 33 (33 + 0) | -4 -4 -5 -4 -5 -4 -4 -5 ... -5 -4 -5 -4 | -145 | -1.21 | 0 | 23.6 | -23 | 33 msgs, sum -145 |
| 2 | 30 mm/300 ms | 42 (34 + 8) | -198 -40 -39 -40 -35 -40 -40 -39 ... -18 -13 -5 -4 | -1728 | -14.40 | -1 | 8.2 | 127 | 42 msgs, sum -1728 |
| 3 | up 30 mm/300 ms | 42 (34 + 8) | 198 40 39 40 35 40 40 39 ... 22 18 9 4 | 1728 | 14.40 | 1 | 8.2 | 120 | 42 msgs, sum 1728 |

## plain, lines1

| # | gesture | messages (down + after lift) | deltas | sum | notches added up | delta/120 per message | interval ms (median) | last message after lift ms | raw input wheel |
|---|---|---|---|---|---|---|---|---|---|
| 1 | slow 10 mm/1 s | 33 (33 + 0) | 4 4 5 4 5 4 4 5 ... 5 4 5 4 | 145 | 1.21 | 0 | 23.8 | -22 | 33 msgs, sum 145 |
| 2 | 30 mm/300 ms | 41 (34 + 7) | 194 39 40 40 39 40 40 39 ... 27 22 9 9 | 1733 | 14.44 | 1 | 8.8 | 115 | 41 msgs, sum 1733 |
| 3 | up 30 mm/300 ms | 42 (34 + 8) | -194 -39 -40 -40 -39 -40 -40 -39 ... -18 -13 -4 -5 | -1724 | -14.37 | -1 | 8.2 | 128 | 42 msgs, sum -1724 |

## plain, lines10

| # | gesture | messages (down + after lift) | deltas | sum | notches added up | delta/120 per message | interval ms (median) | last message after lift ms | raw input wheel |
|---|---|---|---|---|---|---|---|---|---|
| 1 | slow 10 mm/1 s | 33 (33 + 0) | 4 4 5 4 5 4 4 5 ... 5 4 5 4 | 145 | 1.21 | 0 | 23.8 | -16 | 33 msgs, sum 145 |
| 2 | 30 mm/300 ms | 35 (25 + 10) | 194 39 40 40 39 40 40 39 ... 62 35 13 5 | 3919 | 32.66 | 17 | 8.5 | 145 | 39 msgs, sum 3919 |
| 3 | up 30 mm/300 ms | 42 (34 + 8) | -194 -39 -40 -40 -39 -40 -40 -39 ... -17 -13 -5 -4 | -1719 | -14.32 | -1 | 8.1 | 132 | 42 msgs, sum -1719 |

## plain, lines3

| # | gesture | messages (down + after lift) | deltas | sum | notches added up | delta/120 per message | interval ms (median) | last message after lift ms | raw input wheel |
|---|---|---|---|---|---|---|---|---|---|
| 1 | slow 10 mm/1 s | 33 (33 + 0) | 4 4 5 4 5 4 4 5 ... 5 4 5 4 | 145 | 1.21 | 0 | 23.9 | -15 | 33 msgs, sum 145 |
| 2 | 30 mm/300 ms | 42 (34 + 8) | 194 39 40 40 39 40 40 39 ... 18 9 4 5 | 1724 | 14.37 | 1 | 8.3 | 130 | 42 msgs, sum 1724 |
| 3 | up 30 mm/300 ms | 42 (34 + 8) | -194 -39 -40 -40 -39 -40 -40 -39 ... -22 -13 -5 -4 | -1728 | -14.40 | -1 | 8.5 | 124 | 42 msgs, sum -1728 |

## plain, pointer

| # | gesture | messages (down + after lift) | deltas | sum | notches added up | delta/120 per message | interval ms (median) | last message after lift ms | raw input wheel |
|---|---|---|---|---|---|---|---|---|---|
| 1 | slow 10 mm/1 s | 32 (32 + 0) | 4 4 5 4 5 4 4 5 ... 4 5 4 5 | 141 | 1.18 | 0 | 23.4 | -225 | 32 msgs, sum 141 |
| 2 | 30 mm/300 ms | 41 (33 + 8) | 233 40 40 39 40 40 39 36 ... 22 18 9 4 | 1728 | 14.40 | 1 | 8.3 | 118 | 42 msgs, sum 1728 |
| 3 | up 30 mm/300 ms | 42 (34 + 8) | -194 -39 -40 -40 -39 -40 -40 -39 ... -18 -9 -4 -5 | -1724 | -14.37 | -1 | 8.0 | 127 | 42 msgs, sum -1724 |

