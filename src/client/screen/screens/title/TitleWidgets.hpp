#pragma once
#include "client/screen/screens/title/TitleScreen.hpp"
#include "client/ui/SceneKit.hpp"

namespace perlin::ui::title_layout {
    SceneNode& Fill(SceneBuilder& b, int x, int y, int w, int h, const char* color, int z);
    SceneNode& Sprite(SceneBuilder& b, int x, int y, int w, int h, const std::string& src,
                      const std::string& nine = {}, const std::string& cls = {},
                      const std::string& z = "auto");
    void Txt(SceneBuilder& b, int x, int y, int w, std::vector<SceneRun> runs, const std::string& cls = {},
             int z = 4, bool clip = false);
    void Tip(SceneBuilder& b, int buttonW, const std::string& text);
    void Btn(SceneBuilder& b, const std::string& id, int x, int y, int w, const std::string& label,
             bool off = false, const std::string& tip = {});
    void Head(SceneBuilder& b, const std::string& key, int x, int y, int size, const std::string& z = "auto");
    void HeadBtn(SceneBuilder& b, const std::string& id, int x, int y, int w, const std::string& label,
                 const std::string& head);
    void IconBtn(SceneBuilder& b, const std::string& id, int x, int y, const std::string& icon);
    void PingBars(SceneBuilder& b, int x, int y, ServerEntry::Status status, int pingMs, int spinner);
    std::string Fit(const std::string& text, int widthPx);
    void RowText(SceneBuilder& b, int x, int y, int w, const std::string& text, const std::string& cls = "");
    void Text(SceneBuilder& b, int x, int y, int w, const std::string& text, const std::string& cls = "");
    void Plain(SceneBuilder& b, int x, int y, int w, const std::string& text, const std::string& cls = "",
               int z = 4);
    void Backdrop(SceneBuilder& b, const TitleModel& m, int w, int h);
    void ListBand(SceneBuilder& b, const TitleModel& m, int w, int top, int bottom);
    void Field(SceneBuilder& b, const std::string& id, int x, int y, int w, const std::string& value,
               bool focused, bool caret);
    void Panel(SceneBuilder& b, int x, int y, int w, int h);
    void Shade(SceneBuilder& b, int w, int h);
    void Panorama(SceneBuilder& b, int w, int h);
    void PanoramaFallback(SceneBuilder& b, const TitleModel& m, int w, int h);
    void SmallBtn(SceneBuilder& b, const std::string& id, int x, int y, int w, const std::string& label);

}
