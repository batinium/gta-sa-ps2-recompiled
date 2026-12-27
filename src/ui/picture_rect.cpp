// See picture_rect.h.
#include "ui/picture_rect.h"

#include "platform/touch/touch.h"
#include "render/presenter.h"

#include "imgui.h"

namespace ui
{
    Rect pictureRect()
    {
        const ImGuiViewport *vp = ImGui::GetMainViewport();
        touch::KeepOut ko;
        if (touch::hudKeepOut(ko) && ko.picR > ko.picL + 1.0f && ko.picB > ko.picT + 1.0f)
            return Rect{ko.picL, ko.picT, ko.picR, ko.picB}.moved(vp->Pos.x, vp->Pos.y);
        float x0 = 0, y0 = 0, w = 0, h = 0;
        const float aspect = present::displayAspect(true);
        present::fitRect(aspect, aspect, vp->Size.x, vp->Size.y, x0, y0, w, h);
        return Rect{x0, y0, x0 + w, y0 + h}.moved(vp->Pos.x, vp->Pos.y);
    }
}
