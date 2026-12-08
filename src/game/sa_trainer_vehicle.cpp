// [sa] Tuning garage / Vehicle tools pages of the trainer panel, see sa_trainer_vehicle.h.
#include "ui/theme.h"
#include "game/sa_trainer_vehicle.h"

#include "game/sa_trainer.h"
#include "game/sa_trainer_lists.h"
#include "game/sa_tuning.h"
#include "platform/platform.h"
#include "runtime/ps2_control.h"
#include "util/strfmt.h" // sa_str::fmt

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <map>

namespace gtasa::trainer::vehicle
{
    namespace
    {
        std::map<int, std::vector<int>> g_focus; // per page: the camera zone of each row (-1 = the page's default)
        int g_paintSel = 0;                      // the colour slot highlighted on the paint page
        int g_nitro = 10, g_lights = 0;
        bool g_wasOpen = false;
        std::string g_why;

        using sa_str::fmt; // printf into a std::string (util/strfmt.h); fmt<64>: this file's old buffer (one int each)
        const char *vehName(int model) { return lists::nameOf(lists::vehicles(), model, "Vehicle"); }
        bool key(int k) { return platform::keyDown(k) || ps2control::keyDown(k); }

        Row info(std::string label, std::string value)
        {
            Row r;
            r.kind = Row::Info;
            r.label = std::move(label);
            r.value = std::move(value);
            return r;
        }
        Row sub(std::string label, int page, std::string value = "")
        {
            Row r;
            r.kind = Row::Sub;
            r.label = std::move(label);
            r.value = std::move(value);
            r.sub = page;
            return r;
        }
        Row action(std::string label, std::function<void()> f, std::string value = "")
        {
            Row r;
            r.label = std::move(label);
            r.value = std::move(value);
            r.enter = std::move(f);
            return r;
        }
        // Left / Right on a part row turn the camera round the car (the rows have no value to change)
        void orbitKeys(Row &r)
        {
            r.left = [] { tuning::orbit(-30.0f, 0.0f, 0.0f); };
            r.right = [] { tuning::orbit(30.0f, 0.0f, 0.0f); };
        }
        // the order the garage lists its slots in (wheels and the special parts first / last)
        const int kSlotOrder[] = {12, 2, 0, 1, 7, 3, 14, 15, 13, 6, 4, 5, 16, 11, 8, 9, 10};

        std::vector<int> slotParts(int model, int slot)
        {
            if (slot == tuning::SlotWheels)
                return tuning::takesWheels(model) ? tuning::wheels() : std::vector<int>{};
            std::vector<int> out;
            for (int id : tuning::partsFor(model))
                if (tuning::partSlot(id) == slot)
                    out.push_back(id);
            return out;
        }

        // [sa] the garage's categories (docs/UX_MENUS.md "Tuning categories"); a slot belongs to one, the paint rows to Paint, the
        // session's tools to Extras
        enum Cat { CatBody, CatWheels, CatPaint, CatPerf, CatExtras, CatCount };
        const char *const kCatName[CatCount] = {"Body", "Wheels", "Paint", "Performance", "Extras"};
        int slotCat(int slot)
        {
            switch (slot)
            {
            case tuning::SlotWheels: return CatWheels;
            case tuning::SlotNitro:
            case tuning::SlotHydraulics: return CatPerf;
            case tuning::SlotStereo: return CatExtras;
            default: return CatBody;
            }
        }
    }

    std::vector<std::string> garageChips()
    {
        const uint32_t veh = tuning::active() ? tuning::vehicle() : 0;
        // asked many times a frame (chip row, keys, width): kept for the frame, per thread (the control thread asks too)
        thread_local int cachedFrame = -1;
        thread_local uint32_t cachedVeh = 0;
        thread_local std::vector<std::string> cached;
        const int frameNo = ImGui::GetCurrentContext() ? ImGui::GetFrameCount() : -2;
        if (frameNo >= 0 && frameNo == cachedFrame && veh == cachedVeh)
            return cached;
        cachedFrame = frameNo;
        cachedVeh = veh;
        std::vector<std::string> &out = cached;
        out.clear();
        if (!veh)
            return out;
        const int model = tuning::vehicleModel(veh);
        bool has[CatCount] = {};
        for (int slot : kSlotOrder)
            if (!slotParts(model, slot).empty())
                has[slotCat(slot)] = true;
        has[CatPaint] = has[CatExtras] = true; // the colours and the tools are always there
        for (int c = 0; c < CatCount; ++c)
            if (has[c])
                out.push_back(kCatName[c]);
        return out;
    }

    bool isGaragePage(int page) { return page == PageTuning || page == PagePaint || page == PagePaintjob || page >= PageSlot; }

    const char *pageTitle(int page)
    {
        switch (page)
        {
        case PageTuning: return "Tuning garage";
        case PagePaint: return "Paint";
        case PagePaintjob: return "Paintjob";
        case PageTools: return "Vehicle tools";
        default: return page >= PageSlot ? tuning::slotName(page - PageSlot) : "?";
        }
    }

    void rows(int page, std::vector<Row> &out, const std::string &chip)
    {
        out.clear();
        std::vector<int> &focus = g_focus[page];
        focus.clear();
        auto push = [&](Row r, int zone = -1) {
            out.push_back(std::move(r));
            focus.push_back(zone);
        };
        const bool garage = isGaragePage(page);
        const uint32_t veh = garage ? tuning::vehicle() : tuning::playerVehicle();
        const int model = tuning::vehicleModel(veh);
        if (garage && !tuning::active())
        {
            push(info("Tuning garage", g_why.empty() ? "get in a car" : g_why));
            push(info("Sit in a car, then open this page", ""));
            return;
        }
        if (!veh)
        {
            push(info("Not in a vehicle", ""));
            return;
        }
        // one slot's parts (the slot's page; a category chip with only this slot lists them in place, where Left / Right change
        // the chip instead of turning the camera)
        auto partRows = [&](int slot, bool orbit) {
            const int zone = tuning::slotZone(slot);
            const int f = tuning::fitted(veh, slot);
            Row none = action(slot == tuning::SlotWheels ? "Stock wheels" : "None (stock)", [f] {
                if (f >= 0)
                    tuning::removePart(f);
            }, f < 0 ? "fitted" : "");
            if (orbit)
                orbitKeys(none);
            push(std::move(none), zone);
            for (int id : slotParts(model, slot))
            {
                Row r = action(tuning::partName(id), [id, f] {
                    if (id == f)
                        tuning::removePart(id);
                    else
                        tuning::addPart(id);
                }, id == f ? "fitted" : "");
                if (orbit)
                    orbitKeys(r);
                push(std::move(r), zone);
            }
        };
        if (page == PageTuning)
        {
            const int cat = static_cast<int>(std::find(std::begin(kCatName), std::end(kCatName), chip) - std::begin(kCatName)); // CatCount: every row (no chips)
            auto want = [cat](int c) { return cat >= CatCount || cat == c; };
            if (cat < CatCount) // a category with a single slot: its parts right here (one tap less)
            {
                int only = -1, count = 0;
                for (int slot : kSlotOrder)
                    if (slotCat(slot) == cat && !slotParts(model, slot).empty())
                        only = slot, ++count;
                if (count == 1 && cat != CatExtras)
                {
                    partRows(only, false);
                    return;
                }
            }
            if (want(CatExtras))
                push(info(vehName(model), fmt<64>("%d", model)));
            const std::vector<int> parts = tuning::partsFor(model);
            for (int slot : kSlotOrder)
            {
                if (slot == tuning::SlotNitro || slot == tuning::SlotHydraulics || slot == tuning::SlotStereo)
                    continue; // listed below the body parts
                const std::vector<int> sp = slotParts(model, slot);
                if (sp.empty() || !want(slotCat(slot)))
                    continue;
                const int f = tuning::fitted(veh, slot);
                push(sub(tuning::slotName(slot), PageSlot + slot, f >= 0 ? tuning::partName(f) : "Stock"), tuning::slotZone(slot));
            }
            if (want(CatPaint))
            {
                push(sub("Paint", PagePaint, fmt<64>("%d", tuning::colour(veh, 0)) + " / " + fmt<64>("%d", tuning::colour(veh, 1))), tuning::ZoneOverview);
                if (const int n = tuning::paintjobCount(model); n > 0)
                {
                    const int pj = tuning::paintjob(veh);
                    push(sub("Paintjob", PagePaintjob, pj >= 0 ? fmt<64>("%d", pj + 1) + fmt<64>(" of %d", n) : "None"), tuning::ZoneOverview);
                }
            }
            for (int slot : {tuning::SlotNitro, tuning::SlotHydraulics, tuning::SlotStereo})
                if (!slotParts(model, slot).empty() && want(slotCat(slot)))
                {
                    const int f = tuning::fitted(veh, slot);
                    push(sub(tuning::slotName(slot), PageSlot + slot, f >= 0 ? tuning::partName(f) : "None"), tuning::slotZone(slot));
                }
            if (!want(CatExtras))
                return;
            if (parts.empty() && !tuning::takesWheels(model))
                push(info("No parts for this vehicle", ""));
            push(action("Remove all parts", [] { tuning::removeAll(); }));
            push(sub("Vehicle tools", PageTools));
            Row hud;
            hud.kind = Row::Toggle;
            hud.label = "Hide the HUD";
            hud.on = tuning::hideHud();
            hud.enter = hud.left = hud.right = [] { tuning::setHideHud(!tuning::hideHud()); };
            push(std::move(hud));
            push(action("Reset the view", [] { tuning::resetView(); }));
            push(info("Camera", "mouse, A D W S, Q E zoom"));
            return;
        }
        if (page >= PageSlot)
        {
            partRows(page - PageSlot, true);
            return;
        }
        if (page == PagePaint)
        {
            static const char *names[4] = {"Colour 1 (body)", "Colour 2 (trim)", "Colour 3", "Colour 4"};
            for (int s = 0; s < 4; ++s)
            {
                Row r;
                r.kind = Row::Adjust;
                r.label = names[s];
                const int c = tuning::colour(veh, s);
                r.value = fmt<64>("%d", c);
                r.left = [s, c] { tuning::setColour(s, c <= 0 ? 126 : c - 1); };
                r.right = [s, c] { tuning::setColour(s, c >= 126 ? 0 : c + 1); };
                push(std::move(r), tuning::ZoneOverview);
            }
            push(action("Random colours", [] {
                tuning::setColour(0, std::rand() % 127);
                tuning::setColour(1, std::rand() % 127);
            }), tuning::ZoneOverview);
            push(info("Colours 3 and 4", "only some cars use them"));
            return;
        }
        if (page == PagePaintjob)
        {
            const int pj = tuning::paintjob(veh), n = tuning::paintjobCount(model);
            push(action("None", [] { tuning::setPaintjob(-1); }, pj < 0 ? "fitted" : ""), tuning::ZoneOverview);
            for (int i = 0; i < n; ++i)
                push(action(fmt<64>("Paintjob %d", i + 1), [i] { tuning::setPaintjob(i); }, pj == i ? "fitted" : ""), tuning::ZoneOverview);
            return;
        }
        if (page == PageTools)
        {
            push(info(vehName(model), fmt<64>("health %d", static_cast<int>(tuning::vehicleHealth(veh)))));
            push(action("Repair", [] { tuning::repair(); }));
            push(action("Set upright", [] { tuning::flipUpright(); }));
            Row n;
            n.kind = Row::Adjust;
            n.label = "Nitro charges (Enter gives)";
            n.value = fmt<64>("%d", g_nitro);
            n.left = [] { g_nitro = std::max(1, g_nitro - 1); };
            n.right = [] { g_nitro = std::min(10, g_nitro + 1); };
            n.enter = [] { tuning::setNitroCharges(g_nitro); };
            push(std::move(n));
            push(info("Nitro now", fmt<64>("%d", tuning::nitroCharges(veh))));
            static const char *lightNames[3] = {"automatic", "off", "on"};
            Row l;
            l.kind = Row::Adjust;
            l.label = "Lights";
            g_lights = tuning::lights(veh);
            l.value = lightNames[g_lights];
            l.left = [] { g_lights = (g_lights + 2) % 3; tuning::setLights(g_lights); };
            l.right = [] { g_lights = (g_lights + 1) % 3; tuning::setLights(g_lights); };
            push(std::move(l));
            Row d;
            d.kind = Row::Toggle;
            d.label = "Doors locked";
            d.on = tuning::doorsLocked(veh);
            const bool on = d.on;
            d.enter = d.left = d.right = [on] { tuning::setDoorsLocked(!on); };
            push(std::move(d));
            return;
        }
    }

    void frame(bool tuningOpen, int page, int sel)
    {
        tuning::frame();
        if (tuningOpen && !g_wasOpen)
        {
            g_why.clear();
            if (!tuning::begin(&g_why))
                trainer::notify("Tuning: " + g_why);
        }
        else if (tuningOpen && !tuning::active() && tuning::playerVehicle()) // got into a car with the page open
            tuning::begin(&g_why);
        else if (!tuningOpen && g_wasOpen)
            tuning::end();
        g_wasOpen = tuningOpen;
        if (!tuning::active())
            return;
        // keyboard orbit: A / D round the car, W / S up / down, Q / E zoom out / in (the game gets an idle pad meanwhile)
        const float yaw = (key(platform::KEY_D) ? 1.0f : 0.0f) - (key(platform::KEY_A) ? 1.0f : 0.0f);
        const float pitch = (key(platform::KEY_W) ? 1.0f : 0.0f) - (key(platform::KEY_S) ? 1.0f : 0.0f);
        const float zoom = (key(platform::KEY_Q) ? 1.0f : 0.0f) - (key(platform::KEY_E) ? 1.0f : 0.0f);
        tuning::keysInput(yaw, pitch, zoom);
        if (!tuningOpen)
            return; // a session started from the control channel: no page aims the camera
        // the camera follows the highlighted row
        int zone = page >= PageSlot ? tuning::slotZone(page - PageSlot) : tuning::ZoneOverview;
        const auto it = g_focus.find(page);
        if (it != g_focus.end() && sel >= 0 && sel < static_cast<int>(it->second.size()) && it->second[static_cast<size_t>(sel)] >= 0)
            zone = it->second[static_cast<size_t>(sel)];
        tuning::focus(zone);
        if (page == PagePaint)
            g_paintSel = std::clamp(sel, 0, 3);
    }

    void drawBelow(int page, float x, float y, float w, float fs, float alpha)
    {
        if (page != PagePaint || !tuning::active())
            return;
        const uint32_t veh = tuning::vehicle();
        ImDrawList *dl = ImGui::GetForegroundDrawList();
        const int cols = 16, rowsN = 8;
        const float pad = std::round(fs * 0.5f), cell = (w - pad * 2.0f) / static_cast<float>(cols);
        const float h = cell * rowsN + pad * 2.0f;
        auto col = [](int r, int g, int b, float a) { return IM_COL32(r, g, b, static_cast<int>(std::clamp(a, 0.0f, 1.0f) * 255.0f)); };
        ui::theme::panel(dl, x, y, x + w, y + h, 0.0f, std::max(0.4f, alpha + 0.06f)); // [uipolish] the shared look
        int cur[4];
        for (int s = 0; s < 4; ++s)
            cur[s] = tuning::colour(veh, s);
        for (int i = 0; i < 127; ++i)
        {
            const float cx = x + pad + cell * static_cast<float>(i % cols), cy = y + pad + cell * static_cast<float>(i / cols);
            const uint32_t c = tuning::paletteRgba(i); // R, G, B, A bytes in memory order
            dl->AddRectFilled(ImVec2(cx + 1.0f, cy + 1.0f), ImVec2(cx + cell - 1.0f, cy + cell - 1.0f),
                              IM_COL32(c & 0xFF, (c >> 8) & 0xFF, (c >> 16) & 0xFF, 255));
            for (int s = 0; s < 4; ++s)
                if (cur[s] == i)
                {
                    const bool sel = s == g_paintSel;
                    dl->AddRect(ImVec2(cx, cy), ImVec2(cx + cell, cy + cell), sel ? ui::theme::palette().accent : col(255, 255, 255, 0.9f), 2.0f, 0,
                                sel ? 3.0f : 1.5f);
                    char t[4];
                    std::snprintf(t, sizeof t, "%d", s + 1);
                    // each slot's number in its own corner (two slots may share a colour)
                    const float tx = s & 1 ? cx + cell - fs * 0.45f : cx + 2.0f, ty = s & 2 ? cy + cell - fs * 0.75f : cy + 1.0f;
                    dl->AddText(ImGui::GetFont(), fs * 0.7f, ImVec2(tx, ty), col(255, 255, 255, 1.0f), t);
                }
        }
    }
}
