#pragma once
#include "client/ui/SceneKit.hpp"
#include "client/ui/TitleModel.hpp"
#include <algorithm>
#include <array>

namespace perlin::ui {
    struct ProtocolFormLayout {
        int x, width, nameLabel, addressLabel, protocolLabel, picker, action, cancel, popup;
    };

    ProtocolFormLayout ServerProtocolLayout(int w, int h, bool edit);
    bool ProtocolPickerPage(TitlePage page);
    void OpenProtocolPicker(TitleModel& m);
    void SelectProtocol(TitleModel& m, int protocol);
    void BuildProtocolPicker(SceneBuilder& b, const TitleModel& m, const ProtocolFormLayout& l);
}
