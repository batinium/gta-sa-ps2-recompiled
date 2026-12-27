// A release's notes as GitHub shows them: the update panel's "What's new".
//
// The notes are GitHub-flavoured Markdown with some HTML, as written on the release page. What is drawn: headings, paragraphs
// (a line break in the text is a line break, as on GitHub), bullet and numbered lists (nested), bold, italic (drawn upright:
// the launcher's fonts have no italic face), strike-through, inline code and code blocks, links (opened in the browser,
// http and https only), quotes, rules, tables, and the HTML the notes use: <img> (width / height kept as the picture's
// shape), <br>, <b> / <strong> / <i> / <em> / <code> / <a href>, <details> with its <summary> (closed until pressed, as on
// GitHub); other tags are left out, their text kept, entities decoded. No markup is ever shown as text.
//
// Pictures (Markdown ![alt](url) and <img src>) come from model/notes_images.h: fetched only while near the visible part,
// off the UI thread, scaled to the column keeping their shape; a calm box while they load, the alt text when they cannot
// be had (offline). The parse and the layout are kept per text and width: a frame only draws.
#pragma once

#include "core/math.h"

#include <string>
#include <string_view>

namespace screens::notes
{
    // Draws `markdown` at r.x, r.y, r.w wide (r.h is not used) with body text of `bodySize` dp; returns the height used.
    // `idLabel` keeps one view's state (open <details>, the layout) apart from another's.
    float releaseNotes(std::string_view idLabel, const std::string &markdown, core::Rect r, float bodySize);
}
