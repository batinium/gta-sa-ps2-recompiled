// The pages' small building blocks (shell.h "the pages' small building blocks"): one copy each instead of one per page.
#include "shell.h"

#include "model/system.h"
#include "platform/platform.h"
#include "util/update_check.h"

namespace screens
{
    using namespace render;
    using core::mix;
    using core::withAlpha;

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
        launcher::openUrl(std::string(update::kPageHost) + update::kRepoOwner + "/" + update::kRepoName + "/blob/main/docs/" + page);
    }
}
