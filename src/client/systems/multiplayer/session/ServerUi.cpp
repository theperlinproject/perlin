#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/multiplayer/java/1.20.1/Session.hpp"
#include "network/java/JavaLegacyText.hpp"
#include "client/systems/i18n/Lang.hpp"
#include "client/systems/multiplayer/NbtJson.hpp"
#include "util/Log.hpp"
#include "util/Env.hpp"
#include "client/systems/multiplayer/bedrock/inventory/Actions.hpp"
#include "client/systems/multiplayer/ItemNbtInfo.hpp"

#include <algorithm>
#include <cmath>

namespace perlin {
    using namespace proto;

    bool GameSession::TakeDduiScreen(ui::DduiScreen& out) {
        std::lock_guard lock(serverUi.mutex);
        if (serverUi.pendingDdui.empty())
            return false;
        out = std::move(serverUi.pendingDdui.front());
        serverUi.pendingDdui.pop_front();
        return true;
    }

    bool GameSession::SendDduiUpdate(const ui::DduiScreen& screen, const std::string& path,
                                     const json::Value& value) {
        // Older protocols name the store, property and path separately; their
        // data store packets do not carry over to the variable form.
        if (ServerProtocol() > 0 && ServerProtocol() < kBedrockProtocol)
            return false;
        const std::string store = screen.StoreName();
        ServerboundDataStorePacket p;
        p.variableName = ui::DduiState::VariableName(store, path);
        if (value.IsBool()) {
            p.value.dataType = DataStoreValueDataType::Bool;
            p.value.data = value.boolean;
        } else if (value.IsNumber() && std::isfinite(value.number)) {
            p.value.dataType = DataStoreValueDataType::Double;
            p.value.data = value.number;
        } else if (value.IsString()) {
            p.value.dataType = DataStoreValueDataType::String;
            p.value.data = value.string;
        } else
            return false;
        {
            std::lock_guard lock(serverUi.mutex);
            if (!serverUi.openDdui.contains(screen.formId))
                return false;
            const auto next = serverUi.dduiState.NextVariable(store, path);
            if (!next)
                return false;
            const auto* root = serverUi.dduiState.Read(store, ui::DduiState::kVariableProperty);
            const auto* previous = root ? ui::DduiState::At(*root, path) : nullptr;
            if (!previous || previous->type != value.type)
                return false;
            p.updateCount = *next;
        }
        if (!Send(p))
            return false;
        // Do not hold the state lock during transport callbacks. A newer server
        // count received in the meantime wins over the optimistic write.
        std::lock_guard lock(serverUi.mutex);
        if (!serverUi.openDdui.contains(screen.formId))
            return false;
        serverUi.dduiState.SetVariable(p.variableName, p.updateCount, value);
        return true;
    }

    bool GameSession::CloseDduiScreen(uint32_t id, const std::string& reason) {
        {
            std::lock_guard lock(serverUi.mutex);
            if (!serverUi.openDdui.erase(id))
                return false;
            std::erase_if(serverUi.pendingDdui, [&](const auto& s) {
                return s.formId == id;
            });
        }
        ServerboundDataDrivenScreenClosedPacket p;
        p.formId = id;
        p.closeReason = reason;
        return Send(p);
    }

    bool GameSession::TakeServerForm(ServerForm& out) {
        std::lock_guard<std::mutex> lk(serverUi.mutex);
        if (serverUi.pendingForms.empty())
            return false;
        out = std::move(serverUi.pendingForms.front());
        serverUi.pendingForms.pop_front();
        return true;
    }

    bool GameSession::SendFormResponse(uint32_t id, const std::string* data, bool busy) {
        if (id >= 0xE0000000u && id < 0xF0000000u)
            return javaScreens.HandleLocalForm(id, data);
        if (id >= 0xF0000000u) {
            SignEditRequest request;
            bool known = false;
            {
                std::lock_guard<std::mutex> lk(serverUi.mutex);
                const auto it = serverUi.signForms.find(id);
                if (it != serverUi.signForms.end()) {
                    request = it->second;
                    serverUi.signForms.erase(it);
                    known = true;
                }
            }
            if (!known || !data)
                return known;
            json::Value answers;
            std::string error;
            if (!json::Value::Parse(*data, answers, error) || !answers.IsArray())
                return false;
            std::string text;
            for (size_t i = 0; i < 4; i++) {
                if (i > 0)
                    text += '\n';
                if (i < answers.array.size() && answers.array[i].IsString())
                    text += answers.array[i].string;
            }
            return SendSignText(request.x, request.y, request.z, request.front, text);
        }
        ModalFormResponsePacket p;
        p.formId = id;
        if (data) {
            p.hasResponseData = true;
            p.data = *data;
            p.hasCancelReason = false;
        } else {
            p.hasResponseData = false;
            p.hasCancelReason = true;
            p.cancelReason = busy ? ModalFormResponsePacketCancelReason::Busy
                                  : ModalFormResponsePacketCancelReason::Closed;
        }
        return Send(p);
    }

    bool GameSession::SendServerSettingsRequest() {
        ServerSettingsRequestPacket p;
        return Send(p);
    }

    std::vector<GameSession::BossBar> GameSession::BossBars() const {
        if (IsJava() && !IsJava1122()) {
            // 1.8.9 has no boss bar packet: RenderWither / RenderDragon call
            // BossStatus.setBossStatus for the boss being rendered (servers keep an invisible
            // wither in front of the player). Its health fraction and display name are shown.
            std::vector<BossBar> out;
            const auto me = motionState.Pose();
            double best = 1e18;
            BossBar bar;
            entities.Visit([&](const entity::Entity& e) {
                const bool wither = e.type == "minecraft:wither", dragon = e.type == "minecraft:ender_dragon";
                if (!wither && !dragon)
                    return;
                const double dx = e.pos.x - me.x, dy = e.pos.y - me.y, dz = e.pos.z - me.z,
                             d = dx * dx + dy * dy + dz * dz;
                if (d > best || d > 256.0 * 256.0)
                    return;
                best = d;
                float max = wither ? 300.0f : 200.0f;
                if (const auto it = e.attributes.find("minecraft:health");
                    it != e.attributes.end() && it->second.max > 0)
                    max = it->second.max;
                const float health = e.health >= 0 ? e.health : max;
                bar.id = static_cast<int64_t>(e.runtimeId);
                bar.title = e.nameTag.empty() ? std::string(wither ? "Wither" : "Ender Dragon")
                                              : java::LegacyDisplayText(e.nameTag);
                bar.progress = std::clamp(health / max, 0.0f, 1.0f);
                bar.color = 0; // the 1.8 bar is pink
            });
            if (best < 1e18)
                out.push_back(std::move(bar));
            return out;
        }
        std::lock_guard<std::mutex> lk(serverUi.mutex);
        return serverUi.bossBars;
    }

    bool GameSession::TakeToast(ServerToast& out) {
        std::lock_guard<std::mutex> lk(serverUi.mutex);
        if (serverUi.toasts.empty())
            return false;
        out = std::move(serverUi.toasts.front());
        serverUi.toasts.pop_front();
        return true;
    }

    bool GameSession::TakePickItemNotice(GuiDataState::Notice& out) {
        std::lock_guard lock(serverUi.mutex);
        return serverUi.guiData.TakeNotice(out);
    }

    void GameSession::TickServerGui() {
        std::lock_guard lock(serverUi.mutex);
        serverUi.guiData.Tick();
    }

    void GameSession::ResetServerGui() {
        std::lock_guard lock(serverUi.mutex);
        serverUi.guiData.Clear();
        serverUi.openBook.reset();
        serverUi.pendingDdui.clear();
        serverUi.openDdui.clear();
        serverUi.dduiState.Clear();
        serverUi.inventoryUiOptions = {};
        serverUi.furnaceUiOptions = {};
    }

    std::shared_ptr<const GameSession::ScoreboardView> GameSession::ScoreboardSnapshot() const {
        std::lock_guard<std::mutex> lk(serverUi.mutex);
        return serverUi.scoreboardCache.Get([this] {
            ScoreboardView view;
            std::string activeObjective = serverUi.sidebarObjective;
            if (IsJava()) {
                if (const auto* team = javaPlay.teams.Find(playerName);
                    team && team->color >= 0 && team->color <= 15) {
                    const auto& colored = javaPlay.displayObjectives[3 + team->color];
                    if (!colored.empty())
                        activeObjective = colored;
                }
            }
            if (activeObjective.empty())
                return view;
            const auto obj = serverUi.objectives.find(activeObjective);
            if (obj == serverUi.objectives.end())
                return view;
            view.visible = true;
            view.title = IsJava() ? java::LegacyDisplayText(obj->second.display) : obj->second.display;
            view.descending = obj->second.sortOrder == 1;
            for (const auto& [key, value] : serverUi.scoreValues) {
                if (key.objective != activeObjective || (IsJava() && value.name.starts_with('#')))
                    continue;
                ScoreRow row;
                row.name =
                    IsJava() ? java::LegacyDisplayText(javaPlay.teams.FormatSidebar(value.name)) : value.name;
                row.score = value.score;
                row.order = key.id;
                view.rows.push_back(std::move(row));
            }
            std::ranges::stable_sort(view.rows, [&](const ScoreRow& a, const ScoreRow& b) {
                if (a.score != b.score)
                    return view.descending ? a.score > b.score : a.score < b.score;
                if (IsJava()) {
                    const auto raw = [&](int64_t id) -> std::string_view {
                        auto it = serverUi.scoreValues.find({activeObjective, id});
                        return it == serverUi.scoreValues.end() ? std::string_view{}
                                                                : std::string_view(it->second.name);
                    };
                    const auto l = raw(a.order), r = raw(b.order);
                    return std::lexicographical_compare(l.begin(), l.end(), r.begin(), r.end(),
                                                        [](unsigned char x, unsigned char y) {
                                                            return std::tolower(x) < std::tolower(y);
                                                        });
                }
                return a.order < b.order;
            });
            if (view.rows.size() > 15)
                view.rows.resize(15);
            return view;
        });
    }

    namespace {
        void PutVarint(std::vector<uint8_t>& o, uint32_t v) {
            while (v >= 0x80) {
                o.push_back(static_cast<uint8_t>(v | 0x80));
                v >>= 7;
            }
            o.push_back(static_cast<uint8_t>(v));
        }

        void PutName(std::vector<uint8_t>& o, uint8_t type, const std::string& name) {
            o.push_back(type);
            PutVarint(o, static_cast<uint32_t>(name.size()));
            o.insert(o.end(), name.begin(), name.end());
        }

        void PutString(std::vector<uint8_t>& o, const std::string& k, const std::string& v) {
            PutName(o, 8, k);
            PutVarint(o, static_cast<uint32_t>(v.size()));
            o.insert(o.end(), v.begin(), v.end());
        }

        void PutInt(std::vector<uint8_t>& o, const std::string& k, int32_t v) {
            PutName(o, 3, k);
            PutVarint(o, (static_cast<uint32_t>(v) << 1) ^ static_cast<uint32_t>(v >> 31));
        }

        void PutByte(std::vector<uint8_t>& o, const std::string& k, uint8_t v) {
            PutName(o, 1, k);
            o.push_back(v);
        }

        std::vector<uint8_t> SignNbt(int x, int y, int z, bool front, const std::string& text,
                                     const BlockEntity* old) {
            std::vector<uint8_t> o;
            PutName(o, 10, "");
            PutString(o, "id", "Sign");
            PutInt(o, "x", x);
            PutInt(o, "y", y);
            PutInt(o, "z", z);
            PutByte(o, "isMovable", 1);
            PutByte(o, "IsWaxed", 0);
            auto face = [&](const char* key, const std::string& t, uint32_t color, bool glow) {
                PutName(o, 10, key);
                PutString(o, "Text", t);
                PutInt(o, "SignTextColor", static_cast<int32_t>(color));
                PutByte(o, "IgnoreLighting", glow ? 1 : 0);
                PutByte(o, "HideGlowOutline", 0);
                PutString(o, "TextOwner", "");
                PutByte(o, "PersistFormatting", 1);
                o.push_back(0);
            };
            const SignFace empty;
            const SignFace& f = old ? old->front : empty;
            const SignFace& b = old ? old->back : empty;
            if (front) {
                face("FrontText", text, f.color, f.glow);
                face("BackText", b.text, b.color, b.glow);
            } else {
                face("FrontText", f.text, f.color, f.glow);
                face("BackText", text, b.color, b.glow);
            }
            o.push_back(0);
            return o;
        }
    }

    bool GameSession::TakeSignRequest(SignEditRequest& out) {
        std::lock_guard<std::mutex> lk(worldExtraMutex);
        if (serverUi.signRequests.empty())
            return false;
        out = serverUi.signRequests.front();
        serverUi.signRequests.pop_front();
        return true;
    }

    void GameSession::QueueSignEditor(int x, int y, int z, bool front) {
        BlockEntity existing;
        std::string text;
        if (blockEntities.Get(x, y, z, existing))
            text = front ? existing.front.text : existing.back.text;
        std::vector<std::string> lines(4);
        size_t from = 0;
        for (size_t i = 0; i < 4 && from <= text.size(); i++) {
            const size_t end = text.find('\n', from);
            lines[i] = text.substr(from, end == std::string::npos ? std::string::npos : end - from);
            if (end == std::string::npos)
                break;
            from = end + 1;
        }
        json::Value form = json::Value::MakeObject();
        form.Set("type", json::Value("custom_form"));
        form.Set("title", json::Value(front ? "Edit Sign" : "Edit Sign (Back)"));
        json::Value content = json::Value::MakeArray();
        for (size_t i = 0; i < 4; i++) {
            json::Value input = json::Value::MakeObject();
            input.Set("type", json::Value("input"));
            input.Set("text", json::Value("Line " + std::to_string(i + 1)));
            input.Set("placeholder", json::Value(""));
            input.Set("default", json::Value(lines[i]));
            content.Push(std::move(input));
        }
        form.Set("content", std::move(content));
        std::lock_guard<std::mutex> lk(serverUi.mutex);
        const uint32_t id = 0xF0000000u + serverUi.signFormSerial++;
        serverUi.signForms[id] = {x, y, z, front};
        serverUi.pendingForms.push_back({id, form.Dump()});
        if (serverUi.pendingForms.size() > 16) {
            serverUi.signForms.erase(serverUi.pendingForms.front().id);
            serverUi.pendingForms.pop_front();
        }
    }

    bool GameSession::SendSignText(int x, int y, int z, bool front, const std::string& text) {
        if (IsJava()) {
            if (javaPlay.modern) {
                const auto packet = java::session::v1201::EncodeSignEdit(x, y, z, front, text);
                return packet && javaSession->SendNative(*packet);
            }

            auto packet = java::SignEditPacket(x, y, z, text, IsJava1122());
            if (!front || !packet)
                return false;
            if (IsJava1122())
                return javaPackets.Send1122({java::v1122::Serverbound::UpdateSign, std::move(*packet)});
            return javaPackets.Send(0x12, *packet);
        }
        const BlockEntity* old = nullptr;
        BlockEntity copy;
        if (blockEntities.Get(x, y, z, copy)) {
            old = &copy;
        }
        BlockEntityDataPacket p;
        p.position = {x, y, z};
        p.nbt.bytes = SignNbt(x, y, z, front, text, old);
        return Send(p);
    }

    int GameSession::WindowProperty(int window, int property, int fallback) const {
        std::lock_guard<std::mutex> lk(worldExtraMutex);
        auto w = serverUi.windowData.find(window);
        if (w == serverUi.windowData.end())
            return fallback;
        auto v = w->second.find(property);
        return v == w->second.end() ? fallback : v->second;
    }

    bool GameSession::TakeNpcDialogue(NpcDialogueView& out) {
        std::lock_guard<std::mutex> lk(worldExtraMutex);
        if (serverUi.npcDialogues.empty())
            return false;
        out = std::move(serverUi.npcDialogues.front());
        serverUi.npcDialogues.pop_front();
        return true;
    }

    bool GameSession::TakeTrade(TradeView& out) {
        std::lock_guard<std::mutex> lk(worldExtraMutex);
        if (!serverUi.pendingTrade)
            return false;
        out = std::move(*serverUi.pendingTrade);
        serverUi.pendingTrade.reset();
        return true;
    }

    std::optional<GameSession::MapView> GameSession::Map(int64_t id) const {
        std::lock_guard<std::mutex> lk(worldExtraMutex);
        auto it = serverUi.maps.find(id);
        if (it == serverUi.maps.end())
            return std::nullopt;
        return it->second;
    }

    GameSession::TitleText GameSession::GetTitleText() const {
        std::lock_guard lock(statusMutex);
        return serverUi.titleText.Snapshot(TitleText::Clock::now());
    }

    GameSession::ScreenAnimation GameSession::TakeScreenAnimation() {
        std::lock_guard<std::mutex> lk(worldState.settingsMutex);
        return std::exchange(worldState.screenAnimation, ScreenAnimation{});
    }

    bool GameSession::TakeCreditsRequest() {
        return worldState.creditsRequested.exchange(false);
    }

    int GameSession::OwnPermission() const {
        std::lock_guard<std::mutex> lk(serverUi.tabMutex);
        const auto it = serverUi.permByUid.find(motionState.uniqueId);
        return it == serverUi.permByUid.end() ? -1 : it->second;
    }

    bool GameSession::TakeFormClosed() {
        std::lock_guard lock(serverUi.mutex);
        return std::exchange(serverUi.formClosed, false);
    }

    GameSession::ScoreboardView GameSession::Scoreboard() const {
        return *ScoreboardSnapshot();
    }

    bool GameSession::OpenHeldBook() {
        if (GameType() == 6 || Cancelled())
            return false;
        OpenBookState state;
        state.world = worldState.Serial();
        state.original.edition = IsJava() ? book::Edition::Java : book::Edition::Bedrock;
        {
            std::lock_guard lock(statusMutex);
            state.slot = std::clamp(inventory.selected, 0, 8);
            if (IsJava()) {
                const auto& held = javaPlay.inventory.player[36 + state.slot];
                if (java::Empty(held) || (held.id != 386 && held.id != 387))
                    return false;
                state.javaBook = java::ReadBook(held);
                const auto& source = state.javaBook;
                state.original.editable = source.editable;
                state.original.title = source.title;
                state.original.author = source.author;
                for (const auto& text : source.pages) {
                    book::Page page;
                    if (source.editable)
                        page.text = text;
                    else {
                        auto rich = java::ReadBookPage(text);
                        page.text = std::move(rich.text);
                        for (auto& action : rich.actions)
                            page.actions.push_back({action.begin, action.end, std::move(action.command)});
                    }
                    state.original.pages.push_back(std::move(page));
                }
            } else {
                if (useOffhand)
                    return false;
                const auto& info = inventory.hotbar[state.slot];
                if (info.Empty() ||
                    (info.name != "minecraft:writable_book" && info.name != "minecraft:written_book"))
                    return false;
                state.original.editable = info.name == "minecraft:writable_book";
                state.revision = inventoryState.itemSlotRevisions[state.slot];
                state.epoch = inventoryState.itemStateRevision;
                if (const auto* bytes = bedrock::actions::NbtOf(inventoryState.RawLocked(state.slot))) {
                    auto nbt = ParseItemNbt(*bytes, true);
                    if (!nbt.ok) {
                        Log("book", "invalid book item NBT");
                        return true;
                    }
                    state.original.pages = std::move(nbt.bookPages);
                    state.original.title = std::move(nbt.bookTitle);
                    state.original.author = std::move(nbt.bookAuthor);
                }
            }
        }
        // Keep oversized or legacy server books readable, but do not let an
        // editor truncate them to its writable-page limit.
        if (state.original.pages.size() > book::kMaxPages)
            state.original.editable = false;
        std::lock_guard lock(serverUi.mutex);
        if (state.world != worldState.Serial())
            return true;
        if (serverUi.openBook && !serverUi.openBook->pending && serverUi.openBook->original.editable)
            return true;
        state.original.token = ++serverUi.bookSerial;
        serverUi.openBook = std::move(state);
        return true;
    }

    bool GameSession::TakeBook(book::Document& out) {
        std::lock_guard lock(serverUi.mutex);
        if (!serverUi.openBook || !serverUi.openBook->pending ||
            serverUi.openBook->world != worldState.Serial())
            return false;
        serverUi.openBook->pending = false;
        out = serverUi.openBook->original;
        if (out.pages.empty())
            out.pages.emplace_back();
        return true;
    }

    bool GameSession::BookOpen(uint64_t token) const {
        std::lock_guard lock(serverUi.mutex);
        return serverUi.openBook && serverUi.openBook->original.token == token &&
               serverUi.openBook->world == worldState.Serial();
    }

    void GameSession::CancelBook(uint64_t token) {
        std::lock_guard lock(serverUi.mutex);
        if (serverUi.openBook && serverUi.openBook->original.token == token)
            serverUi.openBook.reset();
    }

    bool GameSession::RunBookCommand(uint64_t token, size_t page, size_t action) {
        std::string command;
        {
            std::lock_guard lock(serverUi.mutex);
            if (!serverUi.openBook || serverUi.openBook->original.token != token ||
                serverUi.openBook->world != worldState.Serial() ||
                page >= serverUi.openBook->original.pages.size() || serverUi.openBook->original.editable ||
                action >= serverUi.openBook->original.pages[page].actions.size())
                return false;
            command = serverUi.openBook->original.pages[page].actions[action].value;
        }
        return command.starts_with("java:run:") && SendChat(command.substr(9));
    }

    bool GameSession::FinishBook(const book::Document& document, bool sign) {
        OpenBookState state;
        {
            std::lock_guard lock(serverUi.mutex);
            if (!serverUi.openBook || serverUi.openBook->world != worldState.Serial() ||
                serverUi.openBook->original.token != document.token ||
                !book::ValidEdit(serverUi.openBook->original, document, sign))
                return false;
            state = *serverUi.openBook;
        }
        {
            std::lock_guard lock(statusMutex);
            if (state.slot != inventory.selected || state.world != worldState.Serial())
                return false;
            if (IsJava()) {
                if (javaPlay.inventory.player[36 + state.slot] != state.javaBook.stack)
                    return false;
            } else if (state.epoch != inventoryState.itemStateRevision ||
                       state.revision != inventoryState.itemSlotRevisions[state.slot] ||
                       inventory.hotbar[state.slot].name != "minecraft:writable_book")
                return false;
        }
        auto desired = document.pages;
        book::TrimNewBlankPages(desired, state.original.pages.size());
        if (sign && desired.empty())
            desired.emplace_back();
        bool ok = true;
        if (IsJava()) {
            auto book = state.javaBook;
            std::vector<std::string> pages;
            for (const auto& page : desired)
                pages.push_back(page.text);
            book.modified = pages != book.pages || sign;
            book.pages = std::move(pages);
            book.title = document.title;
            if (javaPlay.modern) {
                if (book.modified) {
                    std::optional<std::string_view> title;
                    if (sign)
                        title = book.title;

                    const auto packet = java::session::v1201::EncodeBookEdit(state.slot, book.pages, title);
                    ok = state.world == worldState.Serial() && javaSession->SendNative(packet);
                }
            } else if (const auto payload = java::BookPayload(book, sign, playerName)) {
                java::Writer p;
                p.String(payload->first);
                p.Raw(payload->second);
                ok = state.world == worldState.Serial() && javaPackets.Send(0x17, p);
            }
        } else {
            for (const auto& edit : book::PlanEdits(state.original.pages, desired)) {
                proto::BookEditPacket packet;
                packet.inventorySlot = state.slot;
                packet.pageNumber = static_cast<int32_t>(edit.index);
                packet.page1 = packet.pageNumber;
                packet.page2 = static_cast<int32_t>(edit.other);
                packet.text = edit.page.text;
                packet.photoName = edit.page.photo;
                using Type = proto::BookEditPacketType;
                switch (edit.kind) {
                case book::EditKind::Replace:
                    packet.type = Type::ReplacePage;
                    break;
                case book::EditKind::Add:
                    packet.type = Type::AddPage;
                    break;
                case book::EditKind::Delete:
                    packet.type = Type::DeletePage;
                    break;
                case book::EditKind::Swap:
                    packet.type = Type::SwapPages;
                    break;
                }
                if (state.world != worldState.Serial() || !Send(packet)) {
                    ok = false;
                    break;
                }
            }
            if (ok && sign) {
                proto::BookEditPacket packet;
                packet.inventorySlot = state.slot;
                packet.type = proto::BookEditPacketType::Sign;
                packet.title = document.title;
                packet.author = playerName;
                packet.xuid = connectionState.onlineCreds.xuid;
                ok = state.world == worldState.Serial() && Send(packet);
            }
        }
        // Even a partially sent Bedrock edit sequence must not be replayed on
        // retry against an unknown server page list. Reopen the authoritative book.
        CancelBook(document.token);
        if (!ok)
            Log("book", "book update failed; reopen the item to synchronize");
        return ok;
    }
}
