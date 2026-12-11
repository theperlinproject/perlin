#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/multiplayer/ItemNbtInfo.hpp"
#include "util/Log.hpp"

namespace perlin {
    namespace {
        const std::vector<uint8_t>* BookNbt(const proto::ItemV4& item) {
            if (const auto* with = std::get_if<proto::ItemExtraDataWithBlockingTick>(&item.extra))
                return with->nbt ? &with->nbt->nbt.bytes : nullptr;
            if (const auto* without = std::get_if<proto::ItemExtraDataWithoutBlockingTick>(&item.extra))
                return without->nbt ? &without->nbt->nbt.bytes : nullptr;
            return nullptr;
        }
    }

    bool GameSession::OpenHeldBook() {
        if (GameType() == 6 || Cancelled())
            return false;
        OpenBookState state;
        state.world = WorldSerial();
        state.original.edition = IsJava() ? book::Edition::Java : book::Edition::Bedrock;
        {
            std::lock_guard lock(statusMutex);
            state.slot = std::clamp(inventory.selected, 0, 8);
            if (IsJava()) {
                const auto& held = javaInventory.player[36 + state.slot];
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
                state.revision = itemSlotRevisions[state.slot];
                state.epoch = itemStateRevision;
                if (const auto* bytes = BookNbt(InvRawLocked(state.slot))) {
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
        std::lock_guard lock(serverUiMutex);
        if (state.world != WorldSerial())
            return true;
        if (openBook && !openBook->pending && openBook->original.editable)
            return true;
        state.original.token = ++bookSerial;
        openBook = std::move(state);
        return true;
    }

    bool GameSession::TakeBook(book::Document& out) {
        std::lock_guard lock(serverUiMutex);
        if (!openBook || !openBook->pending || openBook->world != WorldSerial())
            return false;
        openBook->pending = false;
        out = openBook->original;
        if (out.pages.empty())
            out.pages.emplace_back();
        return true;
    }

    bool GameSession::BookOpen(uint64_t token) const {
        std::lock_guard lock(serverUiMutex);
        return openBook && openBook->original.token == token && openBook->world == WorldSerial();
    }

    void GameSession::CancelBook(uint64_t token) {
        std::lock_guard lock(serverUiMutex);
        if (openBook && openBook->original.token == token)
            openBook.reset();
    }

    bool GameSession::RunBookCommand(uint64_t token, size_t page, size_t action) {
        std::string command;
        {
            std::lock_guard lock(serverUiMutex);
            if (!openBook || openBook->original.token != token || openBook->world != WorldSerial() ||
                page >= openBook->original.pages.size() || openBook->original.editable ||
                action >= openBook->original.pages[page].actions.size())
                return false;
            command = openBook->original.pages[page].actions[action].value;
        }
        return command.starts_with("java:run:") && SendChat(command.substr(9));
    }

    bool GameSession::FinishBook(const book::Document& document, bool sign) {
        OpenBookState state;
        {
            std::lock_guard lock(serverUiMutex);
            if (!openBook || openBook->world != WorldSerial() || openBook->original.token != document.token ||
                !book::ValidEdit(openBook->original, document, sign))
                return false;
            state = *openBook;
        }
        {
            std::lock_guard lock(statusMutex);
            if (state.slot != inventory.selected || state.world != WorldSerial())
                return false;
            if (IsJava()) {
                if (javaInventory.player[36 + state.slot] != state.javaBook.stack)
                    return false;
            } else if (state.epoch != itemStateRevision || state.revision != itemSlotRevisions[state.slot] ||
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
            if (javaModern) {
                if (book.modified && state.world == WorldSerial() && JavaTransport()) {
                    java::Writer packet;
                    packet.Var(state.slot);
                    packet.Var(book.pages.size());

                    for (const auto& page : book.pages)
                        packet.String(page);

                    packet.U8(sign);
                    if (sign)
                        packet.String(book.title);

                    ok = JavaTransport()->Send(0x0e, packet.bytes);
                } else {
                    ok = !book.modified;
                }
            } else if (const auto payload = java::BookPayload(book, sign, playerName)) {
                java::Writer p;
                p.String(payload->first);
                p.Raw(payload->second);
                ok = state.world == WorldSerial() && SendJava(0x17, p);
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
                if (state.world != WorldSerial() || !Send(packet)) {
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
                packet.xuid = onlineCreds.xuid;
                ok = state.world == WorldSerial() && Send(packet);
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
