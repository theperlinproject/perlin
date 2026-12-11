#include "client/ui/TitleProtocolPicker.hpp"
#include <cstdlib>
#include <iostream>
using namespace perlin::ui;
static int checks;
static void Check(bool value) {
    ++checks;
    if (!value) {
        std::cerr << "protocol picker check " << checks << " failed\n";
        std::abort();
    }
}
static SceneDoc Build(const TitleModel& m, const ProtocolFormLayout& l) {
    SceneDoc d;
    d.scene.theme = Theme::Title;
    SceneBuilder b(d.scene.nodes);
    BuildProtocolPicker(b, m, l);
    return d;
}
static const SceneNode* Find(const std::vector<SceneNode>& nodes, const std::string& id) {
    for (auto& n : nodes) {
        if (n.id == id)
            return &n;
        if (auto* child = Find(n.children, id))
            return child;
    }
    return nullptr;
}
int main() {
    TitleModel m;
    m.page = TitlePage::Edit;
    const auto l = ServerProtocolLayout(426, 240, true);
    OpenProtocolPicker(m);
    SelectProtocol(m, true);
    Check(!m.protocolOpen && m.javaProtocol && SceneHasId(Build(m, l), kProtocolDropdown));
    for (auto page : {TitlePage::Edit, TitlePage::Direct}) {
        m.page = page;
        for (int width : {240, 320, 426, 640, 1280})
            for (int height : {200, 240, 360, 720}) {
                auto a = ServerProtocolLayout(width, height, page == TitlePage::Edit);
                Check(a.x >= 0 && a.x + a.width <= width && a.picker + 20 < a.action &&
                      a.cancel + 20 <= height);
                Check(a.popup >= 0 && a.popup + 56 <= height);
                SelectProtocol(m, false);
                auto closed = Build(m, a);
                Check(SceneHasId(closed, kProtocolDropdown) && SceneHasText(closed, "Bedrock") &&
                      !SceneHasId(closed, kProtocolJava189));
                OpenProtocolPicker(m);
                auto open = Build(m, a);
                Check(m.protocolOpen && !m.protocolHighlight && SceneHasId(open, kProtocolBedrock) &&
                      SceneHasId(open, kProtocolJava189));
                const auto* node = Find(open.scene.nodes, kProtocolDropdown);
                Check(node && node->y == a.picker && node->h == 20);
                Check(open.scene.nodes.size() == 2 && open.scene.nodes.back().z == "30" &&
                      open.scene.nodes.back().y == a.popup);
                m.protocolHighlight = true;
                Check(m.protocolOpen && !m.javaProtocol);
                SelectProtocol(m, m.protocolHighlight);
                auto selected = Build(m, a);
                Check(!m.protocolOpen && m.javaProtocol && SceneHasText(selected, "Java 1.8.9 (47)") &&
                      !SceneHasId(selected, kProtocolJava189));
                OpenProtocolPicker(m);
                Check(m.protocolHighlight && SceneHasId(Build(m, a), kProtocolJava1201));
                SelectProtocol(m, 2);
                Check(m.javaProtocol == 2 && SceneHasText(Build(m, a), "Java 1.20.1 (763)"));
                SelectProtocol(m, false);
            }
    }
    m.page = TitlePage::AddRealm;
    OpenProtocolPicker(m);
    Check(!m.protocolOpen && Build(m, l).scene.nodes.empty());
    std::cout << checks << " protocol dropdown layout, scene and selection checks passed\n";
}
