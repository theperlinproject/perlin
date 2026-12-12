// Production JSON UI resolver/layout/scene/text/canvas, with a standalone GLX test backend.
#include "client/ui/JsonUi.hpp"
#include "client/ui/UiLayout.hpp"
#include "client/ui/SceneEmit.hpp"
#include "client/ui/draw/SceneView.hpp"
#include "client/systems/text/McFont.hpp"
#include "client/ui/HudData.hpp"
#include "util/FileIo.hpp"
#include "glx_minimal.hpp"
#include <png.h>
#include <cstdio>
#include <jpeglib.h>
#include <csetjmp>
#include "client/systems/sprites/UiImagePath.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <chrono>
#include <unordered_map>
#include <unordered_set>
#include <algorithm>
#include <cstdlib>
#include <cmath>
namespace fs = std::filesystem;
using namespace perlin;
using namespace perlin::ui;
using namespace perlin::ui::draw;
struct PixelImage {
    int w = 0, h = 0;
    std::vector<uint8_t> rgba;
};
static PixelImage ReadPng(const fs::path& path) {
    png_image p{};
    p.version = PNG_IMAGE_VERSION;
    if (!png_image_begin_read_from_file(&p, path.c_str()))
        return {};
    if (!p.width || !p.height || p.width > 8192 || p.height > 8192) {
        png_image_free(&p);
        return {};
    }
    p.format = PNG_FORMAT_RGBA;
    PixelImage out{static_cast<int>(p.width), static_cast<int>(p.height),
                   std::vector<uint8_t>(PNG_IMAGE_SIZE(p))};
    if (!png_image_finish_read(&p, nullptr, out.rgba.data(), 0, nullptr)) {
        png_image_free(&p);
        return {};
    }
    png_image_free(&p);
    return out;
}
struct JpegReadError {
    jpeg_error_mgr base;
    jmp_buf jump;
};
static void JpegFailure(j_common_ptr c) {
    longjmp(reinterpret_cast<JpegReadError*>(c->err)->jump, 1);
}
static PixelImage ReadJpeg(const fs::path& path) {
    FILE* file = std::fopen(path.c_str(), "rb");
    if (!file)
        return {};
    jpeg_decompress_struct c{};
    JpegReadError err{};
    c.err = jpeg_std_error(&err.base);
    err.base.error_exit = JpegFailure;
    // Keep C++ allocations outside the error-prone C decoder call stack.
    auto out = std::make_unique<PixelImage>();
    if (setjmp(err.jump)) {
        jpeg_destroy_decompress(&c);
        std::fclose(file);
        return {};
    }
    jpeg_create_decompress(&c);
    jpeg_stdio_src(&c, file);
    jpeg_read_header(&c, TRUE);
    if (!c.image_width || !c.image_height || c.image_width > 8192 || c.image_height > 8192) {
        jpeg_destroy_decompress(&c);
        std::fclose(file);
        return {};
    }
    c.out_color_space = JCS_RGB;
    jpeg_start_decompress(&c);
    out->w = static_cast<int>(c.output_width);
    out->h = static_cast<int>(c.output_height);
    out->rgba.resize(static_cast<size_t>(out->w) * out->h * 4);
    auto row = (*c.mem->alloc_sarray)(reinterpret_cast<j_common_ptr>(&c), JPOOL_IMAGE, c.output_width * 3, 1);
    while (c.output_scanline < c.output_height) {
        const size_t y = c.output_scanline;
        jpeg_read_scanlines(&c, row, 1);
        for (int x = 0; x < out->w; ++x) {
            auto* dst = out->rgba.data() + (y * out->w + x) * 4;
            dst[0] = row[0][x * 3];
            dst[1] = row[0][x * 3 + 1];
            dst[2] = row[0][x * 3 + 2];
            dst[3] = 255;
        }
    }
    jpeg_finish_decompress(&c);
    jpeg_destroy_decompress(&c);
    std::fclose(file);
    return std::move(*out);
}
static void SavePng(const fs::path& path, int w, int h, const std::vector<uint8_t>& rgb) {
    png_image p{};
    p.version = PNG_IMAGE_VERSION;
    p.width = w;
    p.height = h;
    p.format = PNG_FORMAT_RGB;
    if (!png_image_write_to_file(&p, path.c_str(), 0, rgb.data(), 0, nullptr))
        throw std::runtime_error(p.message);
}
struct PackTextures : TextureSource {
    std::vector<fs::path> packs;
    int scale;
    std::unordered_map<std::string, TexInfo> cache;
    std::unordered_map<std::string, PixelImage> pixels;
    std::unordered_map<std::string, TextureSidecar> metadata;
    std::unordered_set<std::string> missing;
    PackTextures(std::vector<fs::path> p, int s) : packs(std::move(p)), scale(s) {}
    int Device() const override {
        return scale;
    }
    fs::path Find(std::string rel) const {
        fs::path p(rel);
        if (p.is_absolute() || std::ranges::any_of(p, [](const fs::path& c) {
                return c == "..";
            }))
            return {};
        for (const auto& root : packs)
            if (fs::is_regular_file(root / p))
                return root / p;
        return {};
    }
    PixelImage& Image(const std::string& key) {
        if (const auto it = pixels.find(key); it != pixels.end())
            return it->second;
        PixelImage image;
        if (key == "mc:white")
            image = {1, 1, {255, 255, 255, 255}};
        else if (key.starts_with("mcfont:")) {
            const auto& font = McFont::Instance();
            image = {font.AtlasWidth(), font.AtlasHeight(), font.Atlas()};
        } else {
            const auto candidates = UiImageCandidates(key);
            for (const auto& root : packs) {
                for (const auto& name : candidates) {
                    const auto path = root / name;
                    if (!fs::is_regular_file(path))
                        continue;
                    image = ReadPng(path);
                    if (!image.w)
                        image = ReadJpeg(path);
                    if (image.w)
                        break;
                }
                if (image.w)
                    break;
            }
        }
        if (!image.w)
            missing.insert(key);
        return pixels.emplace(key, std::move(image)).first->second;
    }
    TextureSidecar Sidecar(const std::string& key) override {
        if (const auto it = metadata.find(key); it != metadata.end())
            return it->second;
        fs::path rel(key);
        rel.replace_extension(".json");
        TextureSidecar result;
        const auto path = Find(rel.generic_string());
        if (!path.empty()) {
            json::Value v;
            std::string error;
            if (json::Value::Parse(file::Read(path), v, error))
                result = ParseTextureSidecar(v);
        }
        metadata[key] = result;
        return result;
    }
    TexInfo Get(const std::string& key) override {
        return GetImage(key, false, false);
    }
    TexInfo GetImage(const std::string& key, bool linear, bool grayscale) override {
        const std::string variant = std::string(linear ? "l" : "p") + (grayscale ? "g:" : "c:") + key;
        if (const auto it = cache.find(variant); it != cache.end())
            return it->second;
        auto& image = Image(key);
        if (!image.w)
            return {};
        auto rgba = image.rgba;
        for (size_t i = 0; i < rgba.size(); i += 4) {
            if (grayscale)
                rgba[i] = rgba[i + 1] = rgba[i + 2] =
                    (54u * rgba[i] + 183u * rgba[i + 1] + 19u * rgba[i + 2] + 128u) / 256u;
            for (int c = 0; c < 3; ++c)
                rgba[i + c] = (rgba[i + c] * rgba[i + 3] + 127) / 255;
        }
        GLuint id = 0;
        glGenTextures(1, &id);
        glBindTexture(GL_TEXTURE_2D, id);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, linear ? GL_LINEAR : GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, linear ? GL_LINEAR : GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, image.w, image.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
        return cache.emplace(variant, TexInfo{id, image.w, image.h}).first->second;
    }
};
struct Data : UiData {
    json::Value bindings = json::Value::MakeObject(), collections = json::Value::MakeObject();
    HudState hud;
    HudData hudData{hud};
    bool Global(const std::string& key, json::Value& out) const override {
        if (auto* v = bindings.Find(key)) {
            out = *v;
            return true;
        }
        return hudData.Global(key, out);
    }
    int CollectionSize(const std::string& key) const override {
        auto* v = collections.Find(key);
        return v && v->IsArray() ? static_cast<int>(v->array.size()) : hudData.CollectionSize(key);
    }
    bool CollectionValue(const std::string& key, int index, const std::string& binding,
                         json::Value& out) const override {
        auto* v = collections.Find(key);
        if (!v || !v->IsArray() || index < 0 || static_cast<size_t>(index) >= v->array.size()) {
            if (key == "form_buttons" &&
                (binding == "#form_button_text" || binding == "#form_button_texture" ||
                 binding == "#form_button_texture_file_system")) {
                out = json::Value(std::string());
                return true;
            }
            return hudData.CollectionValue(key, index, binding, out);
        }
        if (auto* p = v->array[index].Find(binding)) {
            out = *p;
            return true;
        }
        return false;
    }
    std::vector<FactoryItem> Factory(const std::string& name) const override {
        std::vector<FactoryItem> result;
        if (name == "server_form_factory") {
            result.push_back({"long_form", {}, {}, -1});
            return result;
        }
        if (name == "buttons")
            for (int i = 0; i < CollectionSize("form_buttons"); ++i)
                result.push_back({"button", {}, "form_buttons", i});
        if (result.empty())
            return hudData.Factory(name);
        return result;
    }
};
struct DisplayWindow {
    Display* d = nullptr;
    XVisualInfo* vis = nullptr;
    GLXContext ctx = nullptr;
    Window win = 0;
    Colormap cm = 0;
    DisplayWindow(int w, int h) {
        d = XOpenDisplay(nullptr);
        if (!d)
            throw std::runtime_error("No X display; use xvfb-run");
        int attrs[] = {GLX_RGBA, GLX_RED_SIZE, 8, GLX_GREEN_SIZE, 8, GLX_BLUE_SIZE, 8, 0};
        vis = glXChooseVisual(d, DefaultScreen(d), attrs);
        if (!vis)
            throw std::runtime_error("No GLX visual");
        const Window root = RootWindow(d, vis->screen);
        cm = XCreateColormap(d, root, vis->visual, AllocNone);
        XSetWindowAttributes swa{};
        swa.colormap = cm;
        swa.event_mask = StructureNotifyMask | ExposureMask;
        swa.border_pixel = 0;
        win = XCreateWindow(d, root, 0, 0, w, h, 0, vis->depth, InputOutput, vis->visual,
                            CWColormap | CWEventMask | CWBorderPixel, &swa);
        XStoreName(d, win, "Perlin JSON UI visual capture");
        XMapWindow(d, win);
        XSync(d, False);
        ctx = glXCreateContext(d, vis, nullptr, True);
        if (!ctx || !glXMakeCurrent(d, win, ctx))
            throw std::runtime_error("GLX context failed");
        glDrawBuffer(GL_FRONT);
        glReadBuffer(GL_FRONT);
        std::cout << "GL_RENDERER=" << glGetString(GL_RENDERER) << " GL_VERSION=" << glGetString(GL_VERSION)
                  << " window=" << win << "\n";
    }
    ~DisplayWindow() {
        if (d) {
            if (ctx) {
                glXMakeCurrent(d, 0, nullptr);
                glXDestroyContext(d, ctx);
            }
            if (win)
                XDestroyWindow(d, win);
            if (cm)
                XFreeColormap(d, cm);
            if (vis)
                XFree(vis);
            XCloseDisplay(d);
        }
    }
};
static void Draw(const Rendered& r, int gw, int gh, int scale) {
    glViewport(0, 0, gw * scale, gh * scale);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, gw, gh, 0, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glDisable(GL_DITHER);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_SCISSOR_TEST);
    float bg = 0;
    if (const char* value = std::getenv("PERLIN_UI_VISUAL_BG"))
        bg = std::clamp(static_cast<float>(std::atof(value)), 0.0f, 1.0f);
    glClearColor(bg, bg, bg, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_TEXTURE_2D);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    for (const auto& b : r.batches) {
        if (b.glint)
            continue;
        if (b.scissor) {
            glEnable(GL_SCISSOR_TEST);
            glScissor(b.rect[0], gh * scale - b.rect[1] - b.rect[3], b.rect[2], b.rect[3]);
        } else
            glDisable(GL_SCISSOR_TEST);
        glBindTexture(GL_TEXTURE_2D, b.texture);
        glBegin(GL_TRIANGLES);
        for (uint32_t idx : b.indices) {
            const auto& v = b.vertices.at(idx);
            const auto c = v.abgr;
            glColor4ub(c & 255, (c >> 8) & 255, (c >> 16) & 255, c >> 24);
            glTexCoord2f(v.u, v.v);
            glVertex2f(v.x, v.y);
        }
        glEnd();
    }
    glDisable(GL_SCISSOR_TEST);
    glFinish();
    if (glGetError() != 0)
        throw std::runtime_error("OpenGL submission failed");
}
int main(int argc, char** argv) try {
    if (argc < 7) {
        std::cerr
            << "usage: ui_visual_capture <namespace.screen> <guiW> <guiH> <integer-scale> <output.png> <pack root (highest priority)> [lower packs...]\n";
        return 2;
    }
    const int gw = std::stoi(argv[2]), gh = std::stoi(argv[3]), scale = std::stoi(argv[4]);
    if (gw < 1 || gh < 1 || scale < 1 || scale > 8 || gw > 4096 / scale || gh > 4096 / scale)
        throw std::runtime_error("Invalid viewport");
    std::vector<fs::path> roots;
    std::vector<std::string> uiRoots;
    for (int i = 6; i < argc; ++i) {
        roots.emplace_back(argv[i]);
        uiRoots.push_back((roots.back() / "ui").string());
    }
    DisplayWindow display(gw * scale, gh * scale);
    PackTextures textures(roots, scale);
    for (const char* name : {"font/default8.png", "textures/font/default8.png"}) {
        const auto path = textures.Find(name);
        if (path.empty())
            continue;
        const auto img = ReadPng(path);
        if (img.w && McFont::Instance().LoadSheet(img.rgba.data(), img.w, img.h))
            break;
    }
    for (auto it = roots.rbegin(); it != roots.rend(); ++it) {
        std::error_code ec;
        for (const auto& entry : fs::directory_iterator(*it / "font", ec)) {
            const auto name = entry.path().filename().string();
            unsigned page = 0;
            if (name.size() != 12 || !name.starts_with("glyph_") || !name.ends_with(".png") ||
                std::sscanf(name.c_str() + 6, "%2x", &page) != 1)
                continue;
            const auto img = ReadPng(entry.path());
            if (img.w)
                McFont::Instance().AddGlyphPage(page, img.rgba, img.w, img.h);
        }
    }
    std::cout << "bitmap_font=" << (McFont::Instance().Builtin() ? "Perlin_builtin_fallback" : "pack_sheet")
              << "\n";
    UiLibrary lib;
    lib.SetRoots(uiRoots);
    if (!lib.Scan())
        throw std::runtime_error("No pack UI definitions");
    BuildReport report;
    auto vars = EngineRootVariables();
    Data data;
    if (const char* path = std::getenv("PERLIN_UI_VISUAL_DATA")) {
        json::Value state;
        std::string error;
        if (!json::Value::Parse(file::Read(path), state, error))
            throw std::runtime_error("Invalid data JSON: " + error);
        if (auto* v = state.Find("bindings"))
            data.bindings = *v;
        if (auto* v = state.Find("collections"))
            data.collections = *v;
        if (auto* v = state.Find("variables"); v && v->IsObject())
            for (const auto& [k, val] : v->object)
                vars[k] = val;
        if (auto* v = state.Find("hud_title"); v && v->IsString()) {
            data.hud.visible = true;
            data.hud.title = v->string;
            data.hud.titleAlpha = 1.0f;
            data.hud.titleSerial = 1;
        }
        if (auto* v = state.Find("hud_subtitle"); v && v->IsString())
            data.hud.subtitle = v->string;
        if (auto* v = state.Find("chat_messages"); v && v->IsArray()) {
            data.hud.visible = true;
            uint64_t id = 1;
            for (const auto& message : v->array)
                if (message.IsString()) {
                    data.hud.rawChat.push_back({message.string, id++, 0});
                    McFont::Instance().Width(message.string);
                }
        }
    }
    const auto start = std::chrono::steady_clock::now();
    auto tree = BuildTree(lib, argv[1], vars, report, !std::getenv("PERLIN_UI_VISUAL_EAGER"));
    if (!tree)
        throw std::runtime_error("Screen not found");
    UiServices svc;
    svc.factoryTemplate = [&](DeferredFactory& factory) {
        return CompileFactory(lib, factory, report);
    };
    svc.textureSize = [&](const std::string& k, int& w, int& h) {
        auto& t = textures.Image(k);
        w = t.w;
        h = t.h;
        return w > 0 && h > 0;
    };
    svc.textureAnimation = [&](const std::string& k) {
        return textures.Sidecar(k).animation;
    };
    svc.textureBaseSize = [&](const std::string& k, int& w, int& h) {
        auto meta = textures.Sidecar(k);
        w = meta.baseW;
        h = meta.baseH;
        return w > 0 && h > 0;
    };
    svc.textWidth = [](const std::string& str, float s, FontKind) {
        return McFont::Instance().Width(str, s);
    };
    svc.lineHeight = [](float s, FontKind) {
        return 9 * s;
    };
    svc.localize = [](const std::string& s) {
        return s;
    };
    const auto built = std::chrono::steady_clock::now();
    AnimHost anim;
    std::unordered_map<std::string, json::Value> animDefs;
    if (std::getenv("PERLIN_UI_VISUAL_TIME")) {
        svc.anim = &anim;
        svc.animDef = [&](const std::string& ref, const std::string& ns) {
            std::string full = ref;
            if (full.starts_with("@"))
                full.erase(0, 1);
            if (!full.contains('.'))
                full = ns + "." + full;
            if (auto it = animDefs.find(full); it != animDefs.end())
                return it->second;
            BuildReport ignored;
            auto n = BuildTree(lib, full, vars, ignored);
            return animDefs.emplace(full, n ? n->props : json::Value::MakeObject()).first->second;
        };
    }
    if (const char* scroll = std::getenv("PERLIN_UI_VISUAL_SCROLL"))
        svc.scrollOffset = std::max(0.0, std::atof(scroll));
    auto layout = EvaluateTree(*tree, data, svc, gw, gh);
    if (!layout)
        throw std::runtime_error("Layout failed");
    if (const char* time = std::getenv("PERLIN_UI_VISUAL_TIME")) {
        anim.now = std::max(0.0, std::atof(time));
        layout = EvaluateTree(*tree, data, svc, gw, gh);
        layout = EvaluateTree(*tree, data, svc, gw, gh);
    }
    if (const char* exitTime = std::getenv("PERLIN_UI_VISUAL_EXIT_ELAPSED")) {
        if (!svc.anim)
            throw std::runtime_error("Exit capture requires PERLIN_UI_VISUAL_TIME");
        anim.Fire("screen.exit_pop");
        layout = EvaluateTree(*tree, data, svc, gw, gh);
        const double duration = anim.TransitionRemaining("screen.exit_pop");
        anim.now += std::max(0.0, std::atof(exitTime));
        layout = EvaluateTree(*tree, data, svc, gw, gh);
        std::cout << "exit_duration=" << duration
                  << " remaining=" << anim.TransitionRemaining("screen.exit_pop") << "\n";
    }
    const auto evaluated = std::chrono::steady_clock::now();
    const auto elapsed = [](auto a, auto b) {
        return std::chrono::duration<double, std::milli>(b - a).count();
    };
    size_t evaluatedNodes = 0, visibleNodes = 0;
    const auto count = [&](const auto& self, const LNode& n) -> void {
        ++evaluatedNodes;
        if (n.visible)
            ++visibleNodes;
        for (const auto& k : n.kids)
            self(self, *k);
    };
    count(count, *layout);
    std::cout << "build_ms=" << elapsed(start, built) << " eval_ms=" << elapsed(built, evaluated)
              << " evaluated_nodes=" << evaluatedNodes << " visible_nodes=" << visibleNodes << "\n";
    SceneEmitter emitter;
    if (const char* scroll = std::getenv("PERLIN_UI_VISUAL_SCROLL"))
        emitter.SetScroll(std::max(0.0, std::atof(scroll)));
    auto doc = emitter.Emit(*layout, gw, gh, EmitLayout::Screen);
    Rendered rendered;
    RenderScene(doc.scene, {}, textures, gw, gh, rendered);
    std::cout << "scroll_content=" << emitter.ContentHeight()
              << " scroll_viewport=" << emitter.ViewportHeight() << "\n";
    if (data.CollectionSize("form_buttons") > 0) {
        const auto state = CheckFormButtons(*layout, doc, anim);
        std::cout << "form_button_validation="
                  << (state == FormContentState::Present   ? "present"
                      : state == FormContentState::Pending ? "pending"
                                                           : "missing")
                  << "\n";
    }
    // Warm evaluation/emit benchmark: same data, no image decoding or GL readback in the timing.
    if (const char* repeats = std::getenv("PERLIN_UI_VISUAL_BENCH")) {
        const int frames = std::clamp(std::atoi(repeats), 1, 1000);
        const double fixedTime = anim.now;
        std::vector<double> timings;
        timings.reserve(frames);
        for (int i = 0; i < frames; ++i) {
            const auto t0 = std::chrono::steady_clock::now();
            anim.now = fixedTime;
            auto next = EvaluateTree(*tree, data, svc, gw, gh);
            auto scene = emitter.Emit(*next, gw, gh, EmitLayout::Screen);
            Rendered frame;
            RenderScene(scene.scene, {}, textures, gw, gh, frame);
            timings.push_back(elapsed(t0, std::chrono::steady_clock::now()));
        }
        std::sort(timings.begin(), timings.end());
        double total = 0;
        for (double ms : timings)
            total += ms;
        std::cout << "warm_frames=" << frames << " mean_ms=" << total / frames
                  << " median_ms=" << timings[frames / 2]
                  << " p95_ms=" << timings[std::min(frames - 1, frames * 95 / 100)] << "\n";
    }
    if (const char* hover = std::getenv("PERLIN_UI_VISUAL_HOVER")) {
        float x = 0, y = 0;
        if (std::sscanf(hover, "%f,%f", &x, &y) == 2) {
            const int hit = HitTest(rendered, x, y);
            HoverSet h;
            if (hit >= 0)
                HoverChain(rendered, hit, h);
            RenderScene(doc.scene, h, textures, gw, gh, rendered);
        }
    }
    Draw(rendered, gw, gh, scale);
    XSync(display.d, False);
    const int w = gw * scale, h = gh * scale;
    std::vector<uint8_t> rgb(static_cast<size_t>(w) * h * 3);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGB, GL_UNSIGNED_BYTE, rgb.data());
    for (int y = 0; y < h / 2; ++y)
        std::swap_ranges(rgb.begin() + static_cast<size_t>(y) * w * 3,
                         rgb.begin() + static_cast<size_t>(y + 1) * w * 3,
                         rgb.begin() + static_cast<size_t>(h - 1 - y) * w * 3);
    SavePng(argv[5], w, h, rgb);
    std::ofstream(std::string(argv[5]) + ".scene.txt") << DumpScene(doc);
    size_t verts = 0;
    for (const auto& b : rendered.batches)
        verts += b.vertices.size();
    std::cout << "nodes=" << report.nodes << " batches=" << rendered.batches.size() << " vertices=" << verts
              << " missing_controls=" << report.missingControls.size()
              << " unresolved_vars=" << report.unresolvedVariables.size()
              << " missing_textures=" << textures.missing.size()
              << " custom_renderers=" << emitter.UnknownRenderers().size() << "\n";
    for (const auto& k : textures.missing)
        std::cerr << "missing texture: " << k << "\n";
    for (const auto& k : report.missingControls)
        std::cerr << "missing control: " << k << "\n";
    for (const auto& k : report.unresolvedVariables)
        std::cerr << "unresolved variable: " << k << "\n";
    for (const auto& k : emitter.UnknownRenderers())
        std::cerr << "unsupported custom renderer: " << k << "\n";
    if (const char* hold = std::getenv("PERLIN_UI_VISUAL_HOLD_MS"))
        std::this_thread::sleep_for(std::chrono::milliseconds(std::clamp(std::atoi(hold), 0, 30000)));
    return report.missingControls.empty() && textures.missing.empty() && emitter.UnknownRenderers().empty()
               ? 0
               : 3;
} catch (const std::exception& ex) {
    std::cerr << ex.what() << "\n";
    return 1;
}
