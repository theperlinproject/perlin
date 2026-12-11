#include "client/ui/TitleProtocolPicker.hpp"

namespace perlin::ui {
    const char kProtocolJava1201[] = "protocol_java_1201";

    const std::array<ProtocolChoice, 4> kServerProtocols{{
        {java::TargetProtocol::Bedrock, "Bedrock", kProtocolBedrock},
        {java::TargetProtocol::Java189, "Java 1.8.9 (47)", kProtocolJava189},
        {java::TargetProtocol::Java1122, "Java 1.12.2 (340)", kProtocolJava1122},
        {java::TargetProtocol::Java1201, "Java 1.20.1 (763)", kProtocolJava1201},
    }};

    int ProtocolIndex(java::TargetProtocol protocol) {
        for (int i = 0; i < static_cast<int>(kServerProtocols.size()); ++i)
            if (kServerProtocols[i].protocol == protocol)
                return i;
        return 0;
    }

    void MoveProtocolHighlight(TitleModel& m, int direction) {
        const int i = std::clamp(ProtocolIndex(m.protocolHighlight) + direction, 0,
                                 static_cast<int>(kServerProtocols.size()) - 1);
        m.protocolHighlight = kServerProtocols[i].protocol;
    }

    ProtocolFormLayout ServerProtocolLayout(int w, int h, bool edit) {
        const int width = std::max(1, std::min(200, w - 16));
        const int top = std::max(25, (h - (edit ? 166 : 128)) / 2);
        const int address = top + (edit ? 38 : 0);
        const int picker = address + 50;
        const int action = picker + 30;
        const int popup = picker + 20 + kProtocolPopupHeight <= h - 4
                              ? picker + 20
                              : std::max(0, picker - kProtocolPopupHeight);
        return {(w - width) / 2, width, top, address, address + 38, picker, action, action + 24, popup};
    }

    bool ProtocolPickerPage(TitlePage page) {
        return page == TitlePage::Edit || page == TitlePage::Direct;
    }

    void OpenProtocolPicker(TitleModel& m) {
        if (!ProtocolPickerPage(m.page))
            return;
        m.protocolOpen = true;
        m.protocolHighlight = m.serverProtocol;
    }

    void SelectProtocol(TitleModel& m, java::TargetProtocol protocol) {
        if (!ProtocolPickerPage(m.page))
            return;
        m.serverProtocol = protocol;
        m.protocolHighlight = protocol;
        m.protocolOpen = false;
    }

    void BuildProtocolPicker(SceneBuilder& b, const TitleModel& m, const ProtocolFormLayout& l) {
        if (!ProtocolPickerPage(m.page))
            return;
        const int w = l.width;
        // Closed control: separate arrow, left-aligned selection and a single field border.
        kit::Begin(b, l.x, l.picker, w, 20, "btn", kProtocolDropdown, "5");
        kit::Rect(b, 0, 0, w, 20, m.protocolOpen || m.focus == 2 ? "#e0e0e0" : "#808080", "0");
        kit::Rect(b, 1, 1, w - 2, 18, "#151515", "0");
        kit::Rect(b, 1, 1, w - 2, 18, "#303030", "1", "h");
        kit::Rect(b, w - 19, 2, 1, 16, "#606060", "2");
        kit::Label(b, 6, 6, w - 28, "txt blab clip",
                   kit::Plain(kServerProtocols[ProtocolIndex(m.serverProtocol)].name), "3")
            .h = 10;
        for (int i = 0; i < 4; i++) {
            const int row = m.protocolOpen ? 3 - i : i;
            kit::Rect(b, w - 13 + i, 8 + row, 7 - 2 * i, 1, "#ffffff", "3");
        }
        b.End();
        if (!m.protocolOpen)
            return;
        // Popup is deliberately above all ordinary form buttons, not part of their layout.
        kit::Begin(b, l.x, l.popup, w, kProtocolPopupHeight, "", "", "30");
        kit::Rect(b, 0, 0, w, kProtocolPopupHeight, "#a0a0a0", "0");
        kit::Rect(b, 1, 1, w - 2, kProtocolPopupHeight - 2, "#151515", "0");
        for (int i = 0; i < static_cast<int>(kServerProtocols.size()); i++) {
            const bool chosen = m.serverProtocol == kServerProtocols[i].protocol;
            const bool highlighted = m.protocolHighlight == kServerProtocols[i].protocol;
            kit::Begin(b, 1, 1 + i * 18, w - 2, 18, "btn", kServerProtocols[i].button, "1");
            if (highlighted)
                kit::Rect(b, 0, 0, w - 2, 18, "#3e3e3e", "0");
            kit::Rect(b, 0, 0, w - 2, 18, "#555555", "1", "h");
            kit::Label(b, 16, 5, w - 22, "txt blab clip", kit::Plain(kServerProtocols[i].name), "2").h = 10;
            if (chosen) {
                kit::Rect(b, 4, 8, 2, 1, "#ffffff", "2");
                kit::Rect(b, 5, 9, 2, 1, "#ffffff", "2");
                for (int j = 0; j < 4; j++)
                    kit::Rect(b, 7 + j, 8 - j, 1, 1, "#ffffff", "2");
            }
            b.End();
        }
        b.End();
    }
}
