#include "network/java/1.12.2/Java1122Registry.hpp"
#include "client/systems/multiplayer/GameSession.hpp"
#include "network/Http.hpp"
#include "network/java/JavaChat.hpp"
#include "network/java/1.8.9/JavaCreative189.hpp"
#include "network/java/JavaWindows.hpp"
#include "util/JsonValue.hpp"
#include "util/Log.hpp"
#include "util/Paths.hpp"

#include <algorithm>
#include <memory>
#include <map>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <thread>

namespace perlin {
    namespace fs = std::filesystem;
    namespace {
        constexpr uint32_t kJavaFormBase = 0xE0000000u;
        std::string LowerAscii(std::string s) {
            for (char& c : s)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return s;
        }
        // Java's UUID.compareTo: most then least significant bits, compared as signed longs.
        std::pair<int64_t, int64_t> UuidBits(std::string_view text) {
            std::string hex;
            for (char c : text)
                if (std::isxdigit(static_cast<unsigned char>(c)))
                    hex += c;
            if (hex.size() != 32)
                return {0, 0};
            return {static_cast<int64_t>(std::stoull(hex.substr(0, 16), nullptr, 16)),
                    static_cast<int64_t>(std::stoull(hex.substr(16), nullptr, 16))};
        }
        // Java's String.hashCode and HashMap bucket order, for Scoreboard.getTeams().
        int32_t JavaHash(std::string_view s) {
            int32_t h = 0;
            for (char16_t c : java::Utf16(s))
                h = static_cast<int32_t>(31u * static_cast<uint32_t>(h) + c);
            return h;
        }
        std::vector<std::string> HashMapOrder(std::vector<std::string> keys) {
            size_t cap = 16;
            while (static_cast<double>(keys.size()) > cap * 0.75)
                cap *= 2;
            std::stable_sort(keys.begin(), keys.end(), [&](const std::string& a, const std::string& b) {
                const auto bucket = [&](const std::string& k) {
                    const uint32_t h = static_cast<uint32_t>(JavaHash(k));
                    return (h ^ (h >> 16)) & (cap - 1);
                };
                return bucket(a) < bucket(b);
            });
            return keys;
        }
        std::string ModesFile() {
            return (fs::path(paths::DataDir()) / "java-server-resource-packs.json").string();
        }
        std::string PackDir() {
            return (fs::path(paths::DataDir()) / "server-resource-packs").string();
        }
        json::Value LoadModes() {
            std::ifstream in(ModesFile());
            std::string text((std::istreambuf_iterator<char>(in)), {}), error;
            json::Value v;
            if (text.empty() || !json::Value::Parse(text, v, error) || !v.IsObject())
                v = json::Value::MakeObject();
            return v;
        }
        std::string FormButtons(const std::string& title, const std::string& content,
                                const std::vector<std::string>& buttons) {
            json::Value f = json::Value::MakeObject();
            f.Set("type", json::Value("form"));
            f.Set("title", json::Value(title));
            f.Set("content", json::Value(content));
            json::Value list = json::Value::MakeArray();
            for (const auto& b : buttons) {
                json::Value e = json::Value::MakeObject();
                e.Set("text", json::Value(b));
                list.Push(std::move(e));
            }
            f.Set("buttons", std::move(list));
            return f.Dump();
        }

    }

    void java::Screens::RunChatCommand(std::string_view command) {
        java::Writer packet;
        packet.String(java::Utf8(java::Utf16(std::string(command)).substr(0, 100)));
        game.javaPackets.Send(0x01, packet);
    }

    uint32_t java::Screens::PushFormLocked(LocalForm form, const std::string& json) {
        auto& uiState = game.serverUi;

        const uint32_t id = kJavaFormBase + (formSerial++ & 0x0FFFFFFFu);
        forms[id] = std::move(form);
        uiState.pendingForms.push_back({id, json});
        while (uiState.pendingForms.size() > 16) {
            forms.erase(uiState.pendingForms.front().id);
            uiState.pendingForms.pop_front();
        }
        return id;
    }

    void java::Screens::ShowCommandBlock(java::CommandBlockEdit edit) {
        json::Value form = json::Value::MakeObject();
        form.Set("type", json::Value("custom_form"));
        form.Set("title", json::Value("Set Console Command for Block"));
        json::Value content = json::Value::MakeArray();
        json::Value cmd = json::Value::MakeObject();
        cmd.Set("type", json::Value("input"));
        cmd.Set("text", json::Value("Console Command"));
        cmd.Set("placeholder", json::Value(""));
        cmd.Set("default", json::Value(edit.command));
        content.Push(std::move(cmd));
        json::Value out = json::Value::MakeObject();
        out.Set("type", json::Value("label"));
        out.Set("text",
                json::Value("Previous Output: " + (edit.trackOutput ? edit.lastOutput : std::string("-"))));
        content.Push(std::move(out));
        json::Value track = json::Value::MakeObject();
        track.Set("type", json::Value("toggle"));
        track.Set("text", json::Value("Track Output"));
        track.Set("default", json::Value(edit.trackOutput));
        content.Push(std::move(track));
        form.Set("content", std::move(content));
        LocalForm f;
        f.kind = LocalForm::Kind::Command;
        f.command = std::move(edit);
        std::lock_guard lk(game.serverUi.mutex);
        PushFormLocked(std::move(f), form.Dump());
    }

    // CommandBlockLogic.tryOpenEditCommandBlock for a block (GuiCommandBlock).
    void java::Screens::OpenCommandBlock(int x, int y, int z) {
        if (!game.playerState.instabuild)
            return;
        java::CommandBlockEdit e;
        e.x = x;
        e.y = y;
        e.z = z;
        BlockEntity be;
        if (game.blockEntities.Get(x, y, z, be)) {
            json::Value nbt;
            std::string error;
            if (json::Value::Parse(be.nbt, nbt, error)) {
                if (const auto* v = nbt.Find("Command"); v && v->IsString())
                    e.command = v->string;
                if (const auto* v = nbt.Find("LastOutput"); v && v->IsString())
                    e.lastOutput = java::ChatText(v->string);
                if (const auto* v = nbt.Find("TrackOutput"); v && v->IsNumber())
                    e.trackOutput = v->number != 0;
            }
        }
        ShowCommandBlock(std::move(e));
    }

    void java::Screens::OpenCommandMinecart(uint64_t eid) {
        if (!game.playerState.instabuild)
            return;
        java::CommandBlockEdit e;
        e.minecart = true;
        e.entity = static_cast<int>(eid);
        {
            std::lock_guard lock(game.worldExtraMutex);
            if (auto it = game.javaPlay.commandMinecarts.find(eid);
                it != game.javaPlay.commandMinecarts.end()) {
                e.command = it->second.first;
                e.lastOutput = java::ChatText(it->second.second);
            }
        }
        ShowCommandBlock(std::move(e));
    }

    // GuiSpectator / SpectatorMenu: a hotbar key opens the root menu of TeleportToPlayer and
    // TeleportToTeam; choosing a player sends C18 with the player's profile id.
    void java::Screens::OpenSpectatorMenu() {
        if (game.GameType() != 6)
            return;
        LocalForm f;
        f.kind = LocalForm::Kind::SpectatorRoot;
        std::lock_guard lk(game.serverUi.mutex);
        PushFormLocked(std::move(f),
                       FormButtons("Spectator", "", {"Teleport to Player", "Teleport to Team Member"}));
    }

    void java::Screens::SpectatorPlayers(const std::vector<std::string>& names) {
        auto players = game.serverUi.PlayerList();
        std::erase_if(players, [&](const perlin::session::TabPlayer& p) {
            return p.javaGameMode == 3 || (!names.empty() && std::ranges::find(names, p.name) == names.end());
        });
        std::ranges::sort(players,
                          [](const perlin::session::TabPlayer& a, const perlin::session::TabPlayer& b) {
                              return UuidBits(a.uuid) < UuidBits(b.uuid);
                          });
        LocalForm f;
        f.kind = LocalForm::Kind::SpectatorPlayers;
        std::vector<std::string> buttons;
        for (const auto& p : players) {
            buttons.push_back(p.name);
            f.actions.push_back(p.uuid);
        }
        std::lock_guard lk(game.serverUi.mutex);
        PushFormLocked(std::move(f), FormButtons("Teleport to Player", "", buttons));
    }

    void java::Screens::SpectatorTeams() {
        std::vector<std::string> ids;
        std::map<std::string, std::vector<std::string>> members;
        {
            std::lock_guard lk(game.serverUi.mutex);
            for (const auto& [name, team] : game.javaPlay.teams.membership)
                members[team].push_back(name);
            for (const auto& [id, team] : game.javaPlay.teams.teams)
                ids.push_back(id);
        }
        const auto online = game.serverUi.PlayerList();
        LocalForm f;
        f.kind = LocalForm::Kind::SpectatorTeams;
        std::vector<std::string> buttons;
        for (const auto& id : HashMapOrder(ids)) {
            auto& list = members[id];
            std::erase_if(list, [&](const std::string& n) {
                return std::ranges::none_of(online, [&](const perlin::session::TabPlayer& p) {
                    return p.name == n;
                });
            });
            if (list.empty())
                continue; // TeamSelectionObject without players is disabled
            buttons.push_back(id);
            std::string joined;
            for (const auto& n : list)
                joined += n + "\n";
            f.actions.push_back(joined);
        }
        std::lock_guard lk(game.serverUi.mutex);
        PushFormLocked(std::move(f), FormButtons("Teleport to Team Member", "", buttons));
    }

    void java::Screens::OfferResourcePack(const std::string& url, const std::string& hash, bool required,
                                          const std::string& prompt) {
        using java::v763::PackStatus;
        if (game.javaPlay.modern) {
            CancelPack();
            java::v763::PackUrl target;
            if (!java::v763::ParsePackUrl(url, target)) {
                SendPackStatus(hash, PackStatus::Failed);
                return;
            }
        } else if (url.starts_with("level://")) {
            const fs::path file = fs::path(paths::DataDir()) / "saves" / url.substr(8);
            std::error_code ec;
            if (fs::is_regular_file(file, ec)) {
                SendPackStatus(hash, PackStatus::Accepted);
                std::lock_guard lock(packMutex);
                packJob = std::make_shared<PackJob>();
                packJob->hash = hash;
                packJob->path = file.string();
                packJob->done = true;
            } else
                SendPackStatus(hash, PackStatus::Failed);
            return;
        }
        const std::string key = LowerAscii(game.connectionState.serverAddress);
        const json::Value modes = LoadModes();
        const auto* mode = modes.Find(key);
        const std::string m = mode && mode->IsString() ? mode->string : "prompt";
        if (m == "enabled") {
            SendPackStatus(hash, PackStatus::Accepted);
            DownloadPack(url, hash);
            return;
        }
        if (m == "disabled" && !required) {
            SendPackStatus(hash, PackStatus::Declined);
            return;
        }
        LocalForm f;
        f.kind = LocalForm::Kind::PackPrompt;
        f.actions = {url, hash};
        f.packSerial = packSerial.load();
        f.required = required;
        json::Value form = json::Value::MakeObject();
        form.Set("type", json::Value("modal"));
        form.Set("title", json::Value("Server Resource Pack"));
        std::string message = required
                                  ? "This server requires a resource pack. Declining will disconnect you."
                                  : "This server offers a resource pack. Download and apply it?";
        if (!prompt.empty())
            message += "\n\n" + java::ChatText(prompt);

        form.Set("content", json::Value(message));
        form.Set("button1", json::Value("Yes"));
        form.Set("button2", json::Value(required ? "Disconnect" : "No"));
        std::lock_guard lk(game.serverUi.mutex);
        PushFormLocked(std::move(f), form.Dump());
    }

    // ResourcePackRepository.downloadResourcePack and HttpUtil.downloadResourcePack.
    void java::Screens::DownloadPack(const std::string& url, const std::string& hash) {
        auto job = std::make_shared<PackJob>();
        job->hash = hash;
        if (game.javaPlay.modern) {
            job->path = (fs::path(PackDir()) / "763" / java::v763::PackDigest(url)).string();
            {
                std::lock_guard lock(packMutex);
                packJob = job;
            }

            std::string uuid = game.javaPlay.Transport() ? game.javaPlay.Transport()->UUID() : std::string();
            std::erase(uuid, '-');
            std::thread(Download1201Pack, job, url, game.playerName, std::move(uuid)).detach();
            return;
        }

        bool hex = hash.size() == 40 && std::ranges::all_of(hash, [](char c) {
                       return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
                   });
        job->path = (fs::path(PackDir()) / (hex ? hash : std::string("legacy"))).string();
        std::map<std::string, std::string> headers = {
            {"X-Minecraft-Username", game.playerName},
            {"X-Minecraft-UUID",
             [&] {
                 std::string u =
                     game.javaPlay.Transport() ? game.javaPlay.Transport()->UUID() : std::string();
                 std::erase(u, '-');
                 return u;
             }()},
            {"X-Minecraft-Version", "1.8.9"},
            {"User-Agent", "Java/1.8.0_51"},
        };
        {
            std::lock_guard lock(packMutex);
            if (packJob)
                packJob->cancel = true;
            packJob = job;
        }
        std::thread([job, url, headers, hex] {
            std::error_code ec;
            fs::create_directories(fs::path(job->path).parent_path(), ec);
            const auto readFile = [](const std::string& p, std::string& out) {
                std::ifstream in(p, std::ios::binary);
                if (!in)
                    return false;
                out.assign((std::istreambuf_iterator<char>(in)), {});
                return true;
            };
            std::string existing;
            const bool have = readFile(job->path, existing);
            if (have && job->hash.size() == 40) {
                const std::string sum = java::Sha1Hex(std::span<const uint8_t>(
                    reinterpret_cast<const uint8_t*>(existing.data()), existing.size()));
                if (sum == job->hash) {
                    job->done = true;
                    return;
                }
                Log("java", "File {} had wrong hash (expected {}, found {}). Deleting it.", job->path,
                    job->hash, sum);
                fs::remove(job->path, ec);
            }
            (void)hex;
            // HttpURLConnection follows same-protocol redirects.
            std::string at = url;
            http::Response r;
            for (int hop = 0; hop < 6 && !job->cancel; ++hop) {
                const bool tls = at.starts_with("https://");
                if (!tls && !at.starts_with("http://"))
                    break;
                size_t start = at.find("://") + 3;
                const size_t slash = at.find('/', start);
                std::string host =
                    at.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
                const std::string path = slash == std::string::npos ? "/" : at.substr(slash);
                uint16_t port = tls ? 443 : 80;
                if (const size_t colon = host.rfind(':');
                    colon != std::string::npos && host.find(']') == std::string::npos) {
                    port = static_cast<uint16_t>(std::atoi(host.c_str() + colon + 1));
                    host.resize(colon);
                }
                r = http::Request(host, port, tls, "GET", path, {}, {}, headers, 60);
                if (r.status >= 300 && r.status < 400) {
                    std::string next;
                    for (const auto& [k, v] : r.headers)
                        if (LowerAscii(k) == "location")
                            next = v;
                    if (next.empty() || next.starts_with("https://") != tls)
                        break;
                    at = next;
                    continue;
                }
                break;
            }
            constexpr size_t kMax = 52428800;
            if (!job->cancel && r.status >= 200 && r.status < 300 && r.body.size() <= kMax) {
                std::string current;
                if (!(readFile(job->path, current) && current.size() == r.body.size())) {
                    std::ofstream out(job->path, std::ios::binary | std::ios::trunc);
                    out.write(r.body.data(), static_cast<std::streamsize>(r.body.size()));
                }
            } else {
                Log("java", "resource pack download failed ({} {})", r.status, r.error);
            }
            // deleteOldServerResourcesPacks: keep the ten newest files.
            std::vector<fs::directory_entry> files;
            for (const auto& e : fs::directory_iterator(fs::path(job->path).parent_path(), ec))
                if (e.is_regular_file(ec))
                    files.push_back(e);
            std::ranges::sort(files, [&](const auto& a, const auto& b) {
                return a.last_write_time(ec) > b.last_write_time(ec);
            });
            for (size_t i = 10; i < files.size(); ++i)
                fs::remove(files[i].path(), ec);
            // HttpUtil swallows failures, so the pack is applied (and reported loaded) anyway.
            job->done = true;
        }).detach();
    }

    bool java::Screens::TakeDownloadedPack(std::string& path) {
        {
            std::lock_guard lock(packMutex);
            if (!packJob || !packJob->done || packJob->taken || packJob->cancel)
                return false;

            packJob->taken = true;
            if (packJob->valid) {
                path = packJob->path;
                return true;
            }
        }

        PackApplied(false);
        return false;
    }

    // The resource reload finished: C19 SUCCESSFULLY_LOADED.
    void java::Screens::PackApplied(bool loaded) {
        std::string hash;
        {
            std::lock_guard lock(packMutex);
            if (!packJob || !packJob->taken || packJob->cancel)
                return;

            hash = packJob->hash;
            packJob.reset();
        }

        using java::v763::PackStatus;
        SendPackStatus(hash, loaded || !game.javaPlay.modern ? PackStatus::Loaded : PackStatus::Failed);
    }

    bool java::Screens::HandleLocalForm(uint32_t id, const std::string* data) {
        auto& packets = game.javaPackets;

        LocalForm f;
        {
            std::lock_guard lk(game.serverUi.mutex);
            auto it = forms.find(id);
            if (it == forms.end())
                return false;
            f = std::move(it->second);
            forms.erase(it);
        }
        json::Value answer;
        std::string error;
        const bool answered = data && json::Value::Parse(*data, answer, error) && !answer.IsNull();
        switch (f.kind) {
        case LocalForm::Kind::Command: {
            if (!answered || !answer.IsArray() || answer.array.size() < 3)
                return true; // Cancel
            const std::string command =
                answer.array[0].IsString() ? answer.array[0].string : f.command.command;
            const bool track = answer.array[2].IsBool() ? answer.array[2].boolean : f.command.trackOutput;
            java::Writer p;
            p.String("MC|AdvCdm");
            p.Raw(java::CommandBlockPayload(f.command, command, track));
            packets.Send(0x17, p);
            return true;
        }
        case LocalForm::Kind::SpectatorRoot:
            if (!answered || !answer.IsNumber())
                return true;
            if (answer.number == 0)
                SpectatorPlayers({});
            else
                SpectatorTeams();
            return true;
        case LocalForm::Kind::SpectatorTeams: {
            if (!answered || !answer.IsNumber())
                return true;
            const size_t pick = static_cast<size_t>(answer.number);
            if (pick >= f.actions.size())
                return true;
            std::vector<std::string> names;
            std::string_view all = f.actions[pick];
            for (size_t at = 0; at < all.size();) {
                const size_t nl = all.find('\n', at);
                names.emplace_back(all.substr(at, nl - at));
                at = nl + 1;
            }
            SpectatorPlayers(names);
            return true;
        }
        case LocalForm::Kind::SpectatorPlayers: {
            if (!answered || !answer.IsNumber())
                return true;
            const size_t pick = static_cast<size_t>(answer.number);
            if (pick >= f.actions.size() || game.GameType() != 6)
                return true;
            const auto [most, least] = UuidBits(f.actions[pick]);
            java::Writer p;
            p.U64(static_cast<uint64_t>(most));
            p.U64(static_cast<uint64_t>(least));
            packets.Send(0x18, p);
            return true;
        }
        case LocalForm::Kind::PackPrompt: {
            if (f.actions.size() < 2 || f.packSerial != packSerial.load())
                return true;
            if (!game.javaPlay.modern && (!answered || !answer.IsBool()))
                return true;

            const bool accepted = answered && answer.IsBool() && answer.boolean;
            const auto& url = f.actions[0];
            const auto& hash = f.actions[1];
            if (accepted || !f.required) {
                json::Value modes = LoadModes();
                modes.Set(LowerAscii(game.connectionState.serverAddress),
                          json::Value(accepted ? "enabled" : "disabled"));
                std::ofstream(ModesFile()) << modes.Dump(2);
            }

            using java::v763::PackStatus;
            SendPackStatus(hash, accepted ? PackStatus::Accepted : PackStatus::Declined);
            if (accepted) {
                DownloadPack(url, hash);
            } else if (f.required) {
                const std::string reason = "The server requires its resource pack.";
                game.SetDisconnectInfo(-1, reason, false);
                game.FailConnect(reason);
                if (auto* connection = game.javaPlay.Transport())
                    connection->Close();
            }
            return true;
        }
        }
        return true;
    }

    bool java::Screens::RequestCompletion(const std::string& text) {
        auto& play = game.javaPlay;

        if (!game.IsJava() || !game.loadProgress.Initialized() || text.empty() || text.size() > 1024)
            return false;
        {
            std::lock_guard lock(game.worldExtraMutex);
            if (play.completionPending)
                return false;
            play.completionPending = text;
            play.completion.reset();
        }
        if (play.modern) {
            java::Writer request;
            request.Var(++play.completionId);
            request.String(text);

            if (play.Transport() && play.Transport()->Send(0x09, request.bytes))
                return true;

            std::lock_guard lock(game.worldExtraMutex);
            play.completionPending.reset();
            return false;
        }

        std::optional<std::array<int, 3>> block;
        {
            std::lock_guard lock(game.worldExtraMutex);
            block = play.lookBlock;
        }
        java::Writer p;
        p.String(text);
        p.U8(block ? 1 : 0);
        if (block)
            p.Position((*block)[0], (*block)[1], (*block)[2]);
        if (game.javaPackets.Send(0x14, p))
            return true;
        std::lock_guard lock(game.worldExtraMutex);
        play.completionPending.reset();
        return false;
    }

    std::optional<std::pair<std::string, std::vector<std::string>>> java::Screens::TakeCompletion() {
        std::lock_guard lock(game.worldExtraMutex);
        auto result = std::move(game.javaPlay.completion);
        game.javaPlay.completion.reset();
        return result;
    }

    void java::Screens::SendPackStatus(const std::string& hash, java::v763::PackStatus status) {
        if (game.javaPlay.modern) {
            if (auto* connection = game.javaPlay.Transport())
                connection->Send(0x24, java::v763::PackResponse(status).bytes);
            return;
        }

        java::Writer packet;
        packet.String(hash);
        packet.Var(static_cast<uint32_t>(status));
        game.javaPackets.Send(0x19, packet);
    }

    void java::Screens::CancelPack() {
        std::lock_guard lock(packMutex);
        ++packSerial;
        if (packJob)
            packJob->cancel = true;
        packJob.reset();
    }

    bool java::Screens::RequestStatistics() {
        if (!game.IsJava() || !game.javaPlay.modern || !game.loadProgress.Initialized())
            return false;

        java::Writer request;
        request.Var(1);
        return game.javaPackets.Send(0x16, request);
    }
}
