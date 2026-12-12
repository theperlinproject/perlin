#include "client/screen/screens/ScreenInternal.hpp"
#include "client/screen/screens/pause/PauseFrame.hpp"
#include <algorithm>
#include <cstdio>
#include "util/Strings.hpp"
#include "util/Utf8.hpp"
#include "util/Log.hpp"
#include "client/ui/SceneKit.hpp"
#include "client/ui/Scene.hpp"
#include "client/ui/ModCardLayout.hpp"
namespace perlin::screen {
    void PauseScreen::UpdateModsPage(PauseFrame& f, const PackMenuInput& in) {
        auto& assets = ui::UiAssets::Instance();
        auto& [hud, live, fbW, fbH, now, preview, scale, guiW, guiH, mx, my, down, clickReady] = f;
        [[maybe_unused]] const float gx = in.gx, gy = in.gy, wheel = in.wheel;
        [[maybe_unused]] bool click = in.click;
        [[maybe_unused]] const auto inside = [&](float x, float y, float w, float h) {
            return gx >= x && gx < x + w && gy >= y && gy < y + h;
        };
        const std::string modDir = paths::DataDir() + "/mods";
        auto& mm = services.manager;
        const std::vector<mods::ModInfo> all = mm.List();
        ui::ModEntry unused;
        (void)unused;
        if (packUi.modIconStamp.find("*default") == packUi.modIconStamp.end()) {
            packUi.modIconStamp["*default"] = "1";
            Texture t;
            t.width = t.height = 16;
            const auto pixels = ui::DefaultModIcon();
            t.pixels.assign(pixels.begin(), pixels.end());
            assets.SetHead("mod:default", t);
        }
        const std::string needle = str::Lower(packUi.modSearch);
        std::vector<const mods::ModInfo*> shown;
        for (const mods::ModInfo& info : all) {
            if (!needle.empty() && !str::Lower(info.displayName).contains(needle) &&
                !str::Lower(info.name).contains(needle) && !str::Lower(info.description).contains(needle))
                continue;
            shown.push_back(&info);
        }
        const auto badgeFor = [&](const mods::ModInfo& info, int& color) {
            const std::string state = info.needsApproval ? std::string("approval")
                                      : info.enabled     ? info.state
                                                         : std::string("disabled");
            color = state == "running" ? 2 : state == "disabled" ? 3 : state == "loading" ? 0 : 1;
            if (state == "running")
                return i18n::TrOr("perlin.mods.running", "Running");
            if (state == "singleplayer")
                return i18n::TrOr("perlin.mods.singleplayer", "Singleplayer");
            if (state == "unsupported target")
                return i18n::TrOr("perlin.mods.unsupported_target", "Unsupported target");
            if (state == "disabled")
                return i18n::TrOr("perlin.mods.disabled", "Disabled");
            if (state == "approval")
                return i18n::TrOr("perlin.mods.approval", "Needs approval");
            if (state == "loading")
                return i18n::TrOr("perlin.mods.loading", "Loading");
            if (state == "unresponsive")
                return i18n::TrOr("perlin.mods.stuck", "Stuck");
            return i18n::TrOr("perlin.mods.error", "Error");
        };
        const auto iconFor = [&](const mods::ModInfo& info) {
            if (info.iconPath.empty())
                return std::string("mchead:mod:default");
            std::error_code e;
            const std::string stamp = std::to_string(static_cast<long long>(
                std::filesystem::last_write_time(info.iconPath, e).time_since_epoch().count()));
            std::string& seen = packUi.modIconStamp["mod:" + info.name];
            if (seen != stamp) {
                seen = stamp;
                Texture t;
                if (LoadTexture(info.iconPath, t))
                    assets.SetHead("mod:" + info.name, t);
            }
            return "mchead:mod:" + info.name;
        };
        int selectedIndex = -1;
        for (size_t i = 0; i < shown.size(); i++)
            if (shown[i]->name == packUi.modSelected)
                selectedIndex = static_cast<int>(i);
        if (selectedIndex < 0 && !shown.empty()) {
            selectedIndex = 0;
            packUi.modSelected = shown[0]->name;
        }
        std::vector<ui::ModEntry> entries;
        for (const mods::ModInfo* info : shown) {
            ui::ModEntry e;
            e.name = info->displayName.empty() ? info->name : info->displayName;
            e.desc = info->description.empty() ? i18n::TrOr("perlin.mods.noDescription", "A WebAssembly mod.")
                                               : info->description;
            e.badge = badgeFor(*info, e.badgeColor);
            e.icon = iconFor(*info);
            entries.push_back(e);
        }
        ui::ModDetail detail;
        if (selectedIndex >= 0) {
            const mods::ModInfo& info = *shown[static_cast<size_t>(selectedIndex)];
            detail.valid = true;
            detail.name = entries[static_cast<size_t>(selectedIndex)].name;
            detail.badge = entries[static_cast<size_t>(selectedIndex)].badge;
            detail.badgeColor = entries[static_cast<size_t>(selectedIndex)].badgeColor;
            detail.icon = entries[static_cast<size_t>(selectedIndex)].icon;
            detail.version = info.version.empty() ? std::string() : "v" + info.version;
            detail.author =
                info.author.empty() ? std::string() : i18n::TrOr("perlin.mods.by", "By ") + info.author;
            detail.toggleEnabled = info.enabled;
            detail.toggleLabel = info.enabled         ? i18n::TrOr("perlin.mods.disable", "Disable")
                                 : info.needsApproval ? i18n::TrOr("perlin.mods.allow", "Allow & Enable")
                                                      : i18n::TrOr("perlin.mods.enable", "Enable");
            detail.reloadLabel = i18n::TrOr("perlin.mods.reload", "Reload");
            detail.hasSettings = info.hasSettings && info.enabled;
            detail.settingsLabel = i18n::TrOr("perlin.mods.settings", "Settings");
            std::string body = info.description.empty()
                                   ? i18n::TrOr("perlin.mods.noDescription", "A WebAssembly mod.")
                                   : info.description;
            if (info.requested) {
                std::string asks;
                const auto add = [&](abi::Permission p, const char* text) {
                    if (info.requested & static_cast<uint32_t>(p))
                        asks += std::string(asks.empty() ? "" : ", ") + text;
                };
                add(abi::Permission::Network, "use the internet");
                add(abi::Permission::Files, "copy, move and download files");
                add(abi::Permission::Control, "act for you (chat, commands, movement, options)");
                add(abi::Permission::Packets, "send raw game packets");
                add(abi::Permission::Native, "read the game window and graphics-device handles");
                body += "\n\n" + std::string(info.needsApproval ? "This mod asks to: " : "Allowed to: ") +
                        asks + ".";
                if (info.needsApproval)
                    body += " It stays off until you press Allow & Enable.";
            }
            if (!info.error.empty())
                body += "\n\n" + i18n::TrOr("perlin.mods.errorLabel", "Error") + ": " + info.error;
            body += "\n\n" + i18n::TrOr("perlin.mods.file", "File") + ": " + info.name + "/" +
                    std::filesystem::path(info.path).filename().string() + " (" + std::to_string(info.size) +
                    " bytes" +
                    (info.arch.empty()       ? std::string()
                     : info.arch == "wasm64" ? ", 64-bit"
                                             : ", 32-bit") +
                    ")";
            if (!info.hooks.empty()) {
                body += "\n" + i18n::TrOr("perlin.mods.hooks", "Hooks") + ": ";
                for (size_t i = 0; i < info.hooks.size(); i++)
                    body += (i ? ", " : "") + info.hooks[i];
            }
            if (!info.permissions.empty()) {
                body += "\n" + i18n::TrOr("perlin.mods.permissions", "Permissions") + ": ";
                for (size_t i = 0; i < info.permissions.size(); i++)
                    body += (i ? ", " : "") + info.permissions[i];
            }
            {
                std::string commandsText;
                for (const mods::PluginCommand& c : mm.Commands())
                    if (c.plugin == info.name)
                        commandsText += (commandsText.empty() ? "/" : ", /") + c.name;
                if (!commandsText.empty())
                    body += "\n" + i18n::TrOr("perlin.mods.commands", "Commands") + ": " + commandsText;
                std::string keysText;
                for (const mods::PluginKey& k : mm.Keys())
                    if (k.plugin == info.name)
                        keysText += (keysText.empty() ? "" : ", ") + k.label + " [" +
                                    Binding::Parse(k.binding).Serialize().substr(
                                        Binding::Parse(k.binding).Serialize().rfind('.') + 1) +
                                    "]";
                if (!keysText.empty())
                    body += "\n" + i18n::TrOr("perlin.mods.keys", "Keys") + ": " + keysText;
            }
            body += "\n" + i18n::TrOr("perlin.mods.loads", "Loads") + ": " + std::to_string(info.loads);
            if (packUi.modTimingName != info.name || now - packUi.modTimingAt >= std::chrono::seconds(1)) {
                packUi.modTimingName = info.name;
                packUi.modTimingAt = now;
                packUi.modTimingText.clear();
                if (info.observedEvents) {
                    char timing[180];
                    std::snprintf(
                        timing, sizeof timing,
                        "\n\nPerformance (host wait): %llu events\nLast %.3f ms | Average %.3f ms | Peak %.3f ms",
                        static_cast<unsigned long long>(info.observedEvents), info.lastEventMs,
                        info.averageEventMs, info.peakEventMs);
                    packUi.modTimingText = timing;
                }
            }
            body += packUi.modTimingText;
            if (!info.website.empty())
                body += "\n\n" + info.website;
            detail.body = body;
        }
        const ui::ModScreenLayout l =
            ui::ComputeModScreenLayout(static_cast<int>(entries.size()), detail, guiW, guiH);
        if (inside(l.rightX, l.detailTextTop, l.rightW, l.detailTextBottom - l.detailTextTop))
            packUi.modDetailScroll -= wheel;
        else if (inside(l.leftX, l.listTop, l.leftW, l.listBottom - l.listTop))
            packUi.modScroll -= wheel;
        packUi.modScroll = std::clamp(packUi.modScroll, 0.0f, l.maxScroll);
        packUi.modDetailScroll = std::clamp(packUi.modDetailScroll, 0.0f, l.maxDetailScroll);
        const auto listBar = ui::MakeScrollbar(l.leftX + l.leftW - 6, l.listTop, l.listBottom - l.listTop,
                                               entries.size() * l.rowH + 4, packUi.modScroll, l.maxScroll);
        const auto detailBar =
            ui::MakeScrollbar(l.rightX + l.rightW - 6, l.detailTextTop, l.detailTextBottom - l.detailTextTop,
                              l.detailContentH + 8, packUi.modDetailScroll, l.maxDetailScroll);
        if (packUi.scrollA.Update(listBar, gx, gy, click, down, packUi.modScroll))
            click = false;
        if (packUi.scrollB.Update(detailBar, gx, gy, click, down, packUi.modDetailScroll))
            click = false;
        const bool caret =
            (std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() / 500) %
                2 ==
            0;
        std::string signature = std::to_string(guiW) + "x" + std::to_string(guiH) + "m" +
                                std::to_string(static_cast<int>(packUi.modScroll)) + "," +
                                std::to_string(static_cast<int>(packUi.modDetailScroll)) + "|" +
                                packUi.modSearch + (caret ? "_" : "") + "|" + packUi.modSelected + "|" +
                                std::to_string(std::hash<std::string>()(detail.body));
        for (const auto& e : entries)
            signature += "|" + e.name + e.badge + e.desc;
        signature += "#" + detail.body + detail.toggleLabel;
        if (signature != optionsUi.signature || !hud.Overlay().HasOverlay()) {
            optionsUi.signature = signature;
            const std::string showing = i18n::TrOr("perlin.mods.showing", "Showing ") +
                                        std::to_string(entries.size()) +
                                        (entries.size() == 1 ? i18n::TrOr("perlin.mods.mod", " mod")
                                                             : i18n::TrOr("perlin.mods.mods", " mods"));
            SubmitPackOverlay(
                hud,
                ui::BuildModScreen(
                    entries, selectedIndex, detail, i18n::TrOr("perlin.mods.title", "Mods"), packUi.modSearch,
                    caret, showing, i18n::TrOr("perlin.mods.search", "Search..."),
                    i18n::TrOr("perlin.mods.openFolder", "Open Mods Folder"), i18n::TrOr("gui.done", "Done"),
                    packUi.modScroll, packUi.modDetailScroll, guiW, guiH),
                "mods");
        }
        hud.Overlay().MouseMove(gx, gy);
        hud.UpdateOverlay(fbW, fbH, services.options.guiScale);
        if (click) {
            if (inside(l.doneX, l.btnY, l.btnW, 20.0f)) {
                LeavePackMenu(f);
                this->leftDown = down;
                return;
            }
            if (inside(l.openX, l.btnY, l.btnW, 20.0f)) {
                OpenPackFolder(modDir);
            } else if (detail.valid && inside(l.toggleX, l.detailBtnY - 1.0f, l.toggleW, 20.0f)) {
                services.toggleMod(packUi.modSelected);
                optionsUi.signature.clear();
            } else if (detail.valid && detail.toggleEnabled &&
                       inside(l.reloadX, l.detailBtnY - 1.0f, l.reloadW, 20.0f)) {
                mm.ReloadMod(packUi.modSelected);
                optionsUi.signature.clear();
            } else if (detail.valid && detail.hasSettings &&
                       inside(l.settingsX, l.detailBtnY - 1.0f, l.settingsW, 20.0f)) {
                services.modRequest.settingsFor = packUi.modSelected;
                this->view = 1;
                optionsUi.page = 11;
                optionsUi.sub = 0;
                optionsUi.signature.clear();
                hud.Overlay().ClearOverlay();
            } else if (gy >= l.listTop && gy < l.listBottom && gx >= l.leftX && gx < l.leftX + l.leftW) {
                for (int i = 0; i < static_cast<int>(shown.size()); i++)
                    if (inside(l.leftX, l.RowY(i, packUi.modScroll),
                               l.leftW - (l.maxScroll > 0 ? 8.0f : 0.0f), l.rowH - 2.0f)) {
                        packUi.modSelected = shown[static_cast<size_t>(i)]->name;
                        packUi.modDetailScroll = 0;
                        optionsUi.signature.clear();
                        break;
                    }
            }
        }
        this->leftDown = down;
    }

}
