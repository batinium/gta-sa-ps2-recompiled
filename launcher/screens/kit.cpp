// The pages' small building blocks (shell.h "the pages' small building blocks"): one copy each instead of one per page.
#include "shell.h"
#include "library_wave.h"

#include "model/system.h"
#include "platform/platform.h"
#include "util/update_check.h"

namespace screens
{
    using namespace render;
    using core::mix;
    using core::withAlpha;

    // a translucent card over the backdrop; clicking it does `action`
    bool glassCard(std::string_view idLabel, Rect r, char32_t icon, Color iconColor, std::string_view title, std::string_view line)
    {
        const ui::Interaction in = ui::interact(ui::id(idLabel), r, true);
        ui::Widget &w = *in.w;
        const auto colors = libraryColors(shell.app->settings.libraryPalette);
        const Rect box = r;
        const Color fill = mix(colors.surface, colors.accent, 0.025f + 0.035f * w.hover);
        shadow(box.offset(0, px(3)), theme::shade(.32f), px(10), px(16));
        rectEx(box, fill, fill, px(16), withAlpha(colors.accent, .18f + .14f * w.hover), ui::hairline());
        // the desktop's card is 74 high with its icon 36 down; a finger's is as tall as it is, the icon in the middle
        const bool touch = theme::touchFirst;
        const float cy = touch ? box.cy() : box.y + px(36);
        circle(box.x + px(34), cy, px(16), withAlpha(iconColor, 0.14f));
        drawIcon(kFontIcons, px(15), box.x + px(34), cy, iconColor, icon);
        const float lineW = box.w - px(95);
        // a longer language: the second line of a card that has the room (the desktop's strip; a finger's card made
        // 90 dp tall by touchCards)
        const bool twoLines = measure(kFontBody, px(theme::smallText()), line) > lineW && (!touch || box.h >= px(88));
        ui::label(kFontSemibold, px(theme::bodyText()), {box.x + px(60), touch ? cy - px(twoLines ? 30 : 21) : box.y + px(18), lineW, px(22)},
                  theme::kText, title);
        if (twoLines)
        {
            std::vector<std::string> parts = wrap(kFontBody, px(theme::smallText()), line, lineW);
            if (parts.size() > 2)
                parts[1] += " " + parts[2];
            parts.resize(2); // one word longer than the card: its second line is empty
            const float lineY = touch ? cy - px(7) : box.y + px(40);
            for (size_t i = 0; i < 2; ++i)
                ui::label(kFontBody, px(theme::smallText()), {box.x + px(60), lineY + float(i) * px(17), lineW, px(18)},
                          theme::kDim, parts[i]);
        }
        else
            ui::label(kFontBody, px(theme::smallText()), {box.x + px(60), theme::touchFirst ? cy + px(2) : box.y + px(40), lineW, px(20)},
                      theme::kDim, line);
        drawIcon(kFontIcons, px(11), box.right() - px(22), cy, withAlpha(theme::kDim, 0.4f + 0.6f * w.hover), theme::icon::kChevronRight);
        if (w.focus > 0.01f)
            outline(box.inset(-px(3)), withAlpha(theme::kPink, w.focus), px(2), px(theme::kRadius + 3));
        return in.clicked;
    }

    void eyebrowRow(Rect r, float &y, std::string_view title)
    {
        ui::eyebrow(r.x, y, theme::kFaint, title);
        y += px(24);
    }

    void para(Rect r, float &y, std::string_view text, Color color, float maxWidth, float gap)
    {
        const float w = maxWidth > 0 ? std::min(r.w, px(maxWidth)) : r.w;
        y += ui::paragraph(kFontBody, px(theme::bodyText()), {r.x, y, w, 0}, color, text) + px(gap);
    }

    bool optionRow(Rect r, float &y, const char *id, std::string_view label, bool &value, std::string_view detail)
    {
        const Rect line{r.x, y, r.w, px(theme::tap(30))};
        ui::label(kFontBody, px(theme::bodyText()), {line.x, line.y, line.w - px(60), line.h}, theme::kText, label);
        const bool changed = ui::toggle(id, {line.right() - px(44), line.y, px(44), line.h}, value);
        y += px(theme::tap(30) + 4);
        if (!detail.empty())
            para(r, y, detail, theme::kFaint);
        return changed;
    }

    bool segmentRow(Rect r, float &y, const char *id, const std::vector<std::string> &options, int &selected, float maxWidth, bool enabled)
    {
        const bool changed = ui::segmented(id, {r.x, y, std::min(r.w, px(maxWidth)), px(theme::tap(38))}, options, selected, enabled);
        y += px(theme::tap(38) + 8);
        return changed;
    }

    bool wordSegments(Rect r, float &y, const char *id, std::string &value, const std::vector<const char *> &values,
                      const std::vector<std::string> &labels, float maxWidth)
    {
        int selected = 0;
        for (size_t i = 0; i < values.size(); ++i)
            if (value == values[i])
                selected = int(i);
        if (!segmentRow(r, y, id, labels, selected, maxWidth))
            return false;
        value = values[size_t(selected)];
        return true;
    }

    void divider(Rect r, float &y)
    {
        y += px(10);
        rect({r.x, y, r.w, 1}, theme::ink(0.06f));
        y += px(22);
    }

    void statusRow(Rect r, float &y, bool ok, std::string_view name, std::string_view value)
    {
        circle(r.x + px(6), y + px(11), px(4), ok ? theme::kTeal : theme::kAmber);
        y += row({r.x + px(18), y, r.w - px(18), 0}, name, value);
    }

    void busyLine(Rect r, float y, std::string_view text)
    {
        ui::spinner(r.x + px(9), y + px(11), px(7), theme::kDim, px(1.8f));
        ui::label(kFontBody, px(theme::bodyText()), {r.x + px(26), y, r.w, px(22)}, theme::kDim, text);
    }

    void dialogPanel(Rect box)
    {
        ui::blockInput(box);
        shadow(box.offset(0, px(16)), theme::shade(0.9f), px(34), px(16));
        rectEx(box, theme::kSurfaceHi, theme::kSurface, px(16), theme::ink(0.08f), ui::hairline());
    }

    Rect glassPanel(Rect r, float hover, float fill, float fillLow)
    {
        const Rect box = r.offset(0, -hover * px(2));
        shadow(box.offset(0, px(10)), theme::shade(0.45f + 0.15f * hover), px(20), px(theme::kRadius));
        rectEx(box, withAlpha(mix(theme::kSurface, theme::kSurfaceHi, hover), fill), withAlpha(theme::kSurface, fillLow),
               px(theme::kRadius), theme::ink(0.07f + 0.05f * hover), ui::hairline());
        return box;
    }

    void pickFolder(const std::string &title, const std::filesystem::path &start, std::function<void(const std::filesystem::path &)> then)
    {
        shell.pending = [title, start, then] {
            std::filesystem::path picked;
            if (platform::openFolderDialog(picked, title.c_str(), start))
                then(picked);
        };
    }

    void openHelp(const char *page)
    {
        launcher::openUrl(std::string(update::kPageHost) + update::repoSlug() + "/blob/main/" + page);
    }
}
