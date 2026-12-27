// [shared] Search inside the settings panel (docs/SETTINGS.md "Search"). Back returns to the
// previous settings page. What is found and in what order: settings_search.h.
//   keyboard   type; Up / Down choose, Enter goes there, Esc goes back to the menu
//   finger     a tap on the field brings the system's keyboard; a tap on a result goes there; the header's back and close buttons
//   gamepad    without a word typed there is a list of common searches; Triangle (or Up, to the field, and Cross) opens the letter picker
//              of the text form (ui/pad_typer.h), Start ends it; Circle goes back
#pragma once

#include "ui/settings_search.h"

#include <functional>
#include <string>
#include <vector>

namespace ui::search
{
    // What the settings menu gives.
    struct Source
    {
        std::function<std::vector<Row>()> rows;             // every row of every page, the ones hidden on this device too
        std::function<void(const std::string &key)> choose; // the menu at that row; the search is closed already
        std::function<void()> closeAll;                     // the header's X, Start: the settings menu too
        std::string showAllKey;                             // the row that lists every device's settings, offered when nothing was found; "" none
        std::string showAllLabel;
    };
    // Main thread, all of them.
    enum class Focus { Auto, Field, Keyboard };
    constexpr bool openFromKeyboard(bool inlineBar, bool blocked, bool tab, bool shift, bool firstRowUp)
    {
        return inlineBar && !blocked && ((tab && !shift) || firstRowUp);
    }
    void openView(Source source, const std::string &text = "", Focus focus = Focus::Auto); // on the settings panel
    void leaveView();                                            // back to the menu
    bool viewOpen();
    enum class Exit { None, Back, Close };
    // Escape and Circle go back one level. Start and the close button leave settings.
    constexpr Exit exitAction(bool back, bool escape, bool close)
    {
        return close ? Exit::Close : back || escape ? Exit::Back : Exit::None;
    }
    struct ReturnRoute { int level; bool search; };
    constexpr ReturnRoute returnRoute(int level, int origin, int chosenLevel, bool sameRow)
    {
        return sameRow && level == chosenLevel ? ReturnRoute{origin, true} : ReturnRoute{level, false};
    }
    struct Panel
    {
        float x, y, width, height, header, pad;
        std::string breadcrumb;
    };
    // The same compact field occupies the top of every settings page.
    float barHeight(float pad);
    bool fieldContains(const Panel &panel, float x, float y);
    void drawSearchBar(const Panel &panel); // inactive field on the settings panel
    void drawView(Panel panel); // the settings panel, once per host frame while search is open
    // Tests (the control command `menu`): the results of a text as lines "key TAB label TAB path", split by 0x1E; the open page's state;
    // what a press on the selected result does.
    std::string resultsText(const Source &source, const std::string &text);
    std::string viewState();
    void pickResult(int result);
}
