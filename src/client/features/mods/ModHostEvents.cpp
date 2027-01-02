#include "client/features/mods/ModHost.hpp"
#include "client/features/mods/ModHudLogic.hpp"
#include "client/features/mods/ModHudState.hpp"
#include "client/features/mods/ModViews.hpp"
#include "client/systems/bindings/KeyMapping.hpp"
#include "client/systems/bindings/Keys.hpp"
#include "client/systems/mods/ModManager.hpp"
#include "client/ui/PluginLayer.hpp"
#include "network/http/Http.hpp"
#include "util/JsonValue.hpp"
#include "util/Log.hpp"
#include <perlin/peer_api.hpp>

#include <algorithm>
#include <cctype>
#include "util/PublicAddress.hpp"
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#ifndef __EMSCRIPTEN__
#include <httplib.h>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>
#include <netinet/in.h>
#endif
#endif

namespace perlin {
    namespace {
        using Clock = std::chrono::steady_clock;

#ifndef __EMSCRIPTEN__
        bool ResolveSafe(const std::string& host, std::string& address, std::string& error) {
#ifdef _WIN32
            static const bool started = [] {
                WSADATA data;
                return WSAStartup(MAKEWORD(2, 2), &data) == 0;
            }();
            (void)started;
#endif
            addrinfo hints{};
            hints.ai_family = AF_UNSPEC;
            hints.ai_socktype = SOCK_STREAM;
            addrinfo* list = nullptr;
            if (getaddrinfo(host.c_str(), nullptr, &hints, &list) != 0 || !list) {
                error = "could not resolve host";
                return false;
            }
            bool ok = true;
            for (addrinfo* p = list; p; p = p->ai_next)
                if (!util::PublicAddress(p->ai_addr))
                    ok = false;
            if (ok) {
                char buf[64] = {};
                const addrinfo* p = list;
                if (p->ai_family == AF_INET)
                    inet_ntop(AF_INET, &reinterpret_cast<const sockaddr_in*>(p->ai_addr)->sin_addr, buf,
                              sizeof(buf));
                else
                    inet_ntop(AF_INET6, &reinterpret_cast<const sockaddr_in6*>(p->ai_addr)->sin6_addr, buf,
                              sizeof(buf));
                address = buf;
            } else {
                error = "requests to local or private network addresses are blocked";
            }
            freeaddrinfo(list);
            return ok;
        }
#endif
    }

    void ModHost::StartModHttp(const std::string& plugin, uint32_t id, std::string method, std::string url,
                               int timeoutMs, std::vector<std::pair<std::string, std::string>> headers,
                               std::vector<uint8_t> body, std::string savePath) {
        modHttpActive++;
        deps.tasks.Run([this, plugin, id, method = std::move(method), url = std::move(url), timeoutMs,
                        headers = std::move(headers), body = std::move(body),
                        savePath = std::move(savePath)]() {
            abi::EventHttp ev;
            ev.id = id;
#ifdef __EMSCRIPTEN__

            do {
                if (!url.starts_with("https://")) {
                    ev.error = "only https:// URLs are allowed";
                    break;
                }
                std::map<std::string, std::string> extra;
                std::string contentType;
                for (const auto& [k, v] : headers) {
                    std::string lower = k;
                    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) {
                        return static_cast<char>(std::tolower(c));
                    });
                    if (lower == "content-type")
                        contentType = v;
                    else if (lower != "host" && lower != "content-length" && lower != "transfer-encoding" &&
                             lower != "connection")
                        extra[k] = v;
                }
                const perlin::http::Response res =
                    perlin::http::Request({}, 0, true, method, url, std::string(body.begin(), body.end()),
                                          contentType, extra, std::max(1, timeoutMs / 1000));
                if (res.status == 0) {
                    ev.error = "the request failed (offline, or the site does not allow browser requests)";
                    break;
                }
                if (res.body.size() > (savePath.empty() ? (4u << 20) : (64u << 20))) {
                    ev.error =
                        savePath.empty() ? "response larger than 4 MiB" : "download larger than 64 MiB";
                    break;
                }
                ev.status = res.status;
                for (const auto& [k, v] : res.headers)
                    ev.headers.emplace_back(k, v);
                ev.body.assign(res.body.begin(), res.body.end());
                if (!savePath.empty() && ev.status >= 200 && ev.status < 300) {
                    std::error_code ec;
                    std::filesystem::create_directories(std::filesystem::path(savePath).parent_path(), ec);
                    std::ofstream out(savePath, std::ios::binary | std::ios::trunc);
                    out.write(reinterpret_cast<const char*>(ev.body.data()),
                              static_cast<std::streamsize>(ev.body.size()));
                    if (!out)
                        ev.error = "could not write the file";
                    ev.body.clear();
                }
            } while (false);
#else
            do {
                static const std::string scheme = "https://";
                if (!url.starts_with(scheme)) {
                    ev.error = "only https:// URLs are allowed";
                    break;
                }
                const size_t hostStart = scheme.size();
                size_t pathStart = url.find_first_of("/?#", hostStart);
                std::string authority = url.substr(
                    hostStart, pathStart == std::string::npos ? std::string::npos : pathStart - hostStart);
                std::string path = pathStart == std::string::npos ? "/" : url.substr(pathStart);
                if (path[0] != '/')
                    path = "/" + path;
                if (authority.contains('@') || authority.empty()) {
                    ev.error = "invalid URL";
                    break;
                }
                int port = 443;
                std::string host = authority;
                if (const size_t colon = authority.rfind(':');
                    colon != std::string::npos && !authority.contains(']')) {
                    host = authority.substr(0, colon);
                    port = std::atoi(authority.c_str() + colon + 1);
                    if (port <= 0 || port > 65535) {
                        ev.error = "invalid port";
                        break;
                    }
                }
                std::string address, error;
                if (!ResolveSafe(host, address, error)) {
                    ev.error = error;
                    break;
                }
                httplib::SSLClient cli(host, port);
                perlin::http::UseSystemCa(cli);
                cli.set_hostname_addr_map({{host, address}});
                cli.set_connection_timeout(0, timeoutMs * 1000);
                cli.set_read_timeout(timeoutMs / 1000, (timeoutMs % 1000) * 1000);
                cli.set_write_timeout(timeoutMs / 1000, (timeoutMs % 1000) * 1000);
                cli.set_follow_location(false);
                cli.enable_server_certificate_verification(true);
                httplib::Request req;
                req.method = method;
                req.path = path;
                for (const auto& h : headers) {
                    std::string lower = h.first;
                    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) {
                        return static_cast<char>(std::tolower(c));
                    });
                    if (lower == "host" || lower == "content-length" || lower == "transfer-encoding" ||
                        lower == "connection")
                        continue;
                    req.headers.emplace(h.first, h.second);
                }
                if (!body.empty())
                    req.body.assign(body.begin(), body.end());
                bool tooLarge = false;
                req.content_receiver = [&](const char* data, size_t len, uint64_t, uint64_t) {
                    if (ev.body.size() + len > (savePath.empty() ? (4u << 20) : (64u << 20))) {
                        tooLarge = true;
                        return false;
                    }
                    ev.body.insert(ev.body.end(), data, data + len);
                    return true;
                };
                httplib::Response res;
                httplib::Error err = httplib::Error::Success;
                const bool ok = cli.send(req, res, err);
                if (tooLarge) {
                    ev.error =
                        savePath.empty() ? "response larger than 4 MiB" : "download larger than 64 MiB";
                    ev.body.clear();
                    break;
                }
                if (!ok) {
                    ev.error = httplib::to_string(err);
                    break;
                }
                ev.status = res.status;
                for (const auto& h : res.headers) {
                    std::string key = h.first;
                    std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) {
                        return static_cast<char>(std::tolower(c));
                    });
                    ev.headers.emplace_back(std::move(key), h.second);
                }
                if (!savePath.empty() && ev.status >= 200 && ev.status < 300) {
                    std::error_code ec;
                    std::filesystem::create_directories(std::filesystem::path(savePath).parent_path(), ec);
                    std::ofstream out(savePath, std::ios::binary | std::ios::trunc);
                    out.write(reinterpret_cast<const char*>(ev.body.data()),
                              static_cast<std::streamsize>(ev.body.size()));
                    if (!out)
                        ev.error = "could not write the file";
                    ev.body.clear();
                }
            } while (false);
#endif
            {
                std::lock_guard lock(modMutex);
                modHttp.emplace_back(plugin, std::move(ev));
            }
            modHttpActive--;
        });
    }

    void ModHost::NoteModSound(const std::string& name, double x, double y, double z, float volume,
                               float pitch) {
        if (!deps.manager.WantsEvent(abi::Event::Sound))
            return;
        abi::EventSound e;
        e.name = name;
        e.x = x;
        e.y = y;
        e.z = z;
        e.volume = volume;
        e.pitch = pitch;
        if (modSounds.size() < 256)
            modSounds.push_back(std::move(e));
    }

    // The mod channel (ScriptMessagePacket "perlin:<channel>"): the server's content list raises
    // ContentAnnounced; a mod's own channel raises ModChannel. "perlin:" channels other than the
    // content list are the server's own and stay here.
    void ModHost::PumpModChannel(GameSession* live, mods::ModManager& mm) {
        for (ModChannelQueue::Message& m : live->Events().scriptMessages.Take()) {
            if (!m.id.starts_with("perlin:"))
                continue;
            const std::string channel = m.id.substr(7);
            if (channel == "perlin:api") {
                remoteApiRevision = ::perlin::peer_api::ParseRevision(m.data);
                continue;
            }
            if (channel == "perlin:content") {
                json::Value list;
                std::string error;
                if (!json::Value::Parse(m.data, list, error) || !list.IsArray())
                    continue;
                modContent.clear();
                for (const json::Value& v : list.ArrayOrEmpty()) {
                    abi::ContentEntry e;
                    if (const json::Value* k = v.Find("kind"))
                        e.kind = k->StringOr("");
                    if (const json::Value* i = v.Find("id"))
                        e.id = i->StringOr("");
                    if (const json::Value* o = v.Find("owner"))
                        e.owner = o->StringOr("");
                    if (const json::Value* d = v.Find("def"))
                        e.json = d->Dump();
                    if (!e.id.empty() && modContent.size() < 4096)
                        modContent.push_back(std::move(e));
                }
                if (mm.WantsEvent(abi::Event::ContentAnnounced)) {
                    abi::EventContentAnnounced ev;
                    ev.count = static_cast<uint32_t>(modContent.size());
                    abi::Writer w;
                    w.write(ev);
                    mm.Dispatch(abi::Event::ContentAnnounced, w);
                }
                continue;
            }
            if (channel.empty() || channel.starts_with("perlin:") || !mm.WantsEvent(abi::Event::ModChannel))
                continue;
            abi::EventModChannel ev;
            ev.player = 0;
            ev.channel = channel;
            ev.body.assign(m.data.begin(), m.data.end());
            abi::Writer w;
            w.write(ev);
            mm.Dispatch(abi::Event::ModChannel, w);
        }
    }

    bool ModHost::FilterIncomingChat(const std::string& line) {
        auto& mm = deps.manager;
        if (!mm.WantsEvent(abi::Event::ChatReceived))
            return false;
        abi::EventChat e;
        e.type = abi::ChatType::Raw;
        e.message = line;
        e.raw = line;
        abi::Writer w;
        w.write(e);
        return mm.Dispatch(abi::Event::ChatReceived, w);
    }

    bool ModHost::InterceptOutgoing(GameSession*, const std::string& text) {
        auto& mm = deps.manager;
        if (text.empty() || !mm.HasPlugins())
            return false;
        if (text[0] == '/') {
            const size_t space = text.find(' ');
            const std::string name =
                text.substr(1, space == std::string::npos ? std::string::npos : space - 1);
            const std::string args = space == std::string::npos ? std::string() : text.substr(space + 1);
            for (const mods::PluginCommand& cmd : mm.Commands())
                if (cmd.name == name) {
                    abi::EventCommand e;
                    e.name = name;
                    e.args = args;
                    abi::Writer w;
                    w.write(e);
                    mm.DispatchTo(cmd.plugin, abi::Event::Command, w);
                    return true;
                }
        }
        if (!mm.WantsEvent(abi::Event::ChatSending) || mods::hud_logic::AsksPassword(text))
            return false;
        abi::EventText e;
        e.text = text;
        abi::Writer w;
        w.write(e);
        return mm.Dispatch(abi::Event::ChatSending, w);
    }

    void ModHost::MergePluginCommands(GameSession* live) {
        auto& mm = deps.manager;
        const uint32_t serverVersion = live ? live->ServerUi().CommandsVersion() : 0;
        const uint64_t pluginVersion = mm.CommandVersion();
        if (commandsPublished && commandSession == live && modCommandsVersion == serverVersion &&
            pluginCommandsVersion == pluginVersion)
            return;
        std::vector<ui::CommandInfo> list;
        if (live)
            list = live->ServerUi().Commands();
        commandSession = live;
        commandsPublished = true;
        modCommandsVersion = serverVersion;
        pluginCommandsVersion = pluginVersion;
        for (const mods::PluginCommand& cmd : mm.Commands()) {
            ui::CommandInfo info;
            info.name = cmd.name;
            info.description = cmd.description.empty() ? cmd.usage : cmd.description;
            info.local = true;
            info.overloads = hudArea->Forms(cmd, live);
            list.push_back(std::move(info));
        }
        deps.chat.SetCommands(std::move(list));
    }

    void ModHost::ApplyModHud(ui::HudState& s) {
        const auto now = Clock::now();
        if (s.actionBarAlpha <= 0.0f && now < modToastUntil) {
            const float remaining = std::chrono::duration<float>(modToastUntil - now).count();
            s.actionBar = modToastText;
            s.actionBarAlpha = std::clamp(remaining * 2.0f, 0.0f, 1.0f);
        }
        if (s.titleAlpha <= 0.0f && !modTitleText.empty()) {
            const int elapsed = static_cast<int>(
                std::chrono::duration_cast<std::chrono::milliseconds>(now - modTitleStart).count());
            const int total = modTitleFadeIn + modTitleStay + modTitleFadeOut;
            if (elapsed >= total) {
                modTitleText.clear();
                modSubtitleText.clear();
            } else {
                float alpha = 1.0f;
                if (elapsed < modTitleFadeIn)
                    alpha = static_cast<float>(elapsed) / static_cast<float>(std::max(1, modTitleFadeIn));
                else if (elapsed > modTitleFadeIn + modTitleStay)
                    alpha = static_cast<float>(total - elapsed) /
                            static_cast<float>(std::max(1, modTitleFadeOut));
                s.title = modTitleText;
                s.subtitle = modSubtitleText;
                s.titleAlpha = std::clamp(alpha, 0.0f, 1.0f);
            }
        }
        if (const auto hs = ActiveHotbarSelection()) {
            s.hotbarSelection = {true, hs->slotPos, hs->dx, hs->dy, hs->scale, hs->alpha};
        } else {
            s.hotbarSelection = {};
        }
        if (hudArea)
            hudArea->ApplyHud(s);
    }

    void ModHost::UpdateModLayer(ui::Hud& hud, bool forceScreen) {
        auto& mm = deps.manager;
        if (hudArea)
            hudArea->overlay = &hud.Overlay();
        const bool newLooks = hudArea && hudArea->PublishLooks();

        const bool onScreen = forceScreen || CurrentScreen() != abi::Screen::None;
        const bool want = (forceScreen || deps.options.showHud) && mm.HasPlugins() && !deps.replayHidesHud();
        if (!want) {
            if (modLayerShown) {
                hud.Overlay().ClearPluginLayer();
                modLayerShown = false;
                modLayerVersion = 0;
            }
            return;
        }
        std::string buttonKey;
        for (const ScreenButtonView& b : modScreenButtons)
            buttonKey += std::to_string(b.def.id.size()) + ":" + b.def.id + (b.hover ? "+" : "-") +
                         std::to_string(b.def.label.size()) + ":" + b.def.label + ":" +
                         std::to_string(b.def.x) + ":" + std::to_string(b.def.y) + ":" +
                         std::to_string(b.def.width) + ":" + std::to_string(b.def.height) + "|";
        const int w = static_cast<int>(hud.GuiWidth()), h = static_cast<int>(hud.GuiHeight());
        const uint64_t version = mm.LayerVersion();
        if (modLayerShown && !newLooks && version == modLayerVersion && w == modLayerW && h == modLayerH &&
            onScreen == modLayerOnScreen && buttonKey == modLayerButtons)
            return;
        modLayerVersion = version;
        modLayerW = w;
        modLayerH = h;
        modLayerOnScreen = onScreen;
        modLayerButtons = buttonKey;
        std::vector<mods::UiLayer> layers;
        for (mods::UiLayer& l : mm.Layers())
            if (l.name.starts_with("screen:") ? onScreen : !onScreen)
                layers.push_back(std::move(l));
        if (onScreen && !modScreenButtons.empty()) {
            mods::UiLayer buttons;
            buttons.plugin = "perlin";
            buttons.name = "screen:buttons";
            buttons.z = 1000;
            abi::Writer c;
            for (const ScreenButtonView& b : modScreenButtons) {
                const float x = static_cast<float>(b.def.x), y = static_cast<float>(b.def.y);
                const float bw = static_cast<float>(b.def.width), bh = static_cast<float>(b.def.height);
                c.put<uint8_t>(static_cast<uint8_t>(abi::Draw::Rect))
                    .put(x)
                    .put(y)
                    .put(bw)
                    .put(bh)
                    .put<uint32_t>(b.hover ? 0x505050E0u : 0x303030D0u);
                c.put<uint8_t>(static_cast<uint8_t>(abi::Draw::Border))
                    .put(x)
                    .put(y)
                    .put(bw)
                    .put(bh)
                    .put<uint32_t>(b.hover ? 0xFFFFFFFFu : 0x000000FFu)
                    .put(1.0f);
                c.put<uint8_t>(static_cast<uint8_t>(abi::Draw::Text))
                    .put(x + bw * 0.5f)
                    .put(y + (bh - 8.0f) * 0.5f)
                    .put<uint32_t>(b.hover ? 0xFFFFA0FFu : 0xE0E0E0FFu)
                    .put(1.0f)
                    .put<uint8_t>(1)
                    .put<uint8_t>(1)
                    .str(b.def.label);
            }
            buttons.commands.assign(c.Data(), c.Data() + c.Size());
            layers.push_back(std::move(buttons));
        }
        if (layers.empty()) {
            if (modLayerShown)
                hud.Overlay().ClearPluginLayer();
            modLayerShown = false;
            return;
        }
        std::string error;
        modLayerShown = hud.Overlay().SetPluginLayer(ui::BuildPluginLayer(layers, w, h), error);
        if (!modLayerShown)
            Log("mods", "{}", error);
    }

    void ModHost::TickMods(GameSession*) {
        auto& mm = deps.manager;
        if (!mm.WantsEvent(abi::Event::Tick))
            return;
        abi::EventTick t;
        t.dt = 0.05f;
        t.tick = deps.hudTicks();
        abi::Writer w;
        w.write(t);
        mm.Dispatch(abi::Event::Tick, w);
    }

    void ModHost::PumpMods(GameSession* live, Level* level, ui::Hud* hudPtr, float dt) {
        auto& mm = deps.manager;
        if (saveOptionsAt && Clock::now() >= *saveOptionsAt) {
            saveOptionsAt.reset();
            deps.options.Save();
        }
        mm.SetAutoReload(deps.options.hotReload);
        mm.SetTick(deps.hudTicks());
        if (modLive != live) {
            std::lock_guard lock(modRev2.mutex);
            modRev2.variables.clear();
            modRev2.watches.clear();
        }
        modLive = live;
        modLevel = level;
        SyncModLightingWorld(level, live ? live->World().DimensionId() : -1);
        modHud = hudPtr;
        mm.Update();
        mm.Pump();
        PumpModPackets(live);
        PumpModForms(live);
        PumpModCull(live);
        PumpModActors(live);
        PumpModHud(live);
        PumpModScreens(live);
        PumpModSystem(live);
        PumpModScene(live);
        PumpModMotion(live);
        PumpModPerformance(live);
        PumpModExtensions();
        if (live && Clock::now() >= nextLocalActorSweep) {
            nextLocalActorSweep = Clock::now() + std::chrono::seconds(1);
            std::set<std::string> running;
            for (const auto& info : mm.List())
                if (info.state == "running" || info.state == "loading")
                    running.insert(info.name);
            live->LocalActors().Sweep(running);
        }
        modDt = dt;
        deps.inputManager.SetPluginGrab(mm.GrabsMouse(), mm.GrabsKeyboard());
        PumpModInput(mm);
        if (hudPtr) {
            modGuiW = static_cast<int>(hudPtr->GuiWidth());
            modGuiH = static_cast<int>(hudPtr->GuiHeight());
        }
        const std::vector<std::string> arrived = mm.TakeArrived();
        if (!mm.HasPlugins()) {
            if (modWasConnected) {
                modWasConnected = false;
                modChannelSession = nullptr;
                modEntityOrder.reset();
                modEntityIds.clear();
                modContent.clear();
                modQueryEntities.clear();
            }
            remoteApiRevision = 0;
            return;
        }

        const bool connected = live && live->Connection().InGame();
        if (connected != modWasConnected || (connected && modChannelSession != live)) {
            modChannelSession = connected ? live : nullptr;
            remoteApiRevision = 0;
            modWasConnected = connected;
            abi::EventConnection e;
            e.server = deps.options.server;
            if (!connected && deps.session) {
                const auto info = deps.session->Connection().report.Disconnect();
                e.message = info.message;
                e.reason = static_cast<abi::DisconnectReason>(info.reason);
            }
            abi::Writer w;
            w.write(e);
            mm.Dispatch(connected ? abi::Event::Connected : abi::Event::Disconnected, w);
            modEntityOrder.reset();
            modEntityIds.clear();
            modQueryEntities.clear();
            modContent.clear();
            // Tells a Perlin server that this client has mods: it answers with its content list
            // and the type of each content entity it shows. Other servers ignore the message.
            if (connected && live)
                live->SendScriptMessage("perlin:perlin:hello", std::to_string(abi::kApiRevision));
        } else if (connected) {
            // A mod that starts or reloads in the middle of a world hears that the player is in one.
            abi::EventConnection e;
            e.server = deps.options.server;
            for (const std::string& name : arrived)
                mm.DispatchToCancellable(name, abi::Event::Connected,
                                         abi::host::Encode<abi::Event::Connected>(e), 250.0);
        }
        if (connected && live)
            PumpModChannel(live, mm);

        std::vector<std::pair<std::string, abi::EventHttp>> responses;
        {
            std::lock_guard lock(modMutex);
            responses.swap(modHttp);
        }
        for (auto& r : responses) {
            abi::Writer w;
            w.write(r.second);
            mm.DispatchTo(r.first, abi::Event::HttpResponse, w);
        }

        const std::vector<mods::PluginKey> keys = mm.Keys();
        if (!keys.empty()) {
            const bool free = deps.input.Captured() && !deps.input.TextMode() && !deps.screenFlags().pause &&
                              !deps.chat.IsOpen() && !deps.screenFlags().inventory &&
                              !deps.screenFlags().death;
            const bool inScreen = !deps.input.TextMode() && CurrentScreen() != abi::Screen::None;
            for (const mods::PluginKey& key : keys) {
                const Binding b = Binding::Parse(key.binding);
                const bool active = key.context == abi::KeyContext::Any        ? (free || inScreen)
                                    : key.context == abi::KeyContext::InScreen ? inScreen
                                                                               : free;
                const bool mods = (!key.ctrl || deps.input.IsKeyDown(Key::Control)) &&
                                  (!key.shift || deps.input.IsKeyDown(Key::Shift)) &&
                                  (!key.alt || deps.input.IsKeyDown(Key::Alt));
                bool down = false;
                if (active && mods && b.device == Binding::Device::Keyboard)
                    down = deps.input.IsKeyDown(b.code);
                else if (active && mods && b.device == Binding::Device::Mouse)
                    down = deps.input.IsMouseDown(b.code);
                else if (active && mods && b.device == Binding::Device::Gamepad)
                    down = deps.input.IsPadDown(b.code);
                bool& was = modKeyDown[key.plugin + "/" + key.id];
                if (down != was) {
                    was = down;
                    abi::EventKey e;
                    e.id = key.id;
                    e.down = down;
                    abi::Writer w;
                    w.write(e);
                    mm.DispatchTo(key.plugin, abi::Event::Key, w);
                }
            }
        }

        const abi::Screen screen = CurrentScreen();
        if (screen != modLastScreen) {
            abi::EventScreen e;
            e.from = static_cast<abi::Screen>(modLastScreen);
            e.to = static_cast<abi::Screen>(screen);
            modLastScreen = screen;
            abi::Writer w;
            w.write(e);
            mm.Dispatch(abi::Event::ScreenChanged, w);
        }

        if (deps.player.Equipped().selected != modLastSlot) {
            if (modLastSlot >= 0 && mm.WantsEvent(abi::Event::SlotChanged)) {
                abi::EventSlot e;
                e.slot = deps.player.Equipped().selected;
                e.item = mods::ToItem(deps.player.Equipped().held());
                abi::Writer w;
                w.write(e);
                mm.Dispatch(abi::Event::SlotChanged, w);
            }
            modLastSlot = deps.player.Equipped().selected;
        }

        if (live && connected) {
            const int dim = live->World().DimensionId();
            if (dim != modLastDim) {
                abi::EventDimension e;
                e.from = static_cast<abi::Dimension>(modLastDim);
                e.to = static_cast<abi::Dimension>(dim);
                modLastDim = dim;
                abi::Writer w;
                w.write(e);
                mm.Dispatch(abi::Event::DimensionChanged, w);
            }
            const uint32_t hurts = live->Player().HurtCount();
            if (hurts != modLastHurt) {
                modLastHurt = hurts;
                const auto source = live->Player().LatestHurtSource();
                abi::EventDamage e;
                e.known = source.known;
                e.dx = source.dx;
                e.dz = source.dz;
                e.health = live->Player().vitals.health;
                abi::Writer w;
                w.write(e);
                mm.Dispatch(abi::Event::Damage, w);
            }
            const bool dead = live->Player().DeathPending();
            if (dead != modWasDead) {
                modWasDead = dead;
                abi::Writer w;
                if (dead) {
                    abi::EventText e;
                    e.text = live->Player().DeathCause();
                    w.write(e);
                    mm.Dispatch(abi::Event::Death, w);
                } else {
                    mm.Dispatch(abi::Event::Respawned, w);
                }
            }
            const auto title = live->ServerUi().CurrentTitle();
            if (title.serial != modTitleSerial) {
                modTitleSerial = title.serial;
                if (mm.WantsEvent(abi::Event::Title)) {
                    abi::EventTitle e;
                    e.title = title.title;
                    e.subtitle = title.subtitle;
                    e.actionBar = title.actionBar;
                    abi::Writer w;
                    w.write(e);
                    mm.Dispatch(abi::Event::Title, w);
                }
            }
        }

        const bool adds = mm.WantsEvent(abi::Event::EntityAdded);
        const bool removals = mm.WantsEvent(abi::Event::EntityRemoved);
        if (adds || removals) {
            auto& tracker = live ? live->Entities() : deps.previewEntities;
            auto ids = tracker.SnapshotRuntimeIds();
            if (ids != modEntityOrder) {
                std::unordered_set<uint64_t> current;
                current.reserve(ids->size());
                current.insert(ids->begin(), ids->end());
                if (modEntityOrder) {
                    if (adds) {
                        // Capture before dispatch. A callback can mutate the actor registry.
                        std::vector<abi::EventEntity> added;
                        entity::Entity actor;
                        for (auto id : *ids)
                            if (!modEntityIds.contains(id) && tracker.Find(id, actor)) {
                                added.emplace_back().entity = mods::EntitySummary(actor);
                            }
                        for (const auto& ev : added) {
                            abi::Writer w;
                            w.write(ev);
                            mm.Dispatch(abi::Event::EntityAdded, w);
                        }
                    }
                    if (removals)
                        for (auto id : modEntityIds)
                            if (!current.contains(id)) {
                                abi::EventEntity ev;
                                ev.entity.runtimeId = id;
                                abi::Writer w;
                                w.write(ev);
                                mm.Dispatch(abi::Event::EntityRemoved, w);
                            }
                }
                modEntityIds = std::move(current);
                modEntityOrder = std::move(ids);
            }
        } else if (modEntityOrder) {
            modEntityOrder.reset();
            modEntityIds.clear();
        }

        if (!modSounds.empty()) {
            std::vector<abi::EventSound> list;
            list.swap(modSounds);
            for (const abi::EventSound& s : list) {
                abi::Writer w;
                w.write(s);
                mm.Dispatch(abi::Event::Sound, w);
            }
        }

        if (live) {
            auto list = live->Observers().capture.Drain(mm.WantsEvent(abi::Event::Packet));
            for (auto& packet : list) {
                abi::Writer w;
                w.write(abi::EventPacket{packet.id, packet.outgoing, std::move(packet.body)});
                mm.Dispatch(abi::Event::Packet, w);
            }
        }

        PumpModHooks(live);
        PumpModExtra(live);
        PumpModRev2();

        if (mm.WantsEvent(abi::Event::Frame) || mm.WantsEvent(abi::Event::AsyncTask)) {
            abi::EventFrame f;
            f.dt = dt;
            f.fps = static_cast<float>(deps.frameStats().fps);
            f.guiWidth = modGuiW;
            f.guiHeight = modGuiH;
            abi::Writer w;
            w.write(f);
            mm.Dispatch(abi::Event::Frame, w);
        }
    }
}

namespace perlin {
    void ModHost::PumpModInput(mods::ModManager& mm) {
        // The third Escape can be the one that closes the menu, so the plugin gets it first.
        const bool escaped = std::exchange(modGrabEscaped, deps.inputManager.TakeGrabFailsafe());
        if (escaped && (mm.GrabsMouse() || mm.GrabsKeyboard())) {
            mm.ReleaseGrabs();
            deps.inputManager.SetPluginGrab(false, false);
            deps.chat.AddMessage("\xC2\xA7"
                                 "eA plugin was holding the mouse and keyboard; Escape x3 gave them back.",
                                 deps.hudTicks());
        }
        const bool gm = mm.GrabsMouse(), gk = mm.GrabsKeyboard();
        if (deps.renderer) {
            int w = 0, h = 0;
            deps.renderer->FramebufferSize(w, h);
            if (const UiArea area = deps.renderer->CurrentUiArea(); area.w) {
                w = area.w;
                h = area.h;
            }
            modFbW = w;
            modFbH = h;
        }
        if (!modNativeReady && deps.renderer) {
            NativeHandleInfo n;
            if (deps.renderer->QueryNativeHandles(n)) {
                std::lock_guard lock(modNativeMutex);
                modNative = {n.api, n.adapter, n.window, n.display, n.device};
                modNativeReady = true;
            }
        }
        if (gm != modGrabMouseWas) {
            modGrabMouseWas = gm;
            if (gm) {
                deps.input.SetFreeCursor(true);
                if (deps.input.Captured())
                    deps.window.ReleaseCursor();
            } else if (!deps.replayPlaying()) {
                deps.input.SetFreeCursor(false);
            }
        }
        if (gk != modGrabKeyboardWas) {
            modGrabKeyboardWas = gk;
            if (gk)
                deps.input.SetTextMode(true);
            else
                ReturnKeyboard();
        }
        std::vector<InputManager::PluginInput> events = deps.inputManager.TakePluginInput();
        if (events.empty() || (!gm && !gk))
            return;
        const std::vector<std::string> targets = mm.GrabbingPlugins();
        if (targets.empty())
            return;
        for (const InputManager::PluginInput& e : events) {
            abi::Writer w;
            abi::Event type = abi::Event::MouseMove;
            switch (e.type) {
            case InputManager::PluginInput::Type::Move: {
                abi::EventMouseMove m;
                m.x = e.x;
                m.y = e.y;
                w.write(m);
                type = abi::Event::MouseMove;
                break;
            }
            case InputManager::PluginInput::Type::Button: {
                abi::EventMouseButton m;
                m.button = e.code;
                m.down = e.down;
                m.x = e.x;
                m.y = e.y;
                w.write(m);
                type = abi::Event::MouseButton;
                break;
            }
            case InputManager::PluginInput::Type::Wheel: {
                abi::EventMouseWheel m;
                m.dx = e.x;
                m.dy = e.y;
                w.write(m);
                type = abi::Event::MouseWheel;
                break;
            }
            case InputManager::PluginInput::Type::Key: {
                abi::EventKeyRaw m;
                m.key = e.code;
                m.down = e.down;
                m.repeat = e.repeat;
                m.ctrl = e.ctrl;
                m.shift = e.shift;
                m.alt = e.alt;
                w.write(m);
                type = abi::Event::KeyRaw;
                break;
            }
            case InputManager::PluginInput::Type::Text: {
                abi::EventText m;
                m.text = e.text;
                w.write(m);
                type = abi::Event::TextInput;
                break;
            }
            }
            for (const std::string& plugin : targets)
                mm.DispatchTo(plugin, type, w);
        }
    }
}
