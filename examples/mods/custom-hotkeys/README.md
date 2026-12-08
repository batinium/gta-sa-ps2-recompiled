# custom-hotkeys

A template for choosing keys. F11 counts, Shift+F11 resets, Keypad 1 + 2 is a chord, Keypad 0 stops the key log
(`lua log custom-hotkeys`). Vehicle enter and exit toasts show the derived events.

Picking keys: avoid the ones the game and its menus own (see the comment at the top of `main.lua`). F5 > Mods > Mod keys lists
every key the loaded mods bind and warns about clashes. Key names are the ones `keys.down` accepts: letters, digits, `F1`..`F12`,
`Keypad 0`..`Keypad 9`, `Home`, `End`, `Page Up`, `Delete`, `[`, `]`, `,`, `.`, `-`, `=`, `Space`, `Shift`, `Ctrl`, `Alt`.
