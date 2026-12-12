#pragma once
#include "client/ui/SceneKit.hpp"
#include "client/ui/TitleModel.hpp"
#include <algorithm>
#include <array>

namespace perlin::ui {
    struct ProtocolChoice {
        java::TargetProtocol protocol;
        const char* name;
        const char* button;
    };

    extern const std::array<ProtocolChoice, 4> kServerProtocols;
    inline constexpr int kProtocolPopupHeight = 2 + 18 * static_cast<int>(kServerProtocols.size());
    int ProtocolIndex(java::TargetProtocol protocol);
    void MoveProtocolHighlight(TitleModel& m, int direction);
    struct ProtocolFormLayout {
        int x, width, nameLabel, addressLabel, protocolLabel, picker, action, cancel, popup;
    };
    ProtocolFormLayout ServerProtocolLayout(int w, int h, bool edit);
    bool ProtocolPickerPage(TitlePage page);
    void OpenProtocolPicker(TitleModel& m);
    void SelectProtocol(TitleModel& m, java::TargetProtocol protocol);
    void BuildProtocolPicker(SceneBuilder& b, const TitleModel& m, const ProtocolFormLayout& l);
}
