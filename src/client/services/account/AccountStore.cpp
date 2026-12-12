#include "client/services/account/AccountStore.hpp"

#include "util/JsonValue.hpp"
#include "util/FileIo.hpp"
#include "util/AndroidDataPath.hpp"
#include "util/Paths.hpp"
#include "util/Platform.hpp"

#include <filesystem>
#include <algorithm>
#include <fstream>
#include <random>

namespace perlin::services {
    namespace fs = std::filesystem;

    void AccountStore::Load(const std::string& dir, bool onlineLogin, const std::string& playerName,
                            Forget forget) {
        dataDir = dir;
        forgetAuth = std::move(forget);
        entries.clear();
        activeId.clear();
        std::string accountsText;
        if (file::Read(dataDir + "/accounts.json", accountsText)) {
            json::Value root;
            std::string error;
            if (json::Value::Parse(accountsText, root, error) && root.IsObject()) {
                if (const json::Value* list = root.Find("accounts"); list && list->IsArray())
                    for (const json::Value& a : list->array) {
                        if (!a.IsObject())
                            continue;
                        AccountEntry e;
                        if (const json::Value* v = a.Find("id"))
                            e.id = v->StringOr("");
                        if (const json::Value* v = a.Find("type"))
                            e.microsoft = v->StringOr("") == "microsoft" || v->StringOr("") == "java";
                        if (const json::Value* v = a.Find("name"))
                            e.name = v->StringOr("");
                        if (const json::Value* v = a.Find("auth"))
                            e.authFile = v->StringOr("");
                        if (const json::Value* v = a.Find("skin"); v && v->IsString()) {
                            e.skinKnown = true;
                            e.skin = v->StringOr("");
                        }
                        if (const json::Value* v = a.Find("cape"))
                            e.cape = v->StringOr("");
#ifdef __ANDROID__
                        e.skin = paths::RelocateAndroidDataPath(e.skin, dataDir);
                        e.cape = paths::RelocateAndroidDataPath(e.cape, dataDir);
#elif defined(PERLIN_IOS)
                        e.skin = paths::RelocateIosDataPath(e.skin, dataDir);
                        e.cape = paths::RelocateIosDataPath(e.cape, dataDir);
#endif
                        if (const json::Value* v = a.Find("linked"))
                            e.linkedId = v->StringOr("");
                        if (e.id.empty() || (e.microsoft && e.authFile.empty()) ||
                            (!e.microsoft && e.name.empty()))
                            continue;
                        entries.push_back(std::move(e));
                    }
                if (const json::Value* v = root.Find("active"))
                    activeId = v->StringOr("");
            }
            // Drop only broken associations, never credentials.
            for (auto& e : entries)
                if (!e.linkedId.empty()) {
                    const auto other = std::ranges::find_if(entries, [&](const auto& o) {
                        return o.id == e.linkedId;
                    });
                    if (other == entries.end() || other->linkedId != e.id || !e.microsoft ||
                        !other->microsoft || other->IsJava() == e.IsJava())
                        e.linkedId.clear();
                }
            if (std::ranges::none_of(entries,
                                     [&](const AccountEntry& e) {
                                         return e.id == activeId;
                                     }) &&
                !entries.empty())
                activeId = entries.front().id;
            return;
        }
        std::error_code ec;
        if (fs::exists(dataDir + "/auth.json", ec)) {
            entries.push_back({"ms-1", true, std::string(), "auth.json"});
            if (onlineLogin)
                activeId = "ms-1";
        }
        if (!playerName.empty()) {
            entries.push_back({"off-1", false, playerName, std::string()});
            if (activeId.empty())
                activeId = "off-1";
        }
        if (activeId.empty() && !entries.empty())
            activeId = entries.front().id;
        Save();
    }

    void AccountStore::Save() const {
        if (dataDir.empty())
            return;
        json::Value list = json::Value::MakeArray();
        for (const AccountEntry& e : entries) {
            json::Value a = json::Value::MakeObject();
            a.Set("id", json::Value(e.id));
            a.Set("type", json::Value(e.IsJava() ? "java" : (e.microsoft ? "microsoft" : "offline")));
            a.Set("name", json::Value(e.name));
            if (e.microsoft)
                a.Set("auth", json::Value(e.authFile));
            if (!e.linkedId.empty())
                a.Set("linked", json::Value(e.linkedId));
            if (e.skinKnown) {
                a.Set("skin", json::Value(e.skin));
                a.Set("cape", json::Value(e.cape));
            }
            list.Push(std::move(a));
        }
        json::Value root = json::Value::MakeObject();
        root.Set("accounts", std::move(list));
        root.Set("active", json::Value(activeId));
        std::error_code ec;
        fs::create_directories(dataDir, ec);
        const std::string path = dataDir + "/accounts.json";
        {
            std::ofstream out(path + ".tmp", std::ios::binary | std::ios::trunc);
            out << root.Dump(2);
        }
        fs::rename(path + ".tmp", path, ec);
    }

    std::vector<AccountEntry> AccountStore::Entries() const {
        std::vector<AccountEntry> visible;
        for (const auto& e : entries) {
            visible.push_back(e);
            if (!Linked(e))
                visible.back().linkedId.clear();
        }
        return visible;
    }

    const AccountEntry* AccountStore::Active() const {
        for (const AccountEntry& e : entries)
            if (e.id == activeId)
                return &e;
        return entries.empty() ? nullptr : &entries.front();
    }

    bool AccountStore::SetActive(const std::string& id) {
        for (const AccountEntry& e : entries)
            if (e.id == id) {
                activeId = id;
                Save();
                return true;
            }
        return false;
    }

    const AccountEntry* AccountStore::Linked(const AccountEntry& entry) const {
        if (!entry.microsoft || entry.linkedId.empty())
            return nullptr;
        for (const auto& other : entries)
            if (other.id == entry.linkedId && other.linkedId == entry.id && other.microsoft &&
                other.IsJava() != entry.IsJava())
                return &other;
        return nullptr;
    }

    const AccountEntry* AccountStore::ForEdition(bool javaEdition) const {
        const auto* active = Active();
        if (!active || !active->microsoft || active->IsJava() == javaEdition)
            return active;
        return Linked(*active);
    }

    std::string AccountStore::EditionError(bool javaEdition) const {
        const auto* active = Active();
        if (!active || !active->microsoft || ForEdition(javaEdition))
            return {};
        return javaEdition ? "Bedrock account selected. Select or link a Java account."
                           : "Java account selected. Select or link a Bedrock account.";
    }

    bool AccountStore::Link(const std::string& first, const std::string& second) {
        if (first == second)
            return false;
        auto a = std::ranges::find_if(entries, [&](const auto& e) {
            return e.id == first;
        });
        auto b = std::ranges::find_if(entries, [&](const auto& e) {
            return e.id == second;
        });
        if (a == entries.end() || b == entries.end() || !a->microsoft || !b->microsoft || a->name.empty() ||
            b->name.empty() || a->IsJava() == b->IsJava() || !a->linkedId.empty() || !b->linkedId.empty())
            return false;
        a->linkedId = b->id;
        b->linkedId = a->id;
        const auto& appearance = a->skinKnown ? *a : *b;
        if (appearance.skinKnown) {
            const auto skin = appearance.skin, cape = appearance.cape;
            a->skinKnown = b->skinKnown = true;
            a->skin = b->skin = skin;
            a->cape = b->cape = cape;
        }
        Save();
        return true;
    }

    bool AccountStore::Unlink(const std::string& id) {
        auto a = std::ranges::find_if(entries, [&](const auto& e) {
            return e.id == id;
        });
        if (a == entries.end() || a->linkedId.empty())
            return false;
        const auto otherId = a->linkedId;
        a->linkedId.clear();
        for (auto& e : entries)
            if (e.id == otherId && e.linkedId == id)
                e.linkedId.clear();
        Save();
        return true;
    }

    std::string AccountStore::NewId(const char* prefix) const {
        std::random_device rd;
        for (;;) {
            const std::string id = std::string(prefix) + std::to_string(rd() % 1000000);
            bool used = false;
            for (const AccountEntry& e : entries)
                used = used || e.id == id;
            if (!used)
                return id;
        }
    }

    std::string AccountStore::NewAuthFile(bool java) const {
        std::error_code ec;
        fs::create_directories(dataDir + "/accounts", ec);
        std::random_device rd;
        for (;;) {
            const std::string rel = std::string(java ? "accounts/java-auth-" : "accounts/auth-") +
                                    std::to_string(rd() % 100000000) + ".json";
            if (!fs::exists(dataDir + "/" + rel, ec))
                return rel;
        }
    }

    const AccountEntry& AccountStore::AddOffline(const std::string& name) {
        for (AccountEntry& e : entries)
            if (!e.microsoft && e.name == name) {
                activeId = e.id;
                Save();
                return e;
            }
        entries.push_back({NewId("off-"), false, name, std::string()});
        activeId = entries.back().id;
        Save();
        return entries.back();
    }

    const AccountEntry& AccountStore::AddMicrosoft(const std::string& gamertag, const std::string& authFile) {
        for (AccountEntry& e : entries)
            if (e.microsoft && e.IsJava() == authFile.starts_with("accounts/java-auth-") &&
                !gamertag.empty() && e.name == gamertag) {
                if (e.authFile != authFile) {
                    // Matching names alone do not establish identity after a fresh sign-in.
                    for (auto& other : entries)
                        if (other.linkedId == e.id)
                            other.linkedId.clear();
                    e.linkedId.clear();
                    ForgetAuth(e.authFile);
                }
                e.authFile = authFile;
                activeId = e.id;
                Save();
                return e;
            }
        entries.push_back({NewId("ms-"), true, gamertag, authFile});
        activeId = entries.back().id;
        Save();
        return entries.back();
    }

    void AccountStore::ForgetAuth(const std::string& authFile) const {
        if (authFile.empty())
            return;
        if (forgetAuth) {
            forgetAuth(dataDir + "/" + authFile);
            return;
        }
        std::error_code ec;
        fs::remove(dataDir + "/" + authFile, ec);
    }

    void AccountStore::Rename(const std::string& id, const std::string& name) {
        for (AccountEntry& e : entries)
            if (e.id == id && e.name != name) {
                e.name = name;
                Save();
            }
    }

    void AccountStore::SetSkin(const std::string& id, const std::string& skin, const std::string& cape) {
        const auto source = std::ranges::find_if(entries, [&](const auto& e) {
            return e.id == id;
        });
        if (source == entries.end())
            return;
        const auto* partner = Linked(*source);
        bool changed = false;
        for (AccountEntry& e : entries)
            if ((e.id == id || (partner && e.id == partner->id)) &&
                (!e.skinKnown || e.skin != skin || e.cape != cape)) {
                e.skinKnown = true;
                e.skin = skin;
                e.cape = cape;
                changed = true;
            }
        if (changed)
            Save();
    }

    void AccountStore::Remove(const std::string& id) {
        for (size_t i = 0; i < entries.size(); i++) {
            if (entries[i].id != id)
                continue;
            if (entries[i].microsoft)
                ForgetAuth(entries[i].authFile);
            // Removing either side must detach the surviving account.
            for (auto& e : entries)
                if (e.linkedId == id)
                    e.linkedId.clear();
            entries.erase(entries.begin() + static_cast<std::ptrdiff_t>(i));
            break;
        }
        if (std::ranges::none_of(entries, [&](const AccountEntry& e) {
                return e.id == activeId;
            })) {
            const auto* e = Active();
            activeId = e ? e->id : (entries.empty() ? std::string() : entries.front().id);
        }
        Save();
    }
}
