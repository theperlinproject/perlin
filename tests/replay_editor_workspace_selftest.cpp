#ifdef NDEBUG
#undef NDEBUG
#endif
#include "client/ui/ReplayControls.hpp"
#include "client/systems/replay/EditorHistory.hpp"
#include <cassert>
#include <cmath>
#include <iostream>
#include <ranges>

using namespace perlin;
int main() {
    for (auto [w, h] : {std::pair{640, 360},
                        {1280, 720},
                        {1920, 1080},
                        {3840, 2160},
                        {320, 240},
                        {1024, 768},
                        {1440, 900}}) {
        const int scale = ui::ReplayEditorScale(w, h);
        assert(scale >= 1);
        for (bool advanced : {false, true})
            for (bool inspector : {false, true})
                for (float dock : {.25f, .36f, .75f}) {
                    ui::EditorLayoutPrefs prefs;
                    prefs.advancedTracks = advanced;
                    prefs.inspector = inspector;
                    prefs.dockFraction = dock;
                    auto basic = ui::ComputeEditorLayout(w / scale, h / scale, prefs);
                    assert(basic.trackCount == (advanced ? 7 : 2));
                    auto l =
                        ui::ComputeEditorLayout(w / scale, h / scale, prefs, ui::kBasicEditorTracks | 0x70);
                    assert(basic.previewAreaH + .01f >= l.previewAreaH);
                    assert(l.trackCount == (advanced ? 7 : 5));
                    assert(l.trackRows[0] == 0 && l.trackRows[4] >= 0);
                    assert(l.dockY >= l.menuH && l.TracksEnd() <= l.scrollY + .01f);
                    assert(l.previewX >= 0 && l.previewY >= l.menuH && l.previewW >= 0 && l.previewH >= 0);
                    assert(l.previewX + l.previewW <= l.sideX + .01f);
                    assert(l.previewY + l.previewH <= l.dockY + .01f);
                    if (l.previewH > 0)
                        assert(std::abs(l.previewW / l.previewH - l.guiW / l.guiH) < .001f);
                    if (!inspector)
                        assert(l.sideW == 0);
                    ui::EditorModel m;
                    m.durationMs = 90000;
                    m.viewSpanMs = 90000;
                    m.timeMs = 45000;
                    m.title = "A project with a long name";
                    m.dirty = true;
                    m.canUndo = true;
                    m.inMs = 5000;
                    m.outMs = 80000;
                    m.hasRange = true;
                    m.mediaSelection = 0;
                    m.keyMs[0] = {1000, 50000};
                    m.markerMs = {17000};
                    m.clips.push_back({0, 15000, 45000, "Title image"});
                    auto built = ui::BuildEditor(m, l);
                    assert(!built.doc.scene.nodes.empty());
                    auto has = [&](const char* id) {
                        return std::ranges::any_of(built.hits, [&](const auto& hit) {
                            return hit.id == id;
                        });
                    };
                    assert(has("m_export") && has("m_preview") && has("m_save") && has("m_undo"));
                    assert(has("t_play") && has("ruler") && has("key:0:0") && has("clip:0") &&
                           has("range_in"));
                    for (auto& n : built.doc.scene.nodes)
                        assert(n.layer == "top");
                    for (const auto& hit : built.hits) {
                        assert(hit.x >= -.01f && hit.y >= -.01f);
                        assert(hit.x + hit.w <= l.guiW + .01f && hit.y + hit.h <= l.guiH + .01f);
                    }
                    assert(std::abs(ui::EditorTimeAtX(l, m, ui::EditorXAtTime(l, m, 12345)) - 12345) < .1);
                }
    }
    replay::Timeline initial, modified, loaded;
    modified.inMs = 4000;
    modified.outMs = 12000;
    modified.scene.fog = 2;
    modified.SetCamera({.tMs = 5000, .x = 2});
    modified.media.push_back({.kind = replay::MediaKind::Image, .file = "image.png", .label = "Image"});
    replay::EditorHistory history;
    assert(!history.Record(initial, initial));
    assert(history.Record(initial, modified));
    assert(history.CanUndo() && !history.CanRedo());
    auto undone = history.Undo(modified);
    assert(undone && *undone == initial);
    auto redone = history.Redo(*undone);
    assert(redone && *redone == modified);
    undone = history.Undo(*redone);
    assert(undone);
    auto branch = initial;
    branch.inMs = 1000;
    assert(history.Record(*undone, branch) && !history.CanRedo());
    assert(replay::Timeline::FromJson(modified.ToJson(), loaded));
    assert(loaded == modified);
    assert(replay::Timeline::FromJson("{}", loaded));
    assert(loaded.inMs < 0 && loaded.outMs < 0);
    for (int i = 0; i < 64; i++) {
        auto next = branch;
        next.inMs += 1;
        assert(history.Record(branch, next));
        branch = next;
    }
    int n = 0;
    while (auto p = history.Undo(branch)) {
        branch = std::move(*p);
        ++n;
    }
    assert(n == 32);
    std::cout << "replay editor workspace: passed\n";
}
