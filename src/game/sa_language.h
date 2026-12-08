// [sa] The game's text language, chosen outside the game (sa.ini `game.language`, the launcher, F2 > Game > Language).
//
// The PS2 disc has five text tables (American, French, German, Italian, Spanish) and keeps the language in one byte,
// FrontEndMenuManager.m_nPrefsLanguage (0x6FF9CC), which the save's options overwrite when a game is loaded. Three
// functions read it: CText::Load (0x18DF90: which TEXT/<LANG>.GXT to open, and the font's character set), the
// mission-table loader (0x18E7F0) and the text-dependent helper at 0x2A8820. A chosen language is written into the byte
// at the entry of each of them, so the table, the font set and the text mods (sa_textmod follows the byte) all see it.
//
// Values: 0 Auto (nothing is hooked: whatever the game / save has), 1 American, 2 French, 3 German, 4 Italian, 5 Spanish.
// The value is read once at start (a change in the menu applies at the next start). SA_LANGUAGE sets it for a run
// (0 = Auto = the game's own behaviour); control command `language`.
#pragma once

class PS2Runtime;

namespace sa::language
{
    // the language at start (0 Auto, 1..5), from settings; call before install()
    void setChoice(int choice);
    int choice();
    // main thread, after the ELF is loaded: hooks the three readers and adds the `language` command (nothing hooked when Auto)
    void install(PS2Runtime &runtime);
}
