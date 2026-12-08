# Launcher languages

The launcher's texts are written in English in the code and looked up with `tr("...")`. A language is one file here,
`<code>.lang` (`es.lang`, `pt-BR.lang`), built into the launcher. To add or fix one:

1. `python3 tools/i18n.py extract` refreshes `en.lang`, the template with every text.
2. Copy it to `<code>.lang`, set `@code` and `@name` (the language's own name), write the translation after the tab.
3. `python3 tools/i18n.py check` lists texts that are missing, no longer used, or whose `{0}` `{1}` placeholders differ.
   It fails (exit 1) when a language lacks a text, so a new `tr()` text needs its line in every language file (a name or
   version that stays the same is written twice); `--allow-missing` only lists them, for a new language in progress.
   `tests/tools/test_i18n.py` (part of `python3 -m unittest discover -s tests/tools`) runs the same check.
4. Try it without rebuilding: put the file in `<data folder>/lang/` (it replaces the built-in one), start the launcher with
   `SA_LANG=<code>` or pick it on the Language tab. A missing text shows in English.

Placeholders (`{0}`, `{1}`) stand for values the launcher puts in (a name, a number): keep them, they can move.
`\n` is a line break. Do not translate file names, `sa.ini`, key names or environment variables.

## Tone (English, and what translations should keep)

Short, plain, friendly, second person. Say what happened and what to do next. No "please", no "the launcher will", no
passive voice where "you" works, no jargon where a common word does. Sentence case. Errors: what went wrong in plain words,
then the fix. Buttons are verbs ("Build the game", "Choose your disc"), not "OK".

Fonts: the launcher's fonts cover Latin, Cyrillic and Greek scripts. Chinese, Japanese, Korean, Arabic, Hebrew and Indic
scripts need font support that is not there yet.
