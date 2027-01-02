#include "client/application/ClientApplication.hpp"
#include "client/platform/AppPlatform.hpp"
#include "client/platform/DeviceAccess.hpp"
#include "client/screen/screens/title/TitleSupport.hpp"
#include "client/systems/resources/TextureLoader.hpp"
#include "network/java/JavaTarget.hpp"
#include "util/SystemInfo.hpp"
#include "util/SystemLoad.hpp"
#include "util/Utf8.hpp"

#include <cmath>

namespace perlin {
    namespace {
        using abi::Status;
        using platform::DeviceResult;

        const auto kStarted = std::chrono::steady_clock::now(); // of the program
        constexpr size_t kMaxServers = 1000, kMaxServerText = 256;
        constexpr uint32_t kMaxRumbleMs = 10000;
        constexpr uint16_t kBedrockPort = 19132;

        constexpr int32_t kMaxCoverSize = 512;
        constexpr size_t kMaxNotificationTitle = 128, kMaxNotificationBody = 1024, kMaxSpeech = 2000;
        constexpr auto kNotificationPause = std::chrono::seconds(1);

        // The picture made smaller so that its longer side has `size` pixels, never larger.
        abi::PixelImage Fitted(const Texture& from, int size) {
            const int longer = std::max(from.width, from.height);
            if (longer <= 0 || from.pixels.size() < static_cast<size_t>(from.width) * from.height * 4)
                return {};
            const double scale = std::min(1.0, static_cast<double>(size) / longer);
            abi::PixelImage out;
            out.width = std::max(1, static_cast<int>(std::lround(from.width * scale)));
            out.height = std::max(1, static_cast<int>(std::lround(from.height * scale)));
            out.rgba.resize(static_cast<size_t>(out.width) * out.height * 4);
            for (int y = 0; y < out.height; ++y)
                for (int x = 0; x < out.width; ++x) {
                    const int x0 = static_cast<int>(int64_t{x} * from.width / out.width),
                              y0 = static_cast<int>(int64_t{y} * from.height / out.height);
                    const int x1 =
                                  std::max(x0 + 1, static_cast<int>(int64_t{x + 1} * from.width / out.width)),
                              y1 = std::max(y0 + 1,
                                            static_cast<int>(int64_t{y + 1} * from.height / out.height));
                    uint64_t sum[4]{};
                    for (int sy = y0; sy < y1; ++sy)
                        for (int sx = x0; sx < x1; ++sx)
                            for (int c = 0; c < 4; ++c)
                                sum[c] += from.pixels[(static_cast<size_t>(sy) * from.width + sx) * 4 + c];
                    const uint64_t count = static_cast<uint64_t>(x1 - x0) * (y1 - y0);
                    for (int c = 0; c < 4; ++c)
                        out.rgba[(static_cast<size_t>(y) * out.width + x) * 4 + c] =
                            static_cast<uint8_t>(sum[c] / count);
                }
            return out;
        }

        Status ResultOf(DeviceResult result) {
            switch (result) {
            case DeviceResult::Done:
                return Status::Ok;
            case DeviceResult::NoSuchDevice:
                return Status::NotFound;
            case DeviceResult::Unsupported:
                break;
            }
            return Status::Unavailable;
        }

        // The list has no ids of its own: the address, numbered where it comes again.
        std::vector<std::string> ServerIds(const std::vector<ui::ServerEntry>& servers) {
            std::vector<std::string> ids;
            std::map<std::string, int> seen;
            for (const auto& server : servers) {
                const int count = ++seen[server.address];
                ids.push_back(count == 1 ? server.address : server.address + "#" + std::to_string(count));
            }
            return ids;
        }

        // Services of the desktop take nothing but text.
        bool SpokenText(const std::string& text) {
            return !text.contains('\0') && IsValidUtf8(text);
        }

        bool PlainText(const std::string& text) {
            return text.size() <= kMaxServerText && IsValidUtf8(text) &&
                   std::ranges::none_of(text, [](unsigned char c) {
                       return c < 0x20 || c == 0x7f;
                   });
        }

        abi::SystemInfo SystemState(RenderContext* renderer, platform::DeviceAccess* devices,
                                    const std::string& language) {
            static sysinfo::CpuMeter meter;
            const auto load = meter.Read();
            const auto gpu = sysinfo::GpuState();
            abi::SystemInfo out;
            out.os = sysinfo::OsName();
            out.cpu = sysinfo::CpuName();
            out.cpuThreads = sysinfo::CpuThreads();
            out.cpuLoad = load.system;
            out.processCpuLoad = load.process;
            out.processMemory = sysinfo::ProcessMemory();
            out.usedMemory = sysinfo::UsedMemory();
            out.totalMemory = sysinfo::TotalMemory();
            uint64_t shared = 0;
            if (renderer) {
                out.gpu = renderer->GpuDescription();
                renderer->GpuMemoryUsage(out.gpuMemoryUsed, shared);
            }
            out.gpuMemory = gpu.memory;
            out.gpuLoad = gpu.load;
            out.uptimeSeconds = sysinfo::UptimeSeconds();
            out.sessionSeconds = static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - kStarted)
                    .count());
            out.utcOffsetMinutes = sysinfo::UtcOffsetMinutes();
            if (devices) {
                const auto power = devices->Power();
                out.battery = power.percent;
                out.charging = power.charging;
            }
            out.locale = language;
            return out;
        }
    }

    abi::Status ClientApplication::pluginSystemOp(abi::Op op, abi::Reader& r, abi::Writer& w) {
        using abi::Op;
        auto* devices = platform ? platform->Devices() : nullptr;
        const auto services = [this]() -> platform::DesktopServices& {
            if (!desktop)
                desktop = std::make_unique<platform::DesktopServices>();
            return *desktop;
        };
        switch (op) {
        case Op::GamepadList: {
            if (!r.Ok() || r.Remaining())
                return Status::BadArguments;
            abi::GamepadListResponse out;
            if (devices)
                for (const auto& pad : devices->Pads())
                    out.pads.push_back({pad.index, pad.name, true, pad.buttons, pad.axes[0], pad.axes[1],
                                        pad.axes[2], pad.axes[3], pad.axes[4], pad.axes[5], pad.gyro,
                                        pad.accelerometer, pad.battery});
            w.write(out);
            return Status::Ok;
        }
        case Op::GamepadRumble: {
            const auto q = r.read<abi::GamepadRumbleRequest>();
            if (!r.Ok() || r.Remaining() || !std::isfinite(q.low) || !std::isfinite(q.high) || q.low < 0 ||
                q.high < 0 || q.low > 1 || q.high > 1 || q.durationMs > kMaxRumbleMs)
                return Status::BadArguments;
            // The player turned vibration off.
            if (!devices || (!options.padVibration && (q.low > 0 || q.high > 0)))
                return Status::Unavailable;
            return ResultOf(devices->Rumble(q.index, q.low, q.high, q.durationMs));
        }
        case Op::GamepadLight: {
            const auto q = r.read<abi::GamepadLightRequest>();
            if (!r.Ok() || r.Remaining())
                return Status::BadArguments;
            if (!devices)
                return Status::Unavailable;
            return ResultOf(devices->Light(q.index, q.color & 0xffffff));
        }
        case Op::MotionSensorGet: {
            if (!r.Ok() || r.Remaining())
                return Status::BadArguments;
            const auto motion = devices ? devices->Motion() : platform::MotionReport{};
            w.write(abi::MotionSensorGetResponse{motion.available, motion.gyro[0], motion.gyro[1],
                                                 motion.gyro[2], motion.accel[0], motion.accel[1],
                                                 motion.accel[2]});
            return Status::Ok;
        }
        case Op::TouchPointsGet: {
            if (!r.Ok() || r.Remaining())
                return Status::BadArguments;
            abi::TouchPointsGetResponse out;
            if (devices)
                for (const auto& finger : devices->Fingers())
                    out.points.push_back({finger.id, finger.x, finger.y, finger.pressure});
            w.write(out);
            return Status::Ok;
        }
        case Op::KeyboardShow: {
            const auto q = r.read<abi::KeyboardShowRequest>();
            if (!r.Ok() || r.Remaining())
                return Status::BadArguments;
            if (!devices)
                return Status::Unavailable;
            devices->SetTextArea(q.show ? std::optional(platform::TextArea{q.x, q.y, q.width, q.height})
                                        : std::nullopt);
            return Status::Ok;
        }
        case Op::KeyboardStateGet: {
            if (!r.Ok() || r.Remaining())
                return Status::BadArguments;
            const auto text = devices ? devices->Text() : platform::TextReport{};
            // SDL does not tell how much of the screen the keyboard takes.
            w.write(abi::KeyboardStateGetResponse{text.supported, text.visible, 0.0f, text.composing});
            return Status::Ok;
        }
        case Op::CursorSet: {
            const auto q = r.read<abi::CursorSetRequest>();
            if (!r.Ok() || r.Remaining())
                return Status::BadArguments;
            return devices ? ResultOf(devices->SetPointer(q.shape, q.visible)) : Status::Unavailable;
        }
        case Op::PointerMove: {
            const auto q = r.read<abi::PointerMoveRequest>();
            int width = 0, height = 0;
            if (renderer)
                renderer->FramebufferSize(width, height);
            const UiArea area = renderer ? renderer->CurrentUiArea() : UiArea{};
            if (area.w) {
                width = area.w;
                height = area.h;
            }
            if (!r.Ok() || r.Remaining() || !std::isfinite(q.x) || !std::isfinite(q.y) || q.x < 0 ||
                q.y < 0 || q.x >= static_cast<float>(width) || q.y >= static_cast<float>(height))
                return Status::BadArguments;
            if (!input.TextMode())
                return Status::Unavailable;
            input.MoveMouseInArea(q.x, q.y);
            if (devices)
                devices->MovePointer(q.x + static_cast<float>(area.x), q.y + static_cast<float>(area.y));
            return Status::Ok;
        }
        case Op::ServerListGet: {
            if (!r.Ok() || r.Remaining())
                return Status::BadArguments;
            std::vector<ui::ServerEntry> servers;
            screen::title::LoadServers(servers, {});
            const auto ids = ServerIds(servers);
            abi::ServerListGetResponse out;
            for (size_t i = 0; i < servers.size(); ++i) {
                std::string host;
                uint16_t port = 0;
                if (!java::ParseTarget(servers[i].address, host, port))
                    host = java::Address(servers[i].address);
                else if (!java::IsTarget(servers[i].address) && !HasExplicitPort(servers[i].address))
                    port = kBedrockPort;
                out.servers.push_back(
                    {ids[i], servers[i].name, host, port, java::IsTarget(servers[i].address)});
            }
            w.write(out);
            return Status::Ok;
        }
        case Op::ServerListSet: {
            const auto q = r.read<abi::ServerListSetRequest>();
            if (!r.Ok() || r.Remaining() || (q.remove && q.entry.id.empty()))
                return Status::BadArguments;
            std::vector<ui::ServerEntry> servers;
            screen::title::LoadServers(servers, {});
            const auto ids = ServerIds(servers);
            const auto place = std::ranges::find(ids, q.entry.id) - ids.begin();
            const bool known = !q.entry.id.empty() && static_cast<size_t>(place) < servers.size();
            if (!q.entry.id.empty() && !known)
                return Status::NotFound;
            size_t changed = known ? static_cast<size_t>(place) : servers.size();
            if (q.remove) {
                servers.erase(servers.begin() + place);
            } else {
                const auto& entry = q.entry;
                if (entry.address.empty() || !PlainText(entry.address) || !PlainText(entry.name) ||
                    entry.address.contains("://") || entry.port < 0 || entry.port > 65535)
                    return Status::BadArguments;
                std::string address = entry.address;
                if (entry.port) {
                    const bool bare6 = std::ranges::count(address, ':') > 1 && !address.starts_with('[');
                    address = (bare6 ? "[" + address + "]" : address) + ":" + std::to_string(entry.port);
                }
                // An edited entry keeps the version it had.
                const bool same = known && java::IsTarget(servers[changed].address) == entry.java;
                address = same ? java::Target(address, java::ProtocolForTarget(servers[changed].address))
                               : java::Target(address, entry.java);
                std::string host;
                uint16_t port = 0;
                if (!java::ParseTarget(address, host, port))
                    return Status::BadArguments;
                if (!known) {
                    if (servers.size() >= kMaxServers)
                        return Status::Failed;
                    servers.emplace_back();
                }
                auto& server = servers[changed];
                server.name = entry.name.empty() ? "Minecraft Server" : entry.name;
                server.address = address;
                if (entry.java)
                    server.betaMechanics = false;
            }
            screen::title::SaveServers(servers);
            // The list of the title screen, when it is there, shows the same.
            title.servers = servers;
            title.selected = -1;
            titleScreen.signature.clear();
            w.write(abi::ServerListSetResponse{q.remove ? q.entry.id : ServerIds(servers)[changed]});
            return Status::Ok;
        }
        case Op::SystemInfoGet:
            if (!r.Ok() || r.Remaining())
                return Status::BadArguments;
            w.write(SystemState(renderer.get(), devices, options.language));
            return Status::Ok;
        case Op::MediaStateGet: {
            if (!r.Ok() || r.Remaining())
                return Status::BadArguments;
            const auto media = services().Media();
            w.write(abi::MediaState{media.available, media.player, media.title, media.artist, media.album,
                                    media.playing, media.positionMs, media.durationMs, media.hasCover});
            return Status::Ok;
        }
        case Op::MediaCoverGet: {
            const auto q = r.read<abi::MediaCoverGetRequest>();
            if (!r.Ok() || r.Remaining() || q.size < 1 || q.size > kMaxCoverSize)
                return Status::BadArguments;
            const auto file = services().Cover();
            abi::PixelImage out;
            Texture picture;
            if (!file.empty() && LoadTextureMemory(file.data(), file.size(), picture))
                out = Fitted(picture, q.size);
            w.write(out);
            return Status::Ok;
        }
        case Op::MediaControl: {
            const auto q = r.read<abi::MediaControlRequest>();
            constexpr uint64_t longest = 7ull * 24 * 3600 * 1000;
            if (!r.Ok() || r.Remaining() || q.action > abi::MediaAction::Seek || q.positionMs > longest)
                return Status::BadArguments;
            return services().Control(static_cast<platform::MediaCommand>(q.action), q.positionMs)
                       ? Status::Ok
                       : Status::Unavailable;
        }
        case Op::NotificationShow: {
            const auto q = r.read<abi::NotificationShowRequest>();
            if (!r.Ok() || r.Remaining() || q.title.empty() || q.title.size() > kMaxNotificationTitle ||
                q.body.size() > kMaxNotificationBody || !SpokenText(q.title) || !SpokenText(q.body))
                return Status::BadArguments;
            static Clock::time_point next;
            const auto now = Clock::now();
            // The player looks at the game, or was just told something.
            if (!platform || platform->WindowFocused() || now < next)
                return Status::Unavailable;
            if (!services().Notify(q.title, q.body))
                return Status::Unavailable;
            next = now + kNotificationPause;
            return Status::Ok;
        }
        case Op::NarratorSay: {
            const auto q = r.read<abi::NarratorSayRequest>();
            if (!r.Ok() || r.Remaining() || (q.text.empty() && !q.interrupt) || q.text.size() > kMaxSpeech ||
                !SpokenText(q.text))
                return Status::BadArguments;
            return services().Say(q.text, q.interrupt) ? Status::Ok : Status::Unavailable;
        }
        default:
            return Status::UnknownOp;
        }
    }
}
