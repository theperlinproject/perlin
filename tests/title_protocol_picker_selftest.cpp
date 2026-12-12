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
    using perlin::java::TargetProtocol;
    namespace j = perlin::java;
    TitleModel m;
    m.page = TitlePage::Edit;
    const auto l = ServerProtocolLayout(426, 240, true);
    for (auto page : {TitlePage::Edit, TitlePage::Direct}) {
        m.page = page;
        for (int width : {240, 320, 426, 640, 1280})
            for (int height : {200, 240, 360, 720}) {
                auto a = ServerProtocolLayout(width, height, page == TitlePage::Edit);
                Check(a.x >= 0 && a.x + a.width <= width && a.picker + 20 < a.action &&
                      a.cancel + 20 <= height);
                Check(a.popup >= 0 && a.popup + kProtocolPopupHeight <= height);
                for (const auto& choice : kServerProtocols) {
                    SelectProtocol(m, choice.protocol);
                    auto closed = Build(m, a);
                    Check(SceneHasId(closed, kProtocolDropdown) && SceneHasText(closed, choice.name));
                    for (const auto& c : kServerProtocols)
                        Check(!SceneHasId(closed, c.button));
                    OpenProtocolPicker(m);
                    auto open = Build(m, a);
                    Check(m.protocolOpen && m.protocolHighlight == choice.protocol);
                    for (const auto& c : kServerProtocols)
                        Check(SceneHasId(open, c.button) && SceneHasText(open, c.name));
                    const auto* node = Find(open.scene.nodes, kProtocolDropdown);
                    Check(node && node->y == a.picker && node->h == 20);
                    Check(open.scene.nodes.size() == 2 && open.scene.nodes.back().z == "30" &&
                          open.scene.nodes.back().y == a.popup);
                    MoveProtocolHighlight(m, 1);
                    Check(m.protocolOpen && m.serverProtocol == choice.protocol);
                    SelectProtocol(m, m.protocolHighlight);
                    const int last = static_cast<int>(kServerProtocols.size()) - 1;
                    const int next = std::min(ProtocolIndex(choice.protocol) + 1, last);
                    Check(!m.protocolOpen && m.serverProtocol == kServerProtocols[next].protocol);
                }
                OpenProtocolPicker(m);
                for (size_t i = 1; i < kServerProtocols.size(); ++i)
                    MoveProtocolHighlight(m, -1);
                Check(m.protocolHighlight == TargetProtocol::Bedrock);
                SelectProtocol(m, m.protocolHighlight);
            }
    }
    std::string host;
    uint16_t port = 0;
    for (const auto& choice : kServerProtocols) {
        auto address = j::Target("[::1]:25566", choice.protocol);
        Check(j::ProtocolForTarget(address) == choice.protocol);
        Check(j::Address(address) == "[::1]:25566");
        Check(j::Target(address, choice.protocol) == address);
        if (choice.protocol != TargetProtocol::Bedrock) {
            Check(j::IsTarget(address) && j::ParseTarget(address, host, port) && host == "::1" &&
                  port == 25566);
            Check(static_cast<uint32_t>(j::VersionForTarget(address)) ==
                  static_cast<uint32_t>(choice.protocol));
        }
    }
    Check(j::Target("example.org", TargetProtocol::Java1122) == "java+340://example.org");
    Check(j::Target("java+340://example.org", TargetProtocol::Java189) == "java://example.org");
    Check(j::Target("java+340://example.org", TargetProtocol::Bedrock) == "example.org");
    Check(j::ParseTarget("java+340://localhost", host, port) && host == "localhost" && port == 25565);
    Check(!j::ParseTarget("java+340://localhost:0", host, port));
    Check(!j::ParseTarget("java+340://localhost/path", host, port));
    m.page = TitlePage::AddRealm;
    OpenProtocolPicker(m);
    Check(!m.protocolOpen && Build(m, l).scene.nodes.empty());
    std::cout << checks << " protocol dropdown layout, scene, target and selection checks passed\n";
}
