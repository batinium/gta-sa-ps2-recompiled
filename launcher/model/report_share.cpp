// See report_share.h.
#include "report_share.h"

#include "core/i18n.h"
#include "system.h"

#include <filesystem>

namespace launcher::share
{
    namespace
    {
        FilesHook &hook()
        {
            static FilesHook h;
            return h;
        }
    }

    void setHook(FilesHook h) { hook() = std::move(h); }
    bool isSheet() { return bool(hook()); }

    Result shareFiles(const std::vector<std::string> &paths, const std::string &mime, const std::string &title)
    {
        Result r;
        std::vector<std::string> existing;
        for (const std::string &p : paths)
        {
            std::error_code ec;
            if (std::filesystem::is_regular_file(pathFrom(p), ec))
                existing.push_back(p);
        }
        if (existing.empty())
        {
            r.message = tr("Nothing to share: the file is gone.");
            return r;
        }
        if (hook())
        {
            if (hook()(existing, mime.empty() ? "*/*" : mime, title) > 0)
            {
                r.how = Result::Sheet;
                r.message = tr("Choose where to send the report.");
            }
            else
                r.message = tr("Couldn't open the share sheet. The report is still in its folder.");
            return r;
        }
        // a computer: the folder opens with the file selected; the path is on the clipboard to paste into a message or a form
        revealFile(pathFrom(existing[0]));
        const bool copied = copyText(existing[0]);
        r.how = Result::Folder;
        r.message = copied ? tr("The folder is open and the file's path is copied.") : tr("The folder is open.");
        return r;
    }
}
