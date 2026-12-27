# Fan translations: fonts and character sets

Status: **design note, nothing of this is built.** It answers one question: what would it take to show a fan translation
(Russian, Polish, Czech, Hungarian, Turkish, Chinese / Japanese / Korean, Arabic) in the console game, whose font and text
format were made for English, French, German, Italian and Spanish. What the game does today is in
[MODS.md](MODS.md) "Text" and [SETTINGS.md](SETTINGS.md) "Game language". Statements about the console font's layout that were
not read from a running game are marked **(to verify)**; statements about what fan packs ship are from the packs' usual layout
and have not been checked against specific downloads here.

## What exists today

- **Text path.** The game's `CText::Get` is hooked: a mod's `.fxt` or PC `.gxt` is merged by key over the disc's table
  (`src/game/sa_textmod.cpp`), the disc file is never changed. The language comes from the game's own language variable, which
  `src/game/sa_language.cpp` can force (Auto, American, French, German, Italian, Spanish). A table of a European disc in the
  `languages` folder is served as that disc's file; one of the PC version is converted first (button prompts, `src/core/text/gxt.h`).
- **Adding a language by hand.** The launcher's Game language panel ("Add a language") copies a `.gxt` table you pick into the
  `languages` folder as the file of one of the four spare slots and keeps the name you give it in `languages/names.ini`. This is
  today's form of the "language slot" below: the table can be any 8-bit text in the console layout (a translation made for the PS2
  or the PC game), but its letters must fit the slot's character set, so a Portuguese table goes in the Spanish or French slot.
- **Characters.** The console's text is 8 bit: the GXT header says version 4, 8 bits per character, and the font drawing code
  reads single bytes. The mod layer maps text to the console font's bytes: ASCII `0x20-0x7E` as is, the Latin accents of the
  five languages in `0x80-0xAF` (48 slots, checked against the Spanish table), `¡` as `^`. Everything else is folded to
  Latin (`å` to `a`), Cyrillic is transliterated, the rest becomes `?` (counted in the mod's report).
- **A GXT of another language** (`russian.gxt`, `polish.gxt`) is listed as "not used": the console game has no such language,
  and its font has no glyphs for it.
- **Textures.** The texture layer replaces any disc texture by name from a loose image or a PC `.txd`, at any size
  (MODS.md "Textures"). The disc's `FONTS.TXD` is a dictionary like the others (its palette is plain white, the game tints it),
  so a replacement of a font sheet needs no new loader.

## The limits

| Layer | Limit | Consequence |
|---|---|---|
| GXT on the console | 8-bit characters, one byte per glyph | at most 256 codes in total, minus control codes; no Unicode, no multi-byte text |
| Font sheet | a fixed grid of glyph cells, one texture per font style (to verify: how many sheets, cell size, columns) | a new letter needs a cell; the cell a code points at is fixed by the game's code |
| Width table | the proportional width of each glyph is a table in the game's data, not in the texture (the PC game has a `fonts.dat` for this; the console reads its own `DATA/FONTS.DAT` into `CFont::Size` at 0x7C23C0: 210 bytes a font, two fonts) | a new glyph without a width is drawn with the width of what was there; Cyrillic letters are wider than the Latin ones they replace |
| Per-language font set | one helper (`0x002A8820`, see `sa_language.cpp`) reads the language to pick the font's set | the game may switch width tables by language; to verify what the five languages share |
| Line breaking, `~tokens~` | work on bytes; the host layer already rewrites the button tokens | a multi-byte scheme would break wrapping unless the measuring functions are changed too |

So there are two honest routes: **fit the language into 8 bits** (Latin-script languages and Russian) or **leave the
game's font and draw the text another way** (CJK, Arabic, and anything that wants a real Unicode font).

## What fan translations ship

From the usual layout of the PC packs (to verify with a real pack before building):

1. **A replacement `.gxt`** in the PC game's GXT format. The PC game's own GXT is 8-bit too (this repository already reads it).
   Fan packs for Russian, Polish, Czech, Hungarian and Turkish mostly stay 8-bit: the translator picks a codepage and **reuses
   code points** that the original font draws as rarely needed letters, so the text is just bytes and the pack's font draws the
   right letters at those codes. The same byte therefore means different letters in different packs. The text file alone is
   unreadable without its font.
2. **A replacement font:** `models/fonts.txd` (the PC game's font sheets) and often `fonts.dat` (widths), sometimes `gta_sa.set`
   or a plug-in. A PC `fonts.txd` uses the console's grid (16 columns, rows of 5/64 of the height), so its sheets go in as they are. A cell the mod leaves blank keeps the game's own glyph (`SA_FONT_FILL=0`: not). The wanted stars are `]`, a star in the console's first sheet and in the PC's second: the mod's own star is copied into the first, else the game's is used (`SA_FONT_STAR=0`: not).
3. **Plug-ins** for the languages that do not fit 8 bits: Chinese, Japanese and Korean packs use an ASI plug-in that
   treats a lead byte as the first half of a two-byte code and swaps in a large glyph atlas; Arabic needs right-to-left order and
   letter joining as well. These are code for the PC executable and cannot run here.

The first kind is usable; the second is usable after conversion; the third has to be re-made for this game.

## Can our texture and font path load them?

| Part | Today | Gap |
|---|---|---|
| A replacement GXT (8-bit, PC format) | merged by key, but only for the five console languages; a language the console lacks is "not used" | a language slot that a mod may declare, with its own name, table and character set |
| A replacement font sheet | the texture layer replaces a disc texture by name at any size; a PC `.txd` named after the disc dictionary (`fonts.txd`) is accepted by name | the grid is the console's (checked with one PC pack, The Dark Knight Begins); a pack with more letters than the grid holds still needs its own cells |
| Glyph widths | a mod's `data/fonts.dat` replaces the disc's; without one, letters clearly wider than the game's take their width from the sheet (`SA_FONT_WIDTH`, [MODS.md](MODS.md)) | a PC `fonts.dat` is read as the disc's (same keys; not checked with a pack that ships one) |
| Byte to letter mapping | `sa_textmod.cpp` knows one fixed table (`kHi`) for `0x80-0xAF` | a per-pack table `unicode -> byte`, taken from a small file in the mod (`charset` list), used both ways (UTF-8 text in, the `textmod get` report out) |
| Which codes are free | unknown: only `0x20-0x7E` and `0x80-0xAF` are known to be glyphs | find what the sheet holds at `0xB0-0xFF` and whether the code reads past a limit **(to verify)** |

Nothing in the PC game's data can be copied in: a pack ships its own font and text, the user installs it as a mod, as with any
other mod. This repository ships no font of any translation.

## Plan

Effort in working sessions, with a hidden-run check each; the numbers are guesses.

**Stage 1 - find out (0.5 session, no risk).** With a real disc (hidden run): list `FONTS.TXD`'s textures and sizes through
`texmod probe`, grab a font sheet through the GS dump to see the grid, find which code points the print function accepts above
`0xAF`, and find the width table (watch the reads in the hook of `0x002A78A0`, the string width function). Output: the real sheet
layout, the number of free codes, the table's address. This decides everything below.

**Stage 2 - Latin-script languages in the free slots (2-3 sessions, low-medium risk).** Polish, Czech, Hungarian, Turkish and
Romanian need 10-20 extra letters each, which fit if the sheet has free cells.
1. A mod file `text/charset.txt` (or in the `.gxt`'s folder): one line `U+0105 0xB0` per letter.
2. `sa_textmod.cpp`: `putGame` / `gameToUtf8` use the active mod's table before the fixed one; the report counts them.
3. A sheet replacement (loose PNG by the disc texture's name, same grid) drawn by whoever makes the pack; a tool
   `tools/` script cuts a PC `fonts.txd` or a TrueType font into the console grid for a charset list, so a pack author can make one.
4. Widths: write the table from `charset.txt` columns (`0xB0 width=11`) into the game's table at start, `[sa]` patch, switch
   `SA_FONTMOD=0`. Without it the glyphs are drawn at a wrong spacing but readable.
5. Language slot: a mod may name a language (`polish`), which the language layer then treats as "American table + this mod's
   text", so the menu does not call it unsupported. Risk: the helper at `0x002A8820` may pick a width table per language;
   keep the game on the American set.
Risks: the sheet is full (then drop rarely used console glyphs, such as `æ` or `Ò`, per pack, by letting the charset overwrite
a slot); the width table lives in the executable data and a write is wrong on other builds (only this disc is supported, so
check the bytes before writing).

**Stage 3 - Russian and other alphabets that need 60+ letters (3-4 sessions, medium risk).** An 8-bit pack puts Cyrillic over
the high codes and the Latin accents it does not need. It works with the same machinery as stage 2 when `0x80-0xFF` are all
glyph cells; if the sheet only holds 48 high cells, a second sheet (the console game has several font styles) has to be
re-used for Cyrillic, or the Latin lower case is replaced and the language keeps only capitals' accents. Needs the stage 1 answer.
A converter from the common CP1251-based pack GXT (which this repository already guesses by looking for runs of high bytes) is
mostly the byte table.

**Stage 4 - host-drawn text for CJK, Arabic and big charsets (6-10 sessions, high risk).** The 8-bit pipeline cannot carry
thousands of glyphs. The game already has hooks on the string entry points (`src/game/sa_glyphs.cpp`: print, measure, line
count, line process), so the same place can be used: `textmod` stores the Unicode text on the host side and gives the game an
8-bit stand-in (an index into a side table); the hooks measure and draw the string with a host font (a system or bundled
font, as the launcher and F2 menu already do) instead of the console sheets. Pieces: shaping and right-to-left for Arabic
(a library such as HarfBuzz; new dependency), wrapping and measuring in the host font to match the game's boxes, tint and drop
shadow like the console font, the mission text and subtitles' timing. The console font keeps drawing everything the pack leaves
alone. Risks: line breaking of help boxes and subtitles compute from widths the game thinks it knows; mobile cost; font licence
(only an OFL font may be bundled; the user's own font is fine).

**Stage 5 - docs and the Mod Manager (1 session).** One section in MODS.md "Text" for the pack layout, the Mod Bay detail page
shows the charset, widths and sheet found and what is missing.

## Recommendation

Do stage 1 first; it costs half a session and turns every "to verify" above into a number. If the sheet has the spare cells,
stage 2 serves Polish, Czech, Hungarian and Turkish, the larger part of what people ask for, cheaply and with the existing text
layer. Russian follows with the same machinery. CJK and Arabic need stage 4, which is a feature of its own and should be
decided separately.

## Not covered

Voice and audio of another language, texture-baked text (the menu's pictures, the loading screen's title), the game's pre-rendered
videos, the launcher's own language (a separate setting, see LAUNCHER.md), and the legal side of a pack's font (the user installs it).
