// Stories can still offer its second city in a standalone launcher.
#include "shell.h"
#include "model/phone_hooks.h"
namespace screens
{
    // [stories] the title of this launcher that is not set up yet: never demanded, offered here
    const core::Title *titleToAdd(App &app)
    {
        if (const auto *host = launcher::phone::appHooks(); host && host->returnToLibrary)
            return nullptr;
        if (core::kSeveralTitles && app.titleSetUp(core::openTitle()))
            for (const core::Title &t : core::kTitles)
                if (!app.titleSetUp(t))
                    return &t;
        return nullptr;
    }

    void addTitle(App &app, const core::Title &t)
    {
        if (std::string why; !app.canSwitch(&why))
            toast(why, theme::kAmber);
        else
            app.selectTitle(t.id); // its page is its Setup until it is ready
    }
}
