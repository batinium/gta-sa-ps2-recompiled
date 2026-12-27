// Small texts the in-game Mods pages of every game share: the head of a mod's description and a path the player typed.
// Header only, so a game's own Mods tab (San Andreas' sa_menu_tabs.cpp) and the shared one (mods_menu.cpp) use the same words.
#pragma once

#include "ui/gametext.h" // tagged: a text with a name in it, in the menu language
#include "util/env.h"    // sa_env::rawValue
#include "util/str.h"    // sa_util::trim

#include <string>

namespace core::modsmenu
{
    // "Name  (folder x)", then "By a, version b" and the description, each on its own line
    inline std::string aboutHead(const std::string &name, const std::string &folder, const std::string &author, const std::string &version,
                                 const std::string &description)
    {
        using ui::gametext::tagged;
        std::string h = name + (name != folder ? "  " + tagged("(folder {0})", {folder}) : "") + "\n\n"; // the whole name: rows cut long ones
        if (!author.empty() || !version.empty())
            h += (author.empty() ? "" : tagged("By {0}", {author})) + (version.empty() ? "" : (author.empty() ? "" : ", ") + tagged("version {0}", {version})) + "\n";
        if (!description.empty())
            h += description + "\n";
        return h;
    }

    // a path as the player typed or pasted it: spaces round it, quotes round it (a dragged file) and a leading ~ for the home folder
    inline std::string typedPath(const std::string &given)
    {
        std::string path = sa_util::trim(given);
        if (path.size() >= 2 && (path.front() == '\'' || path.front() == '"') && path.back() == path.front())
            path = path.substr(1, path.size() - 2);
        if (!path.empty() && path[0] == '~')
            if (const char *home = sa_env::rawValue("HOME"))
                path = std::string(home) + path.substr(1);
        return path;
    }
}
