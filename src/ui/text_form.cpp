// See text_form.h.
#include "ui/text_form.h"

#include "platform/platform.h"
#include "runtime/ps2_control.h"
#include "ui/gametext.h"
#include "ui/menu_touch.h"
#include "ui/overlay_exit.h"
#include "ui/pad_typer.h"
#include "ui/prompts.h"
#include "ui/prompts_menus.h"
#include "ui/settings_menu.h" // pagesCovered
#include "ui/theme.h"

#include "imgui.h"
#include "imgui_internal.h" // ClearActiveID (the test commands)

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

namespace ui::textform
{
    namespace
    {
        constexpr int kBuf = 600;
        constexpr int kMaxFields = 6;

        bool g_open = false;
        std::mutex g_askMu;
        std::vector<Form> g_asked; // [sa] requestForm: opened by draw()
        int g_closeWait = 0;
        Form g_form;
        char g_buf[kMaxFields][kBuf] = {};
        bool g_focusFirst = false, g_refocus = false;
        int g_field = 0;
        std::string g_places; // where the fields and Save are, 0..1 of the window (tests)

        padtype::Buttons g_pad;
        padtype::Typer g_typer;

        void endForm(bool saved)
        {
            if (!g_open)
                return;
            std::vector<std::string> values;
            for (size_t i = 0; i < g_form.fields.size() && i < kMaxFields; ++i)
                values.push_back(g_buf[i]);
            Form f = std::move(g_form);
            g_open = false;
            g_closeWait = 12;
            ui::overlay::closed();
            g_form = Form();
            if (saved && f.onSave)
                f.onSave(values);
            if (f.onClose)
                f.onClose();
        }
    }

    void openForm(Form form)
    {
        if (form.fields.empty() || form.fields.size() > kMaxFields)
            return;
        if (g_open)
            endForm(false);
        g_form = std::move(form);
        for (size_t i = 0; i < g_form.fields.size(); ++i)
        {
            std::snprintf(g_buf[i], kBuf, "%s", g_form.fields[i].value.c_str());
            g_form.fields[i].maxLen = std::clamp(g_form.fields[i].maxLen, 1, kBuf - 1);
        }
        g_open = true;
        g_focusFirst = !ui::touchmenu::touchMode();
        g_refocus = false;
        g_field = std::clamp(g_form.focus, 0, static_cast<int>(g_form.fields.size()) - 1);
        ui::overlay::swallow(); // the press that opened it is not its close
    }
    void requestForm(Form form)
    {
        std::lock_guard<std::mutex> l(g_askMu);
        g_asked.assign(1, std::move(form));
    }
    bool formOpen() { return g_open; }
    void closeForm() { endForm(false); }
    bool blocksKeys() { return g_open || g_closeWait > 0; }
    bool setField(int index, const std::string &text)
    {
        if (!g_open || index < 0 || index >= static_cast<int>(g_form.fields.size()))
            return false;
        std::snprintf(g_buf[index], kBuf, "%.*s", g_form.fields[static_cast<size_t>(index)].maxLen, text.c_str());
        return true;
    }
    bool save()
    {
        if (!g_open)
            return false;
        endForm(true);
        return true;
    }
    std::string formState()
    {
        char b[200];
        std::snprintf(b, sizeof b, "open=%d title=%s fields=%d typing=%d", g_open ? 1 : 0, g_open ? g_form.title.c_str() : "", g_open ? static_cast<int>(g_form.fields.size()) : 0,
                      ImGui::GetIO().WantTextInput ? 1 : 0); // typing: a phone shows its keyboard
        return g_open ? b + g_places : b;
    }

    namespace
    {
        // the control channel's `textform` commands run on its own thread: they leave a request that draw() (the main thread) carries out
        std::mutex g_reqMu;
        std::vector<std::pair<int, std::string>> g_reqSet;
        int g_reqEnd = 0; // 1 save, 2 cancel
        void takeRequests()
        {
            std::vector<std::pair<int, std::string>> sets;
            int end = 0;
            {
                std::lock_guard<std::mutex> l(g_reqMu);
                sets.swap(g_reqSet);
                std::swap(end, g_reqEnd);
            }
            if (!sets.empty())
                ImGui::ClearActiveID(); // a field being typed in keeps its own copy of the text and would write it back
            for (const auto &[i, t] : sets)
                setField(i, t);
            if (end == 1)
                save();
            else if (end == 2)
                closeForm();
        }
    }

    void declareOverlay()
    {
        static bool commandAdded = false;
        if (!commandAdded)
        {
            commandAdded = true;
            // textform state | set N TEXT | save | cancel (tests: type into the open form and finish it)
            ps2control::addCommand("textform", [](const std::string &args, ps2control::Reply reply) {
                if (args == "state" || args.empty())
                    return reply("ok " + formState());
                std::lock_guard<std::mutex> l(g_reqMu);
                if (args.rfind("set ", 0) == 0)
                {
                    const size_t sp = args.find(' ', 4);
                    g_reqSet.emplace_back(std::atoi(args.substr(4, sp == std::string::npos ? std::string::npos : sp - 4).c_str()), sp == std::string::npos ? std::string() : args.substr(sp + 1));
                    return reply("ok");
                }
                if (args == "save" || args == "cancel")
                {
                    g_reqEnd = args == "save" ? 1 : 2;
                    return reply("ok");
                }
                reply("error usage: textform state | set N TEXT | save | cancel");
            });
        }
        ui::overlay::declare({"textform", [] { return g_open; },
                              [] {
                                  Form f;
                                  f.title = "TEST FORM";
                                  f.note = "A sample form for the exit audit.";
                                  f.fields.push_back({"Name", "sample", 40, false});
                                  openForm(std::move(f));
                              },
                              [] { endForm(false); }, nullptr});
    }

    void draw()
    {
        {
            std::vector<Form> asked;
            {
                std::lock_guard<std::mutex> l(g_askMu);
                asked.swap(g_asked);
            }
            if (!asked.empty())
                openForm(std::move(asked.front()));
        }
        if (g_open)
            takeRequests();
        if (!g_open)
        {
            if (g_closeWait > 0)
                --g_closeWait;
            return;
        }
        if (ui::pagesCovered()) // the settings or the button editor are over it: it waits with what was typed
            return;
        namespace tm = ui::touchmenu;
        g_pad.begin();
        const ImGuiViewport *vp = ImGui::GetMainViewport();
        const ui::theme::Metrics &tmx = ui::theme::metrics();
        const ui::theme::Palette &P = ui::theme::palette();
        const bool touch = tm::touchMode();
        const float fs = ui::theme::bodySize(touch ? 1.0f : 0.9f), pad = std::round(fs * 0.8f);
        const float availW = tmx.x1 - tmx.x0, availH = tmx.y1 - tmx.y0;
        const bool multi = std::any_of(g_form.fields.begin(), g_form.fields.end(), [](const Field &f) { return f.multiline; });
        const bool padMode = padtype::padActive();
        const float w = std::min(availW * 0.97f, std::round(fs * (touch ? 46.0f : 52.0f)));
        const float btnH = std::max(fs * 2.0f, touch ? tm::targetSize() : 0.0f);
        const float want = std::max(0.0f, btnH - fs * 2.0f) + fs * (6.0f + 4.0f * static_cast<float>(g_form.fields.size()) + (multi ? 6.0f : 0.0f) + (padMode ? 7.0f : 0.0f)); // a controller: its row of letters below the fields
        const float h = std::min(availH * 0.96f - tm::topInset(), std::round(want));
        const float x0 = tmx.x0 + (availW - w) * 0.5f, y0 = std::max(tmx.y0 + (touch ? 0.0f : (availH - h) * 0.5f), vp->Pos.y + tm::topInset()); // touch: the system's keyboard covers the lower half
        ImGui::SetNextWindowPos(ImVec2(x0, y0));
        ImGui::SetNextWindowSize(ImVec2(w, h));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad, pad));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, fs * 0.6f);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(fs * 0.5f, fs * 0.4f));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(fs * 0.5f, fs * 0.5f));
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImGui::ColorConvertU32ToFloat4(P.panel));
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImGui::ColorConvertU32ToFloat4(P.control));
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(P.text));
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::ColorConvertU32ToFloat4(P.control));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImGui::ColorConvertU32ToFloat4(P.controlLine));
        const ImGuiWindowFlags wf = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav;
        bool save = false, cancel = false;
        const int nf = static_cast<int>(g_form.fields.size());
        if (padMode)
        {
            ImGuiIO &io = ImGui::GetIO();
            const padtype::Out o = g_typer.update(g_pad);
            if (o.add)
                io.AddInputCharacter(static_cast<unsigned int>(o.add));
            if (o.back)
            {
                io.AddKeyEvent(ImGuiKey_Backspace, true);
                io.AddKeyEvent(ImGuiKey_Backspace, false);
            }
            if (nf > 1 && g_pad.edge(platform::GAMEPAD_LEFT_SHOULDER))
                g_field = (g_field + nf - 1) % nf, g_refocus = true;
            if (nf > 1 && g_pad.edge(platform::GAMEPAD_RIGHT_SHOULDER))
                g_field = (g_field + 1) % nf, g_refocus = true;
            save = o.done;
            cancel = o.cancel;
        }
        if (ImGui::Begin("##textform", nullptr, wf))
        {
            ImGui::PushFont(ui::theme::font(), fs);
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(P.accent));
            ImGui::TextUnformatted(gametext::tr(g_form.title).c_str());
            ImGui::PopStyleColor();
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(P.dim));
            ImGui::PushTextWrapPos(0.0f);
            if (!g_form.note.empty())
                ImGui::TextUnformatted(gametext::tr(g_form.note).c_str());
            if (padMode && nf > 1)
                ImGui::TextUnformatted(gametext::tr("LB / RB (L1 / R1): next field.  Start saves.").c_str());
            else if (padMode)
                ImGui::TextUnformatted(gametext::tr("Start saves.").c_str());
            ImGui::PopTextWrapPos();
            ImGui::PopStyleColor();
            g_places.clear();
            const auto notePlace = [&](const char *what) {
                const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
                char t[64];
                std::snprintf(t, sizeof t, " %s=%.4f,%.4f", what, ((a.x + b.x) * 0.5f - vp->Pos.x) / vp->Size.x, ((a.y + b.y) * 0.5f - vp->Pos.y) / vp->Size.y);
                g_places += t;
            };
            for (int i = 0; i < nf; ++i)
            {
                const Field &f = g_form.fields[static_cast<size_t>(i)];
                if (!f.label.empty())
                    ImGui::TextUnformatted(gametext::tr(f.label).c_str());
                ImGui::SetNextItemWidth(-1.0f);
                const std::string id = "##tf" + std::to_string(i);
                if ((i == g_field && g_focusFirst) || (padMode && g_refocus && i == g_field))
                {
                    ImGui::SetKeyboardFocusHere();
                    g_focusFirst = false;
                    if (i == g_field)
                        g_refocus = false;
                }
                if (f.multiline)
                    ImGui::InputTextMultiline(id.c_str(), g_buf[i], static_cast<size_t>(f.maxLen) + 1, ImVec2(-1.0f, std::max(fs * (padMode ? 3.0f : 6.0f), h * (padMode ? 0.14f : 0.28f))), ImGuiInputTextFlags_WordWrap);
                else if (ImGui::InputText(id.c_str(), g_buf[i], static_cast<size_t>(f.maxLen) + 1, ImGuiInputTextFlags_EnterReturnsTrue))
                    save = true; // Enter in a one-line field saves (a form with one field is a prompt)
                notePlace("field");
            }
            if (!padMode)
            {
                if (ImGui::Button(gametext::tr(g_form.saveLabel).c_str(), ImVec2(std::max(fs * 7.0f, w * 0.3f), btnH)))
                    save = true;
                notePlace("save");
                ImGui::SameLine();
                if (ImGui::Button(gametext::tr("Cancel").c_str(), ImVec2(std::max(fs * 7.0f, w * 0.3f), btnH)))
                    cancel = true;
            }
            ImGui::PopFont();
        }
        ImGui::End();
        if (padMode)
        {
            const float top = padtype::draw(g_typer, ImGui::GetForegroundDrawList(), ui::theme::font(), fs, x0 + pad, y0 + h - pad * 0.5f, w - pad * 2.0f, false);
            char t[32];
            std::snprintf(t, sizeof t, " letters=%.4f", (top - vp->Pos.y) / vp->Size.y);
            g_places += t;
        }
        ImGui::PopStyleColor(5);
        ImGui::PopStyleVar(4);
        // [exit] Escape and the control channel's `overlay press esc|b|start` close it unsaved (on a real pad B erases a character and Start saves)
        const ui::overlay::Keys ok = ui::overlay::keys();
        if (ok.esc || (!padMode && (ok.back || ok.start)))
            cancel = true;
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !ImGui::IsAnyItemActive())
            cancel = true;
        if (save)
            endForm(true);
        else if (cancel)
            endForm(false);
    }
}
