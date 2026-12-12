#include "network/java/1.20.1/Java1201.hpp"
#include "util/java/1.20.1/Java1201Traits.hpp"
#include "world/movement/java/1.8.9/Mining.hpp"
#include "network/java/1.20.1/Java1201Chat.hpp"
#include "network/java/JavaChat.hpp"
#include "network/java/JavaEnchants.hpp"
#include "network/java/1.20.1/Java1201Pack.hpp"
#include "client/ui/JavaAdvancements.hpp"
#include "network/java/1.20.1/Java1201Play.hpp"
#include <miniz.h>
#include <openssl/evp.h>
#include <openssl/rsa.h>
#include <openssl/x509.h>
#include "network/java/JavaConnection.hpp"
#include "network/java/JavaTarget.hpp"
#include "network/java/JavaInventory.hpp"
#include "network/java/JavaCreative.hpp"
#include "network/java/JavaWindows.hpp"
#include "network/java/JavaPlayState.hpp"

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <thread>

namespace {
    using namespace perlin::java;

    void Check(bool success, const char* message) {
        if (!success) {
            std::cerr << message << '\n';
            std::exit(1);
        }
    }

    std::string Base64(const Bytes& data) {
        std::string result(4 * ((data.size() + 2) / 3) + 1, '\0');
        const auto size = EVP_EncodeBlock(reinterpret_cast<unsigned char*>(result.data()), data.data(),
                                          static_cast<int>(data.size()));
        Check(size > 0, "fixture key encoding");
        result.resize(size);
        return result;
    }

    std::string PackArchive(const char* entry, std::string_view metadata) {
        mz_zip_archive zip{};
        Check(mz_zip_writer_init_heap(&zip, 0, 0), "open synthetic pack");
        Check(mz_zip_writer_add_mem(&zip, entry, metadata.data(), metadata.size(), MZ_DEFAULT_LEVEL),
              "write synthetic pack");

        void* data = nullptr;
        size_t length = 0;
        Check(mz_zip_writer_finalize_heap_archive(&zip, &data, &length), "finalize synthetic pack");
        mz_zip_writer_end(&zip);
        std::string archive(static_cast<const char*>(data), length);
        mz_free(data);
        return archive;
    }

    void TestAdvancementTree() {
        Writer packet;
        packet.Raw(Bytes{1, 1});
        packet.String("test:root");
        packet.Raw(Bytes{0, 1});
        packet.String(R"({"text":"Start"})");
        packet.String(R"({"text":"Get stone"})");
        Check(v763::WriteItem(packet, v763::ItemStack(v763::ItemId("minecraft:stone"), 1)),
              "advancement icon");
        packet.Var(1);
        packet.U32(2);
        packet.F32(1.25f);
        packet.F32(-0.5f);
        packet.Var(1);
        packet.String("stone");
        packet.Raw(Bytes{1, 1});
        packet.String("stone");
        packet.Raw(Bytes{0, 0, 1});
        packet.String("test:root");
        packet.Var(1);
        packet.String("stone");
        packet.U8(1);
        packet.U64(123);

        v763::PlayState play;
        std::vector<v763::AdvancementNotice> notices;
        Reader reset{packet.bytes};
        Check(play.ReadAdvancements(reset, &notices) && notices.empty(), "initial progress stays silent");
        packet.bytes[0] = 0;
        Reader update{packet.bytes};
        Check(play.ReadAdvancements(update, &notices) && notices.size() == 1 &&
                  notices[0].frame == v763::AdvancementFrame::Challenge && notices[0].title == "Start",
              "challenge completion notification");
        packet.bytes.pop_back();
        Reader partial{packet.bytes};
        Check(!play.ReadAdvancements(partial, &notices) && notices.size() == 1,
              "truncated progress stays silent");

        play.advancements["test:internal"].parent = "test:root";
        auto& child = play.advancements["test:child"];
        child.parent = "test:internal";
        child.title = "Next";
        child.icon = "minecraft:diamond";
        child.x = 63;
        child.y = 13;
        auto& hidden = play.advancements["test:hidden"];
        hidden.parent = "test:root";
        hidden.hidden = true;
        hidden.title = "Secret";
        play.advancements["test:second"].title = "Second";
        play.advancements["test:cycle"].parent = "test:cycle";
        auto tree = std::make_shared<v763::AdvancementTree>(play.BuildAdvancementTree());
        Check(tree->tabs.size() == 2 && tree->nodes.size() == 2 && tree->nodes[1].parent == 0 &&
                  tree->nodes[0].icon == "minecraft:stone" && tree->nodes[0].x == 35 &&
                  tree->nodes[0].y == -14,
              "display coordinates, hidden nodes and parent links");

        perlin::ui::AdvancementPanel panel;
        Check(panel.Update(tree, 320, 240, 0, 0, false, false, 0), "initial advancement scene");
        const auto scene = panel.Draw("Advancements", "Empty", "Done");
        const auto& nodes = scene.scene.nodes;
        const auto stone = std::ranges::find(nodes, "minecraft:stone;0", &perlin::ui::SceneNode::key);
        const auto diamond = std::ranges::find(nodes, "minecraft:diamond;0", &perlin::ui::SceneNode::key);
        Check(stone != nodes.end() && diamond != nodes.end() && diamond->x - stone->x == 28 &&
                  diamond->y - stone->y == 27,
              "draw a connected pair of item icons");
        Check(panel.Update(tree, 320, 240, diamond->x + 8, diamond->y + 8, false, false, 0),
              "hover changes the detail panel");
        play.advancementTab = "test:second";
        Check(play.BuildAdvancementTree().selected == 1 && play.BuildAdvancementTree().nodes.size() == 1,
              "switch to another root");
    }

    void TestCreativeShield() {
        Inventory inventory;
        inventory.hasOffhand = true;
        const int id = v763::ItemId("minecraft:shield");
        inventory.shieldId = v763::ItemStack(id, 1).id;
        const auto search = BuildCreativeTab(5, inventory.shieldId);
        const auto combat = BuildCreativeTab(8, inventory.shieldId);
        Check(search.back() == combat.back() && v763::SlotName(combat.back()) == "minecraft:shield",
              "creative shield follows the 763 registry");

        inventory.player[9] = combat.back();
        inventory.Transfer(9);
        Writer encoded;
        Check(Empty(inventory.player[9]) && v763::WriteItem(encoded, inventory.player[45]),
              "equip modern creative shield");
        Reader input{encoded.bytes};
        Check(input.U8() && input.Var() == unsigned(id) && input.U8() == 1 && input.U8() == 0 && input.ok &&
                  !input.Remaining(),
              "modern shield stack bytes");
    }

    void TestPackOffer() {
        using v763::PackResponse;
        using v763::PackStatus;

        const std::string url = "https://example.test:8443/assets.zip?x=1#test";
        Writer body;
        body.String(url);
        body.String(std::string(40, 'B'));
        body.U8(1);
        body.U8(1);
        body.String(R"({"text":"Required"})");

        Reader in{body.bytes};
        v763::PackOffer offer;
        Check(v763::ReadPackOffer(in, offer) && offer.url == url && offer.hash == std::string(40, 'b') &&
                  offer.required && ChatText(offer.prompt) == "Required",
              "required resource pack with prompt");

        body.bytes.pop_back();
        Reader partial{body.bytes};
        Check(!v763::ReadPackOffer(partial, offer), "truncated pack prompt");
        body.bytes.clear();
        body.String(url);
        body.String("invalid");
        body.U8(0);
        body.U8(0);
        Reader optional{body.bytes};
        Check(v763::ReadPackOffer(optional, offer) && offer.hash.empty() && offer.prompt.empty() &&
                  !offer.required,
              "invalid digest treated as absent");

        v763::PackUrl target;
        Check(v763::ParsePackUrl(url, target) && target.tls && target.host == "example.test" &&
                  target.path == "/assets.zip?x=1" && target.port == 8443,
              "pack target");
        Check(v763::ParsePackUrl("http://[::1]?p", target) && !target.tls && target.host == "::1" &&
                  target.path == "/?p" && target.port == 80,
              "IPv6 pack URL");
        Check(!v763::ParsePackUrl("level://world/archive", target) &&
                  !v763::ParsePackUrl("https://", target) &&
                  !v763::ParsePackUrl("http://example.test:65536/", target) &&
                  !v763::ParsePackUrl("https://example.test/\r\n", target),
              "invalid pack targets");

        Check(PackResponse(PackStatus::Loaded).bytes == Bytes{0} &&
                  PackResponse(PackStatus::Declined).bytes == Bytes{1} &&
                  PackResponse(PackStatus::Failed).bytes == Bytes{2} &&
                  PackResponse(PackStatus::Accepted).bytes == Bytes{3},
              "protocol 763 pack responses");

        const std::string metadata = R"({"pack":{"pack_format":15,"description":{"text":"Test"}}})";
        const auto valid = PackArchive("pack.mcmeta", metadata);
        Check(v763::ValidatePack(valid, v763::PackDigest(valid)) && v763::ValidatePack(valid, {}),
              "resource pack digest and metadata");
        Check(!v763::ValidatePack(valid, std::string(40, 'a')) && !v763::ValidatePack("bad", {}) &&
                  !v763::ValidatePack(PackArchive("sub/pack.mcmeta", metadata), {}) &&
                  !v763::ValidatePack(PackArchive("pack.mcmeta", "{}"), {}),
              "invalid pack archives");
    }

    void TestChatFilters() {
        using v763::ChatParameter;
        v763::ChatTypes types;
        types.emplace(9, v763::ChatType{"chat.type.text",
                                        {ChatParameter::Sender, ChatParameter::Content},
                                        perlin::json::Value::MakeObject()});
        types.emplace(10,
                      v763::ChatType{"chat.type.team.sent",
                                     {ChatParameter::Target, ChatParameter::Sender, ChatParameter::Content},
                                     perlin::json::Value::MakeObject()});

        struct Example {
            std::string text;
            Bytes mask;
            std::string output;
        };

        // Bit sets and masked text captured from the 1.20.1 filter implementation.
        const Example examples[] = {
            {"bonjour", {2, 1, 0, 0, 0, 0, 0, 0, 0, 0x16}, "b§8##§fj§8#§fur"},
            {"é🐟abc", {2, 1, 0, 0, 0, 0, 0, 0, 0, 0x16}, "é§8##§fa§8#§fc"},
            {std::string(63, 'x') + "abcdefgh",
             {0x2, 0x2, 0x80, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x21},
             std::string(63, 'x') + "§8##§fcdef§8#§fh"},
            {"plain", {2, 0}, "plain"},
            {"mots", {2, 1, 0, 0, 0, 0, 0, 0, 0, 15}, "§8####"},
            {"hidden", {1}, ""},
            {"plain", {0}, "replacement"},
        };

        for (const auto& example : examples) {
            Writer packet;
            packet.U8(1);
            packet.String(R"({"text":"replacement"})");
            packet.Raw(example.mask);
            packet.Var(9);
            packet.String(R"({"text":"Alice"})");
            packet.U8(0);

            Reader in{packet.bytes};
            RichChat line;
            line.signature = Bytes(256, 42);
            bool visible = false;
            Check(v763::ReadChatLine(in, types, example.text, line, visible), "chat filter payload");
            Check(visible == !example.output.empty() && line.signature == Bytes(256, 42),
                  "visibility and signature preserved");
            Check(line.text == (visible ? "<Alice> " + example.output : ""), "mask on original UTF-16 units");
        }

        Writer team;
        team.String(R"({"text":"hello","clickEvent":{"action":"suggest_command","value":"/hi"}})");
        team.Var(10);
        team.String(R"("Alice")");
        team.U8(1);
        team.String(R"("Blue")");
        Reader disguised{team.bytes};
        RichChat line;
        bool visible = false;
        Check(v763::ReadChatLine(disguised, types, std::nullopt, line, visible) && visible &&
                  line.text == "-> Blue <Alice> hello" && line.actions.size() == 1 &&
                  line.actions[0].begin == line.text.find("hello") && line.actions[0].end == line.text.size(),
              "team message preserves action offsets after decoration");

        const Bytes truncated{0, 2, 2, 0, 0};
        Reader broken{truncated};
        Check(!v763::ReadChatLine(broken, types, "text", line, visible), "truncated filter mask");
    }

    void TestSignedChat() {
        Check(OutgoingChat(std::string(257, 'x'), 256)->size() == 256, "modern chat length");
        v763::ChatMessage message;
        for (size_t i = 0; i < 16; ++i) {
            message.sender[i] = i;
            message.session[i] = 16 + i;
        }

        message.session[6] = 0x46;
        message.session[8] = 0x98;
        message.index = 7;
        message.salt = 42;
        message.timestamp = 12345678;
        message.text = "H\xc3\xa9";

        // Captured at the SignatureUpdater boundary in the official 1.20.1 client.
        const Bytes expected{0x0,  0x0,  0x0,  0x1,  0x0,  0x1,  0x2,  0x3,  0x4,  0x5,  0x6,  0x7,
                             0x8,  0x9,  0xa,  0xb,  0xc,  0xd,  0xe,  0xf,  0x10, 0x11, 0x12, 0x13,
                             0x14, 0x15, 0x46, 0x17, 0x98, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f,
                             0x0,  0x0,  0x0,  0x7,  0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x2a,
                             0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x30, 0x39, 0x0,  0x0,  0x0,  0x3,
                             0x48, 0xc3, 0xa9, 0x0,  0x0,  0x0,  0x0};
        Check(v763::SignedContent(message) == expected, "signed UTF-8 chat content");

        std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)> generator(
            EVP_PKEY_CTX_new_id(EVP_PKEY_RSA, nullptr), EVP_PKEY_CTX_free);
        EVP_PKEY* generated = nullptr;
        Check(generator && EVP_PKEY_keygen_init(generator.get()) > 0 &&
                  EVP_PKEY_CTX_set_rsa_keygen_bits(generator.get(), 2048) > 0 &&
                  EVP_PKEY_keygen(generator.get(), &generated) > 0,
              "ephemeral chat key");

        std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key(generated, EVP_PKEY_free);
        const auto publicSize = i2d_PUBKEY(key.get(), nullptr);
        const auto privateSize = i2d_PrivateKey(key.get(), nullptr);
        Check(publicSize > 0 && privateSize > 0, "key lengths");

        Bytes publicKey(publicSize);
        Bytes privateKey(privateSize);
        auto* output = publicKey.data();
        Check(i2d_PUBKEY(key.get(), &output) == publicSize, "public key");
        output = privateKey.data();
        Check(i2d_PrivateKey(key.get(), &output) == privateSize, "private key");

        const std::string profile = "00010203-0405-0607-0809-0a0b0c0d0e0f";
        const std::string certificate =
            R"({"keyPair":{"publicKey":")" + Base64(publicKey) +
            R"(","privateKey":"-----BEGIN RSA PRIVATE KEY-----\n)" + Base64(privateKey) +
            R"(\n-----END RSA PRIVATE KEY-----"},"expiresAt":"2030-01-01T00:00:00.123Z","publicKeySignatureV2":"AQID"})";

        v763::ChatSigner signer;
        Writer session;
        constexpr int64_t expiry = 1893456000123;
        Check(signer.Load(profile, certificate), "read ephemeral chat certificate");
        Check(!signer.Announce(profile, expiry, session), "reject expired key");
        Check(!signer.Announce("10010203-0405-0607-0809-0a0b0c0d0e0f", 0, session), "profile mismatch");
        Check(signer.Announce(profile, 0, session), "chat session announcement");

        Reader announcement{session.bytes};
        announcement.Raw(16);
        Check(announcement.U64() == expiry && std::ranges::equal(announcement.Array(4096), publicKey) &&
                  std::ranges::equal(announcement.Array(4096), Bytes{1, 2, 3}) && !announcement.Remaining(),
              "session key and expiry");

        Bytes signature;
        Check(signer.Sign(message, signature) && message.index == 0 &&
                  v763::VerifyChat(message, signature, publicKey),
              "first signed message");
        message.seen.push_back(signature);
        Check(!v763::VerifyChat(message, signature, publicKey), "altered history");
        Check(signer.Sign(message, signature) && message.index == 1 &&
                  v763::VerifyChat(message, signature, publicKey),
              "chained message");
        message.text += "!";
        Check(!v763::VerifyChat(message, signature, publicKey), "altered content");
        message.timestamp = expiry;
        Check(!signer.Sign(message, signature), "expiry during play");

        v763::ChatHistory history;
        history.Remember(message.seen, signature);
        const Bytes ids{1, 2};
        Reader cache{ids};
        Check(history.Unpack(cache) == signature && history.Unpack(cache) == message.seen.front(),
              "signature cache ordering");
        history.Track(signature, true);
        Writer offset;
        history.WriteOffset(offset);
        history.CommitOffset();
        history.Ignore(signature);
        Check(history.Seen().empty(), "delete pending signature after standalone acknowledgement");
    }

    void TestEntityMetadata() {
        std::vector<Metadata> fields;
        const Bytes player{6, 20, 5, 8, 0, 3, 17, 0, 127, 255};
        Reader pose{player};
        Check(v763::MetadataFields(pose, fields, "minecraft:player") && fields.size() == 3 &&
                  fields[0].type == 20 && fields[0].integer == 5 && fields[1].index == 8 &&
                  fields[2].index == 10 && fields[2].integer == 127,
              "player pose, active hand and skin layers");

        fields.clear();
        const Bytes boat{11, 1, 8, 12, 8, 1, 13, 8, 0, 5, 8, 1, 255};
        Reader vehicle{boat};
        Check(v763::MetadataFields(vehicle, fields, "minecraft:chest_boat") && fields.size() == 4 &&
                  fields[0].integer == 8 && fields[1].integer == 1 && fields[2].integer == 0 &&
                  fields[3].index == 5 && fields[3].type == 8 && fields[3].integer == 1,
              "bamboo chest raft, paddles and disabled gravity");

        fields.clear();
        Reader unrelated{boat};
        Check(v763::MetadataFields(unrelated, fields, "minecraft:minecart") && fields.empty(),
              "metadata with the same index on a different entity");

        const Bytes rocket{9, 19, 43, 255};
        Reader attachment{rocket};
        Check(v763::MetadataFields(attachment, fields, "minecraft:firework_rocket") && fields.size() == 1 &&
                  fields.front().integer == 42,
              "optional firework attachment");
    }

    void TestAttackCooldown() {
        v763::AttackCooldown cooldown;
        Slot held;
        held.id = 276;
        held.count = 1;
        cooldown.Tick(held);
        held.damage = 10;
        held.encoded = {1, 2, 3};
        cooldown.Tick(held);
        Check(cooldown.ticks == 1, "durability changes preserve attack charge");

        held.id = 35;
        held.damage = 0;
        cooldown.Tick(held);
        Check(cooldown.ticks == 0, "changing item resets attack charge");
        held.count = 2;
        cooldown.Tick(held);
        Check(cooldown.ticks == 1, "stack count preserves attack charge");
        held.damage = 1;
        cooldown.Tick(held);
        Check(cooldown.ticks == 0, "different wool colours are distinct items");
    }

    void TestRecipeBook() {
        Writer packet;
        packet.Var(1);
        packet.String("minecraft:crafting_shapeless");
        packet.String("test:mix");
        packet.String("");
        packet.Var(0);
        packet.Var(2);
        packet.Var(2);
        packet.Raw(Bytes{1, 1, 1, 0, 1, 2, 1, 0});
        packet.Var(1);
        packet.Raw(Bytes{1, 1, 1, 0});
        packet.Raw(Bytes{1, 1, 3, 0});

        v763::RecipeBook book;
        Reader input{packet.bytes};
        Check(book.Replace(input) && book.recipes.size() == 1, "shapeless recipe");
        const auto& recipe = book.recipes.front();
        Check(recipe.Fits(2) && !recipe.Fits(1) && recipe.result.count == 3, "recipe grid and output");
        Check(recipe.Craftable(recipe.ingredients.front()), "reassign flexible ingredient");
        Check(!recipe.Craftable(recipe.ingredients.back()), "do not reuse one item twice");

        const auto preview = recipe.Preview(2, 1);
        Check(preview[0] == recipe.result && preview[1] == recipe.ingredients.front().back() &&
                  preview[2] == recipe.ingredients.back().front() && Empty(preview[3]),
              "shapeless preview cycles alternatives");
        auto shaped = recipe;
        shaped.type = "minecraft:crafting_shaped";
        shaped.width = 1;
        shaped.height = 2;
        const auto table = shaped.Preview(3, 0);
        Check(Empty(table[1]) && !Empty(table[2]) && Empty(table[3]) && !Empty(table[5]),
              "narrow recipe centred on workbench");

        packet.bytes.pop_back();
        Reader partial{packet.bytes};
        Check(!book.Replace(partial) && book.recipes.front().id == "test:mix", "atomic recipe replacement");

        Writer unlock;
        unlock.Var(0);
        unlock.Raw(Bytes(8));
        unlock.Var(1);
        unlock.String("test:mix");
        unlock.Var(1);
        unlock.String("test:mix");
        Reader init{unlock.bytes};
        Check(book.Update(init) && book.highlighted.contains("test:mix") &&
                  book.unlocked.contains("test:mix"),
              "recipe book init");
        unlock.bytes.front() = 2;
        unlock.bytes.resize(19);
        Reader remove{unlock.bytes};
        Check(book.Update(remove) && book.unlocked.empty() && book.highlighted.empty(), "recipe removal");
    }

    void TestPlayData() {
        Writer tree;
        tree.Raw(Bytes{3, 0, 1, 1, 1, 1, 2});
        tree.String("say");
        tree.Raw(Bytes{6, 0});
        tree.String("message");
        tree.Var(18);
        tree.Var(0);
        Reader commands{tree.bytes};
        v763::PlayState play;
        Check(play.commands.Read(commands), "command graph");
        const auto [name, argument] = play.commands.SignedArgument("say hello world");
        Check(name == "message" && argument == "hello world", "sign original message argument");
        Check(play.commands.SignedArgument("missing arg").first.empty(), "unknown command");

        Writer tags;
        tags.Var(1);
        tags.String("minecraft:block");
        tags.Var(1);
        tags.String("test:stone");
        tags.Raw(Bytes{1, 1});
        Reader registry{tags.bytes};
        Check(play.ReadTags(registry) && play.tags.at("minecraft:block").at("test:stone").front() == 1,
              "block tag contents");

        const Bytes stats{1, 0, 1, 7};
        Reader statistics{stats};
        std::map<std::string, int32_t> changes;
        Check(v763::ReadStatistics(statistics, changes) && changes["mined.stone"] == 7, "mining statistic");

        Writer packet;
        packet.Raw(Bytes{1, 1});
        packet.String("test:goal");
        packet.Raw(Bytes{0, 0, 1});
        packet.String("stone");
        packet.Raw(Bytes{1, 1});
        packet.String("stone");
        packet.U8(0);  // Telemetry disabled.
        packet.Var(0); // No removed advancements.
        packet.Var(1);
        packet.String("test:goal");
        packet.Raw(Bytes{1});
        packet.String("stone");
        packet.U8(1);
        packet.U64(123);
        Reader advancements{packet.bytes};
        Check(play.ReadAdvancements(advancements) && play.advancements.at("test:goal").Complete(),
              "advancement criterion");

        Writer tabs;
        Check(!play.WriteAdvancementTab(tabs, true) && tabs.bytes.empty(), "skip roots without display");
        auto& root = play.advancements.at("test:goal");
        root.title = "Goal";
        root.requirements.push_back({"apple", "pear"});
        Check(!root.Complete() && root.CompletedGroups() == 1, "partial advancement");
        root.progress.emplace("pear", 123);
        Check(root.Complete() && root.CompletedGroups() == 2, "alternative advancement criterion");

        play.advancementTab = "test:removed";
        Check(play.WriteAdvancementTab(tabs, true), "fallback root tab");
        Reader opened{tabs.bytes};
        Check(opened.Var() == 0 && opened.String() == "test:goal" && !opened.Remaining(), "open tab packet");
        Writer closed;
        Check(play.WriteAdvancementTab(closed, false) && closed.bytes == Bytes{1}, "close tab packet");

        const Bytes samples{6, 0, 3, 0, 0, 4, 0};
        Reader biomes{samples};
        std::vector<std::array<uint16_t, 64>> sections;
        Check(v763::BiomeSections(biomes, 2, sections) && sections[0].back() == 3 && sections[1].front() == 4,
              "biome-only column");
    }

    void TestParticles() {
        Writer packet;
        packet.Var(14);
        packet.U8(1);
        packet.F64(-1.25);
        packet.F64(70);
        packet.F64(0.5);
        packet.Raw(Bytes(16));
        packet.U32(5);
        const auto header = packet.bytes.size();
        packet.F32(1);
        packet.F32(0.5f);
        packet.F32(0);
        packet.F32(2);
        Reader dust{packet.bytes};
        ParticleBurst burst;
        uint32_t block = 0;
        Check(v763::ReadParticle(dust, burst, block) && !dust.Remaining() && burst.id == 30 &&
                  burst.longDistance && burst.position[0] == -1.25f && burst.count == 5 && burst.tint &&
                  (*burst.tint)[1] == 0.5f && burst.scale == 2,
              "colored dust");

        packet.bytes[0] = 15;
        packet.F32(0);
        packet.F32(0.25f);
        packet.F32(1);
        Reader transition{packet.bytes};
        Check(v763::ReadParticle(transition, burst, block) && !transition.Remaining() && burst.endTint &&
                  (*burst.endTint)[1] == 0.25f && (*burst.endTint)[2] == 1,
              "dust transition");

        packet.bytes.pop_back();
        Reader shortColour{packet.bytes};
        Check(!v763::ReadParticle(shortColour, burst, block), "truncated end colour");

        packet.bytes.resize(header);
        packet.bytes[0] = 2;
        packet.Var(1);
        Reader terrain{packet.bytes};
        Check(v763::ReadParticle(terrain, burst, block) && burst.IsBlock() && block == 1 && !burst.tint,
              "block particles");

        const Bytes fields{8, 17, 2, 1, 0, 0, 32, 255};
        Reader metadata{fields};
        std::vector<Metadata> values;
        Check(v763::MetadataFields(metadata, values) && values.size() == 1 && values.front().integer == 32 &&
                  !metadata.Remaining(),
              "particle followed by entity flags");

        packet.bytes[0] = 41;
        Reader truncated{packet.bytes};
        Check(!v763::ReadParticle(truncated, burst, block), "truncated vibration target");

        packet.bytes.resize(header);
        packet.String("minecraft:block");
        packet.U64(v763::Position(-1, -60, 38));
        packet.Var(19);
        Reader signal{packet.bytes};
        Check(v763::ReadParticle(signal, burst, block) && !signal.Remaining() && burst.vibration &&
                  burst.vibration->position == std::array{-0.5, -59.5, 38.5} && burst.vibration->ticks == 19,
              "vibration block centre");

        packet.bytes.resize(header);
        packet.String("minecraft:entity");
        packet.Var(514);
        packet.F32(1.25f);
        packet.Var(9);
        Reader moving{packet.bytes};
        Check(v763::ReadParticle(moving, burst, block) && !moving.Remaining() && burst.vibration &&
                  burst.vibration->entity == 514 && burst.vibration->offset == 1.25f &&
                  burst.vibration->ticks == 9,
              "vibration entity target");

        packet.bytes.resize(header);
        packet.bytes[0] = 31;
        packet.F32(-0.75f);
        Reader charge{packet.bytes};
        Check(v763::ReadParticle(charge, burst, block) && burst.sprite == ParticleSprite::SculkCharge &&
                  burst.roll == -0.75f && !charge.Remaining() && !burst.vibration,
              "sculk charge roll");
        packet.bytes.resize(header);
        packet.U32(0x7fc00000);
        Reader invalidRoll{packet.bytes};
        Check(!v763::ReadParticle(invalidRoll, burst, block), "reject nonfinite particle roll");

        packet.bytes.resize(header);
        packet.bytes[0] = 93;
        packet.Var(257);
        Reader shriek{packet.bytes};
        Check(v763::ReadParticle(shriek, burst, block) && burst.sprite == ParticleSprite::Shriek &&
                  burst.delay == 257 && !shriek.Remaining(),
              "shriek delay uses VarInt");
        packet.bytes.pop_back();
        Reader shortDelay{packet.bytes};
        Check(!v763::ReadParticle(shortDelay, burst, block), "incomplete shriek delay");

        packet.bytes.resize(header);
        for (const auto& [id, sprite] :
             {std::pair{24, ParticleSprite::SonicBoom}, std::pair{30, ParticleSprite::SculkSoul},
              std::pair{32, ParticleSprite::SculkPop}, std::pair{55, ParticleSprite::Sweep}}) {
            packet.bytes[0] = id;
            Reader payload{packet.bytes};
            Check(v763::ReadParticle(payload, burst, block) && burst.sprite == sprite && !burst.delay &&
                      !payload.Remaining(),
                  "dedicated particle with no options");
        }
    }

    void TestBoatPackets() {
        Writer paddles;
        v763::WritePaddles(paddles, {true, false});
        Check(paddles.bytes == Bytes{1, 0}, "independent paddle flags");

        Writer position;
        v763::WriteVehicle(position, {{1.25, -2.5, 10.0}, 12.25f, 0.f});
        const Bytes expected{0x3f, 0xf4, 0, 0, 0, 0, 0, 0, 0xc0, 0x04, 0, 0, 0, 0, 0, 0,
                             0x40, 0x24, 0, 0, 0, 0, 0, 0, 0x41, 0x44, 0, 0, 0, 0, 0, 0};
        Check(position.bytes == expected, "vehicle position and rotation from the 1.20.1 serializer");
    }

    void TestMovement() {
        MovementEncoder encoder;
        PositionLook pose;
        Writer packet;

        for (int i = 1; i < 20; ++i)
            Check(!v763::Movement(encoder, pose, false, false, packet), "idle tick");

        Check(v763::Movement(encoder, pose, false, false, packet) == 0x14, "twentieth tick");
        Check(packet.bytes == Bytes(25), "stationary position bytes");

        packet.bytes.clear();
        pose.position[0] = 0.0002;
        Check(!v763::Movement(encoder, pose, false, false, packet), "threshold equality");

        pose.position[0] = 0.00021;
        pose.yaw = 90;
        Check(v763::Movement(encoder, pose, true, false, packet) == 0x15, "position and look");

        // Captured from the 1.20.1 client serializer for this exact pose.
        const Bytes expected{0x3f, 0x2b, 0x86, 0x6e, 0x43, 0xaa, 0x79, 0xbc, 0,    0, 0, 0, 0, 0, 0, 0, 0,
                             0,    0,    0,    0,    0,    0,    0,    0x42, 0xb4, 0, 0, 0, 0, 0, 0, 1};
        Check(packet.bytes == expected, "position and look bytes");

        Writer beforeUse;
        v763::WritePlayerPose(beforeUse, pose, true);
        Check(beforeUse.bytes == expected, "unconditional position and look before item use");

        packet.bytes.clear();
        Check(v763::Movement(encoder, pose, false, true, packet) == 0x17, "ground transition");
        Check(packet.bytes == Bytes{0}, "ground transition bytes");
    }

    void TestRegistry() {
        Writer packet;
        auto name = [&](std::string_view text) {
            packet.U16(text.size());
            packet.bytes.insert(packet.bytes.end(), text.begin(), text.end());
        };

        auto registry = [&](std::string_view key, std::string_view entry) {
            packet.U8(10);
            name(key);
            packet.U8(9);
            name("value");
            packet.U8(10);
            packet.U32(1);
            packet.U8(8);
            name("name");
            name(entry);
        };

        packet.Raw(Bytes{10, 0, 0});
        registry("minecraft:dimension_type", "minecraft:overworld");
        packet.U8(10);
        name("element");
        packet.U8(3);
        name("min_y");
        packet.U32(uint32_t(-64));
        packet.U8(3);
        name("height");
        packet.U32(384);
        packet.U8(1);
        name("has_skylight");
        packet.U8(1);
        packet.Raw(Bytes{0, 0, 0});

        registry("minecraft:worldgen/biome", "minecraft:forest");
        packet.U8(3);
        name("id");
        packet.U32(9);
        packet.Raw(Bytes{0, 0});

        registry("minecraft:trim_material", "example:pink");
        packet.U8(10);
        name("element");
        packet.U8(8);
        name("ingredient");
        name("minecraft:redstone");
        packet.Raw(Bytes{0, 0, 0});

        registry("minecraft:trim_pattern", "example:lines");
        packet.U8(10);
        name("element");
        packet.U8(8);
        name("template_item");
        name("minecraft:coast_armor_trim_smithing_template");
        packet.Raw(Bytes{0, 0, 0});

        registry("minecraft:chat_type", "minecraft:msg_command_outgoing");
        packet.U8(3);
        name("id");
        packet.U32(42);
        packet.U8(10);
        name("element");
        packet.U8(10);
        name("chat");
        packet.U8(8);
        name("translation_key");
        name("commands.message.display.outgoing");
        packet.U8(9);
        name("parameters");
        packet.U8(8);
        packet.U32(2);
        name("target");
        name("content");
        packet.U8(10);
        name("style");
        packet.U8(8);
        name("color");
        name("gray");
        packet.U8(1);
        name("italic");
        packet.U8(1);
        packet.Raw(Bytes{0, 0, 0, 0, 0, 0});

        Reader in{packet.bytes};
        v763::Dimensions dimensions;
        v763::Biomes biomes;
        v763::ChatTypes types;
        v763::TrimRegistry trims;
        Check(v763::Registry(in, dimensions, biomes, types, &trims) && !in.Remaining(), "registry payload");
        Check(trims.patterns.at("minecraft:coast_armor_trim_smithing_template") == "example:lines" &&
                  trims.materials.at("minecraft:redstone") == "example:pink",
              "server-defined trim entries");

        const auto& overworld = dimensions.at("minecraft:overworld");
        Check(overworld.bottom == -4 && overworld.sections == 24 && overworld.sky, "dimension limits");
        Check(biomes.at(9) == "minecraft:forest", "dynamic biome ID");

        Writer whisper;
        whisper.String(R"({"text":"hello"})");
        whisper.Var(42);
        whisper.String(R"({"text":"Alice"})");
        whisper.U8(1);
        whisper.String(R"({"text":"Bob"})");

        Reader chat{whisper.bytes};
        RichChat line;
        bool visible = false;
        Check(v763::ReadChatLine(chat, types, std::nullopt, line, visible) && visible &&
                  line.text == "§7§oYou whisper to Bob: hello",
              "registry selects target name, argument order and style");
    }

    void WriteNbtString(Writer& out, std::string_view text) {
        out.U16(text.size());
        out.bytes.insert(out.bytes.end(), text.begin(), text.end());
    }

    void WriteFace(Writer& out, std::string_view face, const std::string& text) {
        out.U8(10);
        WriteNbtString(out, face);
        out.U8(9);
        WriteNbtString(out, "messages");
        out.U8(8);
        out.U32(1);
        WriteNbtString(out, TextComponentJson(text));
        out.U8(0);
    }

    void TestSections() {
        Writer data;
        data.U16(1);
        data.U8(5);
        data.Var(2);
        data.Var(0);
        data.Var(1);
        data.Var(342);
        for (int i = 0; i < 342; ++i)
            data.U64(i == 1 ? 1 : 0);

        data.U8(0);
        data.Var(4);
        data.Var(0);

        Writer column;
        column.Raw(Bytes{10, 0, 0, 0});
        column.Array(data.bytes);
        column.Var(0);

        Reader in{column.bytes};
        std::vector<v763::Section> sections;
        std::vector<v763::BlockEntityUpdate> updates;
        Check(v763::Sections(in, 1, sections, updates), "padded palette");
        Check(sections[0].cells[12] == 1 && sections[0].cells[11] == 0, "long boundary");
        Check(sections[0].biomes[63] == 4, "uniform biome");

        column.bytes.pop_back();
        Reader shortPacket{column.bytes};
        Check(!v763::Sections(shortPacket, 1, sections, updates), "missing block entity count");

        column.Var(1);
        column.U8(0x5c);
        column.U16(uint16_t(-63));
        column.Var(7);
        column.Raw(Bytes{10, 0, 0});
        WriteFace(column, "front_text", "North");
        WriteFace(column, "back_text", "South");
        column.U8(0);

        Reader withSign{column.bytes};
        Check(v763::Sections(withSign, 1, sections, updates) && updates.size() == 1, "sign in chunk");
        const auto& sign = updates.front();
        Check(sign.x == 5 && sign.z == 12 && sign.y == -63, "local sign coordinates");
        Check(sign.data.Find("FrontText")->Find("Text")->string == "North", "sign front");
        Check(sign.data.Find("BackText")->Find("Text")->string == "South", "sign back");

        Writer padded;
        padded.Raw(Bytes{10, 0, 0, 0});
        data.Raw(Bytes(15, 0));
        padded.Array(data.bytes);
        padded.Var(0);

        Writer light;
        light.Var(1);
        light.U64(2);
        light.Raw(Bytes{0, 0, 0, 1});
        light.Array(Bytes(2048, 0x3e));
        light.Var(0);

        v763::Light update;
        Reader input{light.bytes};
        Check(update.Read(input, 24), "sky mask");
        Check(Nibble(update.data[0][1], 0) == 14 && Nibble(update.data[0][1], 1) == 3, "sky nibbles");

        padded.Raw(light.bytes);
        Reader paddedColumn{padded.bytes};
        Check(v763::Sections(paddedColumn, 1, sections, updates), "vanilla section array padding");
        Check(sections[0].cells[12] == 1 && sections[0].biomes[63] == 4 && updates.empty(),
              "padded sections preserve block, biome and block entity alignment");
        Check(update.Read(paddedColumn, 1) && Nibble(update.data[0][1], 0) == 14,
              "light follows the declared section array");

        padded.bytes.pop_back();
        Reader truncatedLight{padded.bytes};
        Check(v763::Sections(truncatedLight, 1, sections, updates) && !update.Read(truncatedLight, 1),
              "padding does not hide truncated lighting");

        constexpr uint16_t lava = 96;
        Check(v763::BlockName(lava) == "minecraft:lava", "lava state in protocol 763");
        Writer floodedSection;
        floodedSection.U16(8192);
        floodedSection.U8(0);
        floodedSection.Var(lava);
        floodedSection.Var(0);
        floodedSection.U8(0);
        floodedSection.Var(4);
        floodedSection.Var(0);

        Writer floodedColumn;
        floodedColumn.Raw(Bytes{10, 0, 0, 0});
        floodedColumn.Array(floodedSection.bytes);
        floodedColumn.Var(0);

        Reader flooded{floodedColumn.bytes};
        Check(v763::Sections(flooded, 1, sections, updates) && std::ranges::all_of(sections[0].cells,
                                                                                   [lava](auto state) {
                                                                                       return state == lava;
                                                                                   }),
              "non-empty blocks and fluids both contribute to the section count");
    }

    void TestSlabPlacement() {
        size_t families = 0;
        for (int id = 1; id < 1255; ++id) {
            const auto name = v763::ItemName(id);
            if (!name.ends_with("_slab"))
                continue;

            ++families;
            const auto item = v763::ItemStack(id, 1);
            const auto placed = v763::PlaceSlab(name, 1, 0, 1, 1.0, false);
            Check(item.id > 0 && placed && v763::BlockName(placed->state) == name,
                  "slab placement preserves material");
            const auto result = v763::PlaceSlab(name, placed->state, 0, 1, 0.5, false);
            Check(result && result->atClick && v763::BlockName(result->state) == name &&
                      v763::Properties(result->state)->full,
                  "each matching pair produces a full slab");
        }
        Check(families == 57, "all slab items from the 1.20.1 registry");

        const auto oak = "minecraft:oak_slab";
        const auto side = v763::PlaceSlab(oak, 1, 0, 3, 0.5, false);
        Check(side && !side->atClick && side->state == 11024, "slab midpoint belongs to lower half");

        const auto above = v763::PlaceSlab(oak, 1, 0, 3, 0.500000001, false);
        Check(above && above->state == 11022, "slab placement retains double hit precision");
        const auto submerged = v763::PlaceSlab(oak, 1, 80, 1, 1, false);
        Check(submerged && submerged->state == 11023, "bottom slab keeps source water");
        const auto flowing = v763::PlaceSlab(oak, 1, 81, 0, 0, false);
        Check(flowing && flowing->state == 11022, "top slab displaces flowing water");

        const auto merged = v763::PlaceSlab(oak, 11023, UINT16_MAX, 1, 0.5, false);
        Check(merged && merged->atClick && merged->state == 11026,
              "merge clears water before acknowledgement");
        const auto beside = v763::PlaceSlab(oak, 11024, 0, 2, 0.5, false);
        Check(beside && !beside->atClick && beside->state == 11024, "lower hit beside a lower slab");
        const auto sideMerge = v763::PlaceSlab(oak, 11021, 0, 4, 0.5, false);
        Check(sideMerge && sideMerge->atClick && sideMerge->state == 11026, "lower side merges top slab");

        const auto cherry = v763::PlaceSlab("minecraft:cherry_slab", 1, 11054, 2, 0.3, false);
        Check(cherry && !cherry->atClick && cherry->state == 11056, "adjacent modern slab becomes double");
        Check(!v763::PlaceSlab(oak, 1, 11054, 2, 0.3, false), "different wood cannot merge");
        Check(!v763::PlaceSlab(oak, 1, UINT16_MAX, 4, 0.1, false), "unloaded adjacent state");
        Check(!v763::PlaceSlab(oak, 1, 11026, 4, 0.1, false), "no third slab");
        Check(!v763::PlaceSlab("minecraft:stone", 1, 0, 0, 0, false), "non-slab item");

        const auto* wet = v763::Properties(11023);
        const auto* dry = v763::Properties(11026);
        Check(wet && wet->fluid == 1 && dry && dry->fluid == 0, "prediction changes fluid contact");
        const auto lower = v763::Boxes(wet->collision);
        const auto full = v763::Boxes(dry->collision);
        Check(lower.size() == 1 && lower.front()[4] == 0.5 && full.size() == 1 && full.front()[4] == 1,
              "predicted slab merge changes collision height");
    }

    void TestPrediction() {
        v763::BlockPredictions pending;
        const v763::BlockLocation first{-1, -64, 1};
        const v763::BlockLocation second{1, 260, 3};
        const std::array<double, 3> origin{-1.75, -63.125, 1.5};
        const std::array<double, 3> later{2.25, 260.5, 3.75};
        pending.Predict(first, 1, {12, 16}, origin);
        pending.Predict(first, 2, {0, 0}, later);
        pending.Predict(second, 3, {0, 0}, later);
        Check(pending.Acknowledge(1).empty(), "newer prediction retained");

        const auto restored = pending.Acknowledge(2);
        Check(restored.size() == 1 && restored.front().block.local == 12, "restore original state");
        Check(restored.front().position == first && restored.front().playerPosition == origin,
              "repeated actions keep the initial player position");
        Check(!pending.Update(first, {}), "released position");
        Check(pending.Update(second, {23, 48, 2874}), "defer server correction");

        const auto corrected = pending.Acknowledge(3);
        Check(corrected.size() == 1 && corrected.front().block.raw == 48, "apply server correction");

        Check(corrected.front().block.wireState == 2874, "keep server collision state until acknowledgement");

        Check(corrected.front().position == second && corrected.front().playerPosition == later,
              "server update preserves the second block's own rollback position");

        pending.Predict(first, 4, {12, 16}, later);
        pending.Forget(-1, 0);
        Check(pending.Acknowledge(4).empty(), "discard prediction in unloaded chunk");
    }

    void TestMapAndCompletion() {
        Check(v763::MapPixel(0) == 0 && v763::MapPixel(248) == 0, "transparent map colors");
        Check(v763::MapPixel(6) == 0xff7fb238 && v763::MapPixel(18) == 0xffff0000, "ARGB channel order");
        Check(v763::MapPixel(144) == 0xff937c71 && v763::MapPixel(246) == 0xff7fa796, "extended map palette");

        const Bytes map{2, 1, 0, 1, 1, 4, 0xfe, 2, 8, 0, 2, 1, 4, 3, 2, 1, 2};
        Reader data{map};
        MapPatch patch;
        bool icons = false;
        Check(v763::ReadMap(data, patch, icons) && icons, "map with decorations");
        Check(patch.icons.size() == 1 && patch.icons.front().x == -2, "map signed coordinate");
        Check(patch.pixels == Bytes{1, 2} && patch.x == 4 && patch.y == 3, "map patch");

        Writer suggestions;
        suggestions.Var(1);
        suggestions.Var(2);
        suggestions.Var(1);
        suggestions.String("help");
        suggestions.U8(0);

        std::vector<std::string> values;
        Reader input{suggestions.bytes};
        Check(v763::ReadSuggestions(input, "/he", values), "command suggestions");
        Check(values.size() == 1 && values.front() == "/help", "command prefix preserved");
    }

    void TestScreens() {
        Writer packet;
        packet.Var(1);
        Check(v763::WriteItem(packet, MakeStack(1, 10, 0)), "merchant input");
        Check(v763::WriteItem(packet, MakeStack(4, 1, 0)), "merchant output");
        packet.U8(0);
        packet.U8(0);
        packet.U32(1);
        packet.U32(8);
        packet.U32(0);
        packet.U32(uint32_t(-2));
        packet.F32(0.25f);
        packet.U32(2);
        packet.Var(1);
        packet.Var(0);
        packet.U8(1);
        packet.U8(1);

        std::vector<Trade> offers;
        Reader input{packet.bytes};
        Check(v763::ReadOffers(input, offers) && offers.size() == 1, "merchant offers");
        Check(offers[0].buy.count == 13 && !offers[0].hasSecond, "demand and special price");

        Writer sign;
        Check(v763::WriteSign(sign, 1, -64, 3, false, "A\nB"), "back of sign");
        Reader lines{sign.bytes};
        Check(lines.U64() == v763::Position(1, -64, 3) && lines.U8() == 0, "back face");
        Check(lines.String() == "A" && lines.String() == "B", "sign text");
        Check(lines.String().empty() && lines.String().empty() && lines.ok && !lines.Remaining(),
              "four lines");
    }

    void TestItemUse() {
        using v763::UseDuration;
        using v763::UseInAir;
        using v763::UseResult;

        for (int id = 0; id < 1255; ++id) {
            const auto* entry = v763::ItemProperties(id);
            Check(entry && v763::ItemId(v763::ItemName(id)) == id, "item registry round trip");
            Check(!entry->alwaysEdible || entry->edible, "food property consistency");
        }

        Check(UseDuration("minecraft:brush", {}) == 200, "brush use duration");
        Check(UseInAir("minecraft:brush", {}, {}) == UseResult::Pass, "brush needs a block");
        for (int tick = 1; tick <= 200; ++tick) {
            const auto sound = v763::BrushSound("minecraft:suspicious_sand", tick - 1);
            Check((tick % 10 == 5) ? sound == "item.brush.brushing.sand" : sound.empty(), "brush rhythm");
        }

        Check(v763::BrushSound("minecraft:suspicious_gravel", 4) == "item.brush.brushing.gravel",
              "gravel brush sound");
        Check(v763::BrushSound("minecraft:stone", 14) == "item.brush.brushing.generic", "generic brush");
        Check(UseDuration("minecraft:goat_horn", {}) == 140, "horn use and cooldown");
        Check(UseInAir("minecraft:goat_horn", {}, {}) == UseResult::Start, "start playing the horn");
        v763::Tags horns;
        horns["minecraft:instrument"]["minecraft:goat_horns"] = {4, 1, 0};
        Check(v763::HornInstrument("", horns) == 4, "first instrument from server tag");
        Check(v763::HornInstrument("sing_goat_horn", horns) == 1, "explicit instrument overrides tag");
        auto horn = Nbt::MakeCompound();
        horn.Set("instrument", Nbt::MakeString("minecraft:dream_goat_horn"));
        const auto hornStack = EncodeSlot(4096 + v763::ItemId("minecraft:goat_horn"), 1, 0, &horn);
        Check(v763::HornInstrument(v763::DescribeItem(hornStack).instrument, horns) == 7, "horn NBT");
        horns["minecraft:instrument"]["minecraft:goat_horns"].clear();
        Check(v763::HornInstrument("", horns) < 0, "empty horn tag");
        Check(v763::HornInstrument("custom:sing_goat_horn", horns) < 0, "unknown horn instrument");

        Check(UseDuration("minecraft:dried_kelp", {}) == 16, "fast food duration");
        Check(UseDuration("minecraft:honey_bottle", {}) == 40, "honey drink duration");
        Check(UseDuration("minecraft:shield", {}) == 72000, "shield use duration");
        Check(UseDuration("minecraft:spyglass", {}) == 1200, "spyglass duration");
        Check(UseDuration("minecraft:crossbow", {{kDisplayOnlyEnchant + 35, 3}}) == 13,
              "quick charge reduces default duration");
        Check(UseDuration("minecraft:iron_sword", {}) == 0, "modern sword cannot block");

        Check(UseInAir("minecraft:apple", {}, {}) == UseResult::Pass, "ordinary food at full hunger");
        Check(UseInAir("minecraft:glow_berries", {}, {.hunger = 19}) == UseResult::Start, "edible berries");
        Check(UseInAir("minecraft:suspicious_stew", {}, {}) == UseResult::Start, "always edible stew");
        Check(UseInAir("minecraft:golden_apple", {}, {.invulnerable = true}) == UseResult::Pass,
              "invulnerable player cannot eat");
        Check(UseInAir("minecraft:honey_bottle", {}, {}) == UseResult::Start, "honey bypasses hunger");
        Check(UseInAir("minecraft:shield", {}, {}) == UseResult::Start, "raise a shield");
        Check(UseInAir("minecraft:splash_potion", {}, {}) == UseResult::Throw, "throw instead of drinking");
        Check(UseInAir("minecraft:lingering_potion", {}, {}) == UseResult::Throw, "lingering potion");
        Check(UseInAir("minecraft:bow", {}, {}) == UseResult::Pass, "bow needs ammunition");
        Check(UseInAir("minecraft:bow", {}, {.creative = true}) == UseResult::Start, "creative bow");
        Check(UseInAir("minecraft:crossbow", {}, {.heldRocket = true}) == UseResult::Start,
              "crossbow accepts rockets from the other hand");

        v763::ItemDetails details;
        details.charged = true;
        Check(UseInAir("minecraft:crossbow", details, {}) == UseResult::Consume, "already charged crossbow");

        details = {};
        details.display.enchants.emplace_back(kDisplayOnlyEnchant + 30, 1);
        Check(UseInAir("minecraft:trident", details, {}) == UseResult::Pass, "dry riptide");
        Check(UseInAir("minecraft:trident", details, {.wet = true}) == UseResult::Start, "wet riptide");
        details.damage = v763::ItemProperties(1139)->durability - 1;
        Check(UseInAir("minecraft:trident", details, {.wet = true}) == UseResult::Pass,
              "last durability point");
    }

    void TestActions() {
        // Serialized by the 1.20.1 client for the same sequence and hand.
        Writer use;
        v763::WriteUseItem(use, true, 301);
        Check(use.bytes == Bytes{1, 0xad, 2}, "offhand use");

        Writer swap;
        v763::WriteAction(swap, 6, 0, 0, 0, 0, 0);
        Check(swap.bytes == Bytes{6, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, "swap hands");

        Writer dig;
        v763::WriteAction(dig, 0, -1, -64, 1, 1, 1);
        Check(dig.bytes == Bytes{0, 0xff, 0xff, 0xff, 0xc0, 0, 0, 0x1f, 0xc0, 1, 1}, "dig below zero");
    }

    void TestChatHistory() {
        v763::ChatHistory history;
        history.Track(Bytes(256, 1), true);
        history.Track(Bytes(256, 1), true);
        history.Track(Bytes(256, 2), false);
        history.Track(Bytes(256, 3), true);

        Writer update;
        history.WriteUpdate(update);
        Check(update.bytes == Bytes{3, 0, 0, 0x0a}, "reference chat acknowledgement");

        Writer retry;
        history.WriteUpdate(retry);
        Check(retry.bytes == update.bytes, "failed send retains pending acknowledgements");
        history.CommitUpdate();

        Writer unchanged;
        history.WriteUpdate(unchanged);
        Check(unchanged.bytes == Bytes{0, 0, 0, 0x0a}, "acknowledgement retained after offset reset");

        for (int i = 0; i < 65; ++i)
            Check(history.Track(Bytes(256, i), true) == (i == 64), "standalone acknowledgement threshold");

        Writer ack;
        history.WriteOffset(ack);
        Check(ack.bytes == Bytes{0x41}, "standalone chat acknowledgement");
    }

    void TestRegistryTraits() {
        for (uint32_t state = 0; state < 24135; ++state) {
            const auto* entry = v763::Properties(state);
            Check(entry && !v763::BlockName(state).empty(), "matching state registry");
            Check(v763::Boxes(entry->collision).size() == entry->collision.count, "collision range");
            Check(v763::Boxes(entry->outline).size() == entry->outline.count, "outline range");
            Check(entry->fluid <= 2 && entry->fluidHeight >= 0 && entry->fluidHeight <= 1, "fluid range");
        }

        Check(!v763::Properties(24135), "unregistered state");
        Check(!v763::ItemProperties(1255), "unregistered item");
        Check(!v763::DimensionsForEntity(124), "unregistered entity");
        Check(v763::DimensionsForEntity(13)->width == 1.375f, "chest boat width");
        Check(v763::DimensionsForEntity(49)->height == 1.6f, "horse height");
        Check(StackLimit(4096 + 746) == 1 && StackLimit(4096 + 1173) == 16, "boat and honey bottle limits");
        Check(Damageable(4096 + 804) && v763::ItemProperties(804)->durability == 2031, "netherite tool");
        Check(!Damageable(4096 + 1152), "unstackable item without durability");

        v763::Tags tags;
        const auto id = v763::BlockIdForState(1);
        tags["minecraft:block"]["minecraft:mineable/pickaxe"] = {id};
        perlin::physics::java189::MiningConditions input;
        input.item = "minecraft:netherite_pickaxe";
        Check(v763::MiningProgress(1, tags, input) == 9.f / 1.5f / 30.f, "modern tool speed");
        input.item = "minecraft:wooden_pickaxe";
        tags["minecraft:block"]["minecraft:needs_stone_tool"] = {id};
        Check(v763::MiningProgress(1, tags, input) == 2.f / 1.5f / 100.f, "insufficient tool tier");
        Check(v763::MiningProgress(1, {}, input) == 1.f / 1.5f / 100.f, "removed mining tag");
    }

    void TestBlockStates() {
        Check(v763::CollisionState(95, 9 << 4) == (9 << 4) + 15, "flowing water depth");
        Check(v763::CollisionState(96, 11 << 4) == 11 << 4, "lava source");
        Check(v763::CollisionState(5779, 16) == (78 << 4) + 7, "eight snow layers");
        Check(v763::CollisionState(2874, 53 << 4) == (53 << 4) + 7, "north upper stairs");
        Check(v763::CollisionState(2953, 53 << 4) == 53 << 4, "east lower stairs");
        Check(v763::CollisionState(4661, 65 << 4) == (65 << 4) + 5, "east ladder");
        Check(v763::CollisionState(11021, 126 << 4) == (126 << 4) + 8, "top slab");
        Check(v763::CollisionState(11026, 126 << 4) == 125 << 4, "double slab");
        Check(v763::CollisionState(4590, 16) == (64 << 4) + 8, "upper door hinge");
        Check(v763::CollisionState(4653, 16) == (64 << 4), "lower closed door facing east");
        Check(v763::CollisionState(5962, 16) == (96 << 4) + 12, "open top trapdoor");
        Check(v763::CollisionState(6997, 16) == (107 << 4) + 6, "open fence gate");
        Check(v763::CollisionState(12372, 16) == 60 << 4, "dirt path surface");
        Check(v763::CollisionState(1, 16) == 16, "ordinary full block");
    }

    void TestTeams() {
        Writer packet;
        packet.String("blue");
        packet.U8(0);
        packet.String(R"({"text":"Blue"})");
        packet.U8(3);
        packet.String("always");
        packet.String("never");
        packet.Var(9);
        packet.String(R"({"text":"["})");
        packet.String(R"({"text":"]"})");
        packet.Var(1);
        packet.String("Perlin");

        TeamUpdate team;
        Reader input{packet.bytes};
        Check(v763::ReadTeamUpdate(input, team), "team creation");
        Check(team.display == "Blue" && team.color == 9, "team display");
        Check(team.prefix == "[" && team.suffix == "]", "team formatting");
        Check(team.members.size() == 1 && team.members[0] == "Perlin", "team membership");

        packet.bytes.pop_back();
        Reader partial{packet.bytes};
        Check(!v763::ReadTeamUpdate(partial, team), "truncated team");
    }

    void TestItemDetails() {
        auto tag = Nbt::MakeCompound();
        auto display = Nbt::MakeCompound();
        display.Set("Name", Nbt::MakeString(TextComponentJson("Pick")));
        tag.Set("display", std::move(display));
        tag.Set("Damage", Nbt::MakeShort(19));
        auto enchants = Nbt::MakeList(Nbt::Compound);
        auto enchant = Nbt::MakeCompound();
        enchant.Set("id", Nbt::MakeString("minecraft:efficiency"));
        enchant.Set("lvl", Nbt::MakeShort(4));
        enchants.list.push_back(enchant);
        enchant.Set("id", Nbt::MakeString("custom:efficiency"));
        enchants.list.push_back(enchant);
        tag.Set("Enchantments", enchants);

        const auto pick = EncodeSlot(278, 1, 0, &tag);
        const auto info = v763::DescribeItem(pick);
        Check(info.damage == 19 && info.tags == 3 && info.display.name == "Pick",
              "damage and component name");
        Check(info.enchanted && info.display.enchants.size() == 1 &&
                  info.display.enchants.front() == std::pair{32, 4},
              "namespaced enchantment");
        Check(pick.damage == 0 && EncodeSlot(278, 1, 0, &tag) == pick, "display preserves wire NBT");

        auto book = Nbt::MakeCompound();
        book.Set("StoredEnchantments", enchants);
        const auto stored = v763::DescribeItem(EncodeSlot(403, 1, 0, &book));
        Check(stored.enchanted && stored.display.enchants == info.display.enchants, "stored enchantments");
    }

    Slot MenuStack(std::string_view name, int count = 1) {
        int id = 1;
        while (!v763::ItemName(id).empty() && v763::ItemName(id) != name)
            ++id;

        Check(v763::ItemName(id) == name, "menu item in 1.20.1 registry");
        Writer packet;
        packet.U8(1);
        packet.Var(id);
        packet.U8(count);
        packet.U8(0);

        Reader in{packet.bytes};
        Slot stack;
        Check(v763::ReadItem(in, stack), "decode menu item");
        return stack;
    }

    Slot Ingredient(std::string_view shortName, const Nbt& tag) {
        const auto stack = MenuStack("minecraft:" + std::string(shortName));
        return EncodeSlot(stack.id, 1, stack.damage, &tag);
    }

    Slot Special(std::string_view type, std::initializer_list<Slot> items, bool expandable = false) {
        std::array<Slot, 9> grid;
        Check(items.size() <= grid.size(), "valid test recipe");
        std::ranges::copy(items, grid.begin());
        v763::RecipeBook book;
        auto& recipe = book.recipes.emplace_back();
        recipe.type = type == "decorated_pot" ? "minecraft:crafting_decorated_pot"
                                              : "minecraft:crafting_special_" + std::string(type);
        return book.SpecialResult(grid, expandable);
    }

    void TestSpecialRecipes() {
        const auto red = MenuStack("minecraft:red_dye");
        const auto blue = MenuStack("minecraft:blue_dye");
        const auto helmet = MenuStack("minecraft:leather_helmet");
        auto result = Special("armordye", {helmet, red, blue});
        Check(v763::DescribeItem(result).display.color == 11359128, "dye brightness from client");
        auto tag = Nbt::MakeCompound();
        auto display = Nbt::MakeCompound();
        display.Set("color", Nbt::MakeShort(1000));
        tag.Set("display", display);
        result =
            Special("armordye", {Ingredient("leather_horse_armor", tag), MenuStack("minecraft:white_dye")});
        Check(v763::DescribeItem(result).display.color == 8159731, "existing color contributes to mix");
        Check(Empty(Special("armordye", {helmet, helmet, red})), "reject second leather item");

        tag = Nbt::MakeCompound();
        tag.Set("Custom", Nbt::MakeShort(1));
        result = Special("shulkerboxcoloring", {Ingredient("red_shulker_box", tag), blue});
        Check(v763::SlotName(result) == "minecraft:blue_shulker_box" && SlotNbt(result) == tag,
              "shulker color retains contents");

        tag.Set("generation", Nbt::MakeShort(1));
        const auto blank = MenuStack("minecraft:writable_book", 5);
        result = Special("bookcloning", {Ingredient("written_book", tag), blank, blank});
        Check(result.count == 2 && SlotNbt(result)->Find("generation")->i == 2,
              "copies count occupied slots");
        Check(Empty(Special("bookcloning", {result, blank})), "do not copy second generation");

        Inventory crafting;
        crafting.takeCraftingResult = v763::TakeCraftingResult;
        crafting.Open(1, {WindowKind::Workbench, 10});
        crafting.container[0] = result;
        crafting.container[1] = Ingredient("written_book", tag);
        crafting.container[2] = blank;
        crafting.container[3] = blank;
        crafting.Click(0, 0, 0, false);
        Check(crafting.cursor == result && crafting.container[1] == Ingredient("written_book", tag) &&
                  crafting.container[2].count == 4 && crafting.container[3].count == 4 &&
                  Empty(crafting.container[0]),
              "keep written book and wait for server output");

        const auto paper = MenuStack("minecraft:paper");
        tag = Nbt::MakeCompound();
        tag.Set("map", Nbt::MakeShort(12));
        const auto filled = Ingredient("filled_map", tag);
        const auto empty = MenuStack("minecraft:map");
        result = Special("mapcloning", {filled, empty, empty});
        Check(result.count == 3 && v763::DescribeItem(result).map == 12, "map copies include original");
        const auto ring = {paper, paper, paper, paper, filled, paper, paper, paper, paper};
        Check(Empty(Special("mapextending", ring)), "unknown or explorer map cannot expand");
        result = Special("mapextending", ring, true);
        Check(SlotNbt(result)->Find("map_scale_direction")->i == 1, "defer new map ID to server");

        auto patterns = Nbt::MakeList(Nbt::Compound);
        auto pattern = Nbt::MakeCompound();
        pattern.Set("Pattern", Nbt::MakeString("cr"));
        patterns.list.push_back(pattern);
        auto block = Nbt::MakeCompound();
        block.Set("Patterns", patterns);
        tag = Nbt::MakeCompound();
        tag.Set("BlockEntityTag", block);
        const auto banner = Ingredient("red_banner", tag);
        Check(Special("bannerduplicate", {MenuStack("minecraft:red_banner"), banner}) == banner,
              "banner duplication preserves source patterns");
        Check(Empty(Special("bannerduplicate", {MenuStack("minecraft:blue_banner"), banner})),
              "different banner bases");
        result = Special("shielddecoration", {MenuStack("minecraft:shield"), banner});
        const auto shield = SlotNbt(result);
        Check(shield && shield->Find("BlockEntityTag")->Find("Base")->i == 14, "red shield base");
        Check(Empty(Special("shielddecoration", {result, banner})), "reject decorated shield");

        crafting.Close();
        crafting.hasOffhand = true;
        crafting.player[0] = banner;
        crafting.player[1] = banner;
        crafting.player[2] = MenuStack("minecraft:red_banner", 3);
        Check(crafting.SwapOffhand(0) && crafting.player[45] == banner && crafting.player[1] == banner &&
                  crafting.player[2].count == 2 && Empty(crafting.player[0]),
              "offhand pickup keeps patterned banner");

        crafting.player[0] = MenuStack("minecraft:cake");
        crafting.player[1] = MenuStack("minecraft:milk_bucket");
        crafting.player[2] = MenuStack("minecraft:sugar");
        crafting.Click(0, 0, 1, false);
        Check(v763::SlotName(crafting.player[1]) == "minecraft:bucket" && Empty(crafting.player[2]),
              "shift pickup leaves an empty bucket");

        const auto brick = MenuStack("minecraft:brick");
        const auto angler = MenuStack("minecraft:angler_pottery_sherd");
        const auto heart = MenuStack("minecraft:heart_pottery_sherd");
        result = Special("decorated_pot", {{}, angler, {}, brick, {}, heart, {}, brick});
        const auto pot = SlotNbt(result);
        const auto& sherds = pot->Find("BlockEntityTag")->Find("sherds")->list;
        Check(sherds.size() == 4 && sherds[0].s == v763::SlotName(angler) &&
                  sherds[2].s == v763::SlotName(heart),
              "pot decoration order");

        const auto powder = MenuStack("minecraft:gunpowder");
        result =
            Special("firework_star", {powder, red, blue, MenuStack("minecraft:fire_charge"),
                                      MenuStack("minecraft:glowstone_dust"), MenuStack("minecraft:diamond")});
        const auto star = SlotNbt(result);
        const auto* burst = star->Find("Explosion");
        Check(burst->Find("Type")->i == 1 && burst->Find("Trail")->i && burst->Find("Flicker")->i &&
                  burst->Find("Colors")->ints == std::vector<int32_t>{11743532, 2437522},
              "firework star data");
        result = Special("firework_star_fade", {result, MenuStack("minecraft:yellow_dye")});
        Check(SlotNbt(result)->Find("Explosion")->Find("FadeColors")->ints.front() == 14602026,
              "star fade color");
        result = Special("firework_rocket", {paper, powder, powder, result});
        const auto rocket = SlotNbt(result);
        Check(result.count == 3 && rocket->Find("Fireworks")->Find("Flight")->i == 2 &&
                  rocket->Find("Fireworks")->Find("Explosions")->list.size() == 1,
              "rocket payload");
        Check(Empty(Special("firework_rocket", {paper, powder, powder, powder, powder})),
              "rocket powder limit");

        tag = Nbt::MakeCompound();
        tag.Set("Damage", Nbt::MakeShort(220));
        auto enchants = Nbt::MakeList(Nbt::Compound);
        auto curse = Nbt::MakeCompound();
        curse.Set("id", Nbt::MakeString("minecraft:vanishing_curse"));
        curse.Set("lvl", Nbt::MakeShort(1));
        enchants.list.push_back(curse);
        tag.Set("Enchantments", enchants);
        auto sword = Ingredient("iron_sword", tag);
        tag.Set("Damage", Nbt::MakeShort(210));
        result = Special("repairitem", {sword, Ingredient("iron_sword", tag)});
        Check(v763::DescribeItem(result).damage == 168 && *SlotNbt(result)->Find("Enchantments") == enchants,
              "repair bonus and curse retention");

        result = Special("suspiciousstew",
                         {MenuStack("minecraft:bowl"), MenuStack("minecraft:red_mushroom"),
                          MenuStack("minecraft:brown_mushroom"), MenuStack("minecraft:dandelion")});
        const auto stew = SlotNbt(result);
        const auto& effect = stew->Find("Effects")->list.front();
        Check(effect.Find("EffectId")->i == 23 && effect.Find("EffectDuration")->i == 7, "stew effect ticks");

        tag = Nbt::MakeCompound();
        tag.Set("Potion", Nbt::MakeString("minecraft:poison"));
        const auto potion = Ingredient("lingering_potion", tag);
        const auto arrow = MenuStack("minecraft:arrow");
        result = Special("tippedarrow", {arrow, arrow, arrow, arrow, potion, arrow, arrow, arrow, arrow});
        Check(result.count == 8 && v763::SlotName(result) == "minecraft:tipped_arrow" &&
                  SlotNbt(result) == tag,
              "tipped arrow potion");
    }

    void TestSmithingResult() {
        auto tag = Nbt::MakeCompound();
        tag.Set("Damage", Nbt::MakeShort(9));
        const auto helm = Ingredient("diamond_helmet", tag);
        const auto upgrade = MenuStack("minecraft:netherite_upgrade_smithing_template");
        const auto ingot = MenuStack("minecraft:netherite_ingot");
        v763::RecipeBook book;
        auto& recipe = book.recipes.emplace_back();
        recipe.type = "minecraft:smithing_transform";
        recipe.ingredients = {{upgrade}, {helm}, {ingot}};
        recipe.result = MenuStack("minecraft:netherite_helmet");
        std::array inputs{upgrade, helm, ingot};
        const auto upgraded = book.SmithingResult(inputs, {}, {});
        Check(upgraded.id == recipe.result.id && SlotNbt(upgraded) == tag, "smithing preserves base tags");
        std::swap(inputs[0], inputs[2]);
        Check(Empty(book.SmithingResult(inputs, {}, {})), "smithing order");

        const auto coast = MenuStack("minecraft:coast_armor_trim_smithing_template");
        const auto gem = MenuStack("minecraft:redstone");
        inputs = {coast, helm, gem};
        recipe.type = "minecraft:smithing_trim";
        recipe.ingredients = {{coast}, {helm}, {gem}};
        v763::TrimRegistry trims;
        trims.patterns["minecraft:coast_armor_trim_smithing_template"] = "example:lines";
        trims.materials["minecraft:redstone"] = "example:pink";
        Check(Empty(book.SmithingResult(inputs, trims, {})), "require trimmable armor tag");
        const std::array trimmable{uint32_t(v763::ItemId("minecraft:diamond_helmet"))};
        auto decorated = book.SmithingResult(inputs, trims, trimmable);
        const auto trim = SlotNbt(decorated);
        Check(trim && trim->Find("Trim")->Find("material")->s == "example:pink" &&
                  trim->Find("Trim")->Find("pattern")->s == "example:lines" && trim->Find("Damage")->i == 9,
              "use registry trim and preserve damage");
        inputs[1] = decorated;
        Check(Empty(book.SmithingResult(inputs, trims, trimmable)), "duplicate trim has no result");
    }

    void TestWorkstations() {
        for (int id = 0; id < 24; ++id)
            Check(v763::MenuLayout(id).has_value(), "all 1.20.1 menu IDs open");

        Check(!v763::MenuLayout(24), "unregistered menu");
        Check(DescribeWindow("minecraft:loom", 4, true)->kind == WindowKind::Chest,
              "unknown 1.12.2 menu still opens as a chest");

        Inventory inventory;
        inventory.hasOffhand = true;
        v763::RecipeBook book;
        v763::Tags tags;
        inventory.acceptsInput = [&](int slot, const Slot& stack) {
            return v763::AcceptsMenuItem(inventory.kind, slot, stack, book);
        };

        const auto open = [&](int id, WindowKind kind, int count) {
            const auto layout = v763::MenuLayout(id);
            const auto* station = WorkstationFor(layout->type);
            Check(station && station->kind == kind && station->slots == count && layout->slots == count,
                  "menu registry and slot count");
            inventory.ResetPlayer();
            inventory.Open(7, {kind, count});
        };

        const auto paper = MenuStack("minecraft:paper", 8);
        const auto sword = MenuStack("minecraft:diamond_sword");
        open(14, WindowKind::Grindstone, 3);
        Check(inventory.Valid(0, sword) && !inventory.Valid(1, paper), "grindstone inputs");
        inventory.player[9] = sword;
        inventory.Click(3, 0, 1, false);
        Check(inventory.container[0] == sword && Empty(inventory.player[9]), "grindstone quick move");
        inventory.container[1] = sword;
        inventory.container[2] = sword;
        inventory.Click(2, 0, 1, false);
        Check(inventory.player[44] == sword && Empty(inventory.container[0]) && Empty(inventory.container[1]),
              "grindstone result starts at end of hotbar and consumes both tools");

        open(16, WindowKind::Lectern, 1);
        Nbt data = Nbt::MakeCompound();
        Nbt pages = Nbt::MakeList(Nbt::String);
        pages.list.push_back(Nbt::MakeString(TextComponentJson("First")));
        pages.list.push_back(Nbt::MakeString(TextComponentJson("Last")));
        data.Set("pages", std::move(pages));
        Check(inventory.Size() == 1 && inventory.PlayerWire(9) == -1 && !inventory.At(1) &&
                  inventory.SetAll(7, {EncodeSlot(387, 1, 0, &data)}),
              "lectern has no player slots");
        auto controls = v763::ReadMenuControls(inventory, book, tags, false);
        Check(controls.page == "First" && controls.pages == 2, "lectern component text");
        Writer packet;
        Check(!v763::WriteMenuButton(packet, inventory, controls, 1, {}) &&
                  !v763::WriteMenuButton(packet, inventory, controls, 3, {}) && packet.bytes.empty(),
              "lectern bounds and permissions");
        Check(v763::WriteMenuButton(packet, inventory, controls, 2, {}) && packet.bytes == Bytes{7, 2},
              "lectern next page bytes");
        inventory.property[0] = 1;
        controls = v763::ReadMenuControls(inventory, book, tags, true);
        Check(controls.page == "Last" && v763::WriteMenuButton(packet, inventory, controls, 3, {}) &&
                  !v763::WriteMenuButton(packet, inventory, controls, 2, {}),
              "lectern last page and book removal");

        open(17, WindowKind::Loom, 4);
        const auto banner = MenuStack("minecraft:blue_banner", 2);
        const auto dye = MenuStack("minecraft:red_dye");
        const auto pattern = MenuStack("minecraft:flower_banner_pattern");
        Check(inventory.Valid(0, banner) && inventory.Valid(1, dye) && inventory.Valid(2, pattern) &&
                  !inventory.Valid(1, banner) && !inventory.Valid(3, banner),
              "loom filter and result");
        inventory.container = {banner, dye, {}, {}};
        auto& patterns = tags["minecraft:banner_pattern"];
        patterns["minecraft:no_item_required"] = {2, 1};
        controls = v763::ReadMenuControls(inventory, book, tags, true);
        Check(controls.choices.size() == 2 && controls.choices[0].id == v763::BannerPatternName(2),
              "preserve server tag order");
        patterns["minecraft:pattern_item/flower"] = {38};
        inventory.container[2] = pattern;
        controls = v763::ReadMenuControls(inventory, book, tags, true);
        Check(controls.choices.size() == 1 && controls.choices[0].id == "minecraft:flower",
              "pattern item selects its own tag");
        inventory.container[3] = WithCount(banner, 1);
        inventory.Click(3, 0, 0, false);
        Check(inventory.container[0].count == 1 && Empty(inventory.container[1]) &&
                  inventory.container[2] == pattern,
              "reusable loom pattern");

        open(20, WindowKind::Smithing, 4);
        const auto upgrade = MenuStack("minecraft:netherite_upgrade_smithing_template");
        const auto ingot = MenuStack("minecraft:netherite_ingot");
        v763::Recipe smithing;
        smithing.type = "minecraft:smithing_transform";
        smithing.ingredients = {{upgrade}, {sword}, {ingot}};
        book.recipes.push_back(smithing);
        Check(inventory.Valid(0, upgrade) && !inventory.Valid(0, sword) && inventory.Valid(1, sword) &&
                  inventory.Valid(2, ingot) && !inventory.Valid(3, ingot),
              "smithing order from recipe");
        inventory.player[36] = ingot;
        inventory.Click(inventory.PlayerWire(36), 0, 1, false);
        Check(inventory.container[2] == ingot && Empty(inventory.player[36]), "smithing addition quick move");

        open(22, WindowKind::Cartography, 3);
        const auto map = MenuStack("minecraft:filled_map");
        Check(inventory.Valid(0, map) && inventory.Valid(1, paper) &&
                  inventory.Valid(1, MenuStack("minecraft:glass_pane")) && !inventory.Valid(1, map),
              "cartography inputs");
        inventory.container = {map, MenuStack("minecraft:map"), WithCount(map, 2)};
        inventory.Click(2, 1, 0, false);
        Check(inventory.cursor.count == 2 && Empty(inventory.container[0]) && Empty(inventory.container[1]),
              "cartography right click retrieves both copies");

        open(23, WindowKind::Stonecutter, 2);
        const auto stone = MenuStack("minecraft:stone", 3);
        v763::Recipe cutting;
        cutting.type = "minecraft:stonecutting";
        cutting.id = "server:stairs";
        cutting.ingredients = {{stone}};
        cutting.result = MenuStack("minecraft:stone_stairs");
        book.recipes.push_back(cutting);
        cutting.id = "server:slabs";
        cutting.result = MenuStack("minecraft:stone_slab", 2);
        book.recipes.push_back(cutting);
        inventory.player[9] = stone;
        inventory.Click(2, 0, 1, false);
        Check(inventory.container[0] == stone && inventory.property[0] == -1, "stonecutter quick move");
        controls = v763::ReadMenuControls(inventory, book, tags, true);
        Check(controls.choices.size() == 2 && controls.choices.front().id == "server:slabs",
              "stonecutter sorts matching outputs");
        packet = {};
        Check(!v763::WriteMenuButton(packet, inventory, controls, 0, "server:stairs") &&
                  !v763::WriteMenuButton(packet, inventory, controls, 2, "server:stairs") &&
                  v763::WriteMenuButton(packet, inventory, controls, 1, "server:stairs") &&
                  packet.bytes == Bytes{7, 1},
              "stonecutter choice and stale screen rejection");

        v763::SelectMenuChoice(inventory, book, 0, "server:slabs");
        Check(inventory.container[1] == cutting.result, "stonecutter client result");
        auto previous = inventory;
        inventory.Click(1, 0, 1, false);
        inventory.RefreshWorkstation(previous);
        Check(Empty(inventory.container[0]) && Empty(inventory.container[1]) && inventory.property[0] == -1 &&
                  inventory.player[44] == WithCount(cutting.result, 6),
              "stonecutter shift click repeats until input exhausted");

        inventory = previous;
        inventory.Click(0, 0, 0, false);
        inventory.RefreshWorkstation(previous);
        Check(inventory.cursor == stone && Empty(inventory.container[1]) && inventory.property[0] == -1,
              "removing stone clears previous choice and result");
    }

    void TestInventory() {
        Inventory inventory;
        Check(inventory.Size() == 45 && !inventory.At(45), "legacy player inventory");

        inventory.hasOffhand = true;
        std::vector<Slot> slots(46);
        slots[45] = MakeStack(1, 3, 0);
        slots[36] = MakeStack(4, 2, 0);
        Check(inventory.SetAll(0, std::move(slots)), "modern player inventory");
        Check(inventory.Size() == 46 && inventory.At(45)->count == 3, "offhand wire slot");

        Check(inventory.SwapOffhand(36), "offhand hotbar swap");
        Check(inventory.At(45)->id == 4 && inventory.At(36)->id == 1, "swapped stacks");

        inventory.Open(2, {WindowKind::Chest, 27});
        Check(inventory.Size() == 63 && inventory.PlayerWire(45) == -1, "chest excludes offhand");
        Check(inventory.Set(-2, 40, MakeStack(2, 1, 0)), "direct offhand update");
        Check(inventory.SwapOffhand(0) && inventory.At(0)->id == 2, "offhand container swap");

        inventory.ResetPlayer();
        Check(inventory.Size() == 46 && Empty(*inventory.At(45)), "respawn retains layout");

        Check(v763::MenuLayout(5)->slots == 54, "double chest");
        Check(v763::MenuLayout(9)->type == "minecraft:furnace", "blast furnace");
        Check(v763::MenuLayout(10)->slots == 5 && v763::MenuLayout(10)->type == "minecraft:brewing_stand",
              "brewing stand with fuel");
        Check(v763::MenuLayout(15)->slots == 5, "hopper");
        Check(!v763::MenuLayout(999), "unknown menu");
        Check(v763::SoundName(1) == "minecraft:entity.allay.ambient_without_item", "sound registry");
    }

    void TestConnection(int port, const std::string& profile) {
        Connection connection;
        Check(connection.Open("127.0.0.1", port, "Perlin", {}, false, Version::Release1201, profile),
              "connect");
        bool actionBar = false;
        bool received = false;
        bool confirmed = false;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);

        while (!confirmed && std::chrono::steady_clock::now() < deadline) {
            connection.Poll([&](uint32_t id, Reader& in) {
                if (id == 0x46) {
                    actionBar = in.String() == "{}";
                    return actionBar;
                }

                if (id == 0x32) {
                    confirmed = actionBar && received && in.U32() == 1 && !in.Remaining();
                    return confirmed;
                }

                if (id != 0x23)
                    return false;

                received = connection.Send(0x12, in.Raw(8));
                return received;
            });

            Check(connection.GetState() != Connection::State::Failed, connection.Error().c_str());
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }

        Check(confirmed, "keepalive timeout");
        Check(connection.UUID() == "00010203-0405-0607-0809-0a0b0c0d0e0f", "binary UUID");
    }
}

int main(int argc, char** argv) {
    std::string host;
    uint16_t port = 0;
    const auto address = Target("java://localhost", TargetProtocol::Java1201);

    Check(ProtocolForTarget(address) == TargetProtocol::Java1201 && ParseTarget(address, host, port),
          "modern target");
    Check(host == "localhost" && port == 25565, "default port");
    Check(Target(address, TargetProtocol::Java189) == "java://localhost", "legacy target");
    Check(v763::Position(-1, -64, 1) == 0xffffffc000001fc0ull, "packed position");
    Check(v763::BlockName(1) == "minecraft:stone", "registry lookup");

    const Bytes item{1, 1, 3, 10, 0, 0, 0};
    Reader in{item};
    Slot slot;
    Writer out;
    Check(v763::ReadItem(in, slot) && v763::WriteItem(out, slot) && out.bytes == item, "item round trip");

    TestAdvancementTree();
    TestCreativeShield();
    TestPackOffer();
    TestChatFilters();
    TestSignedChat();
    TestEntityMetadata();
    TestAttackCooldown();
    TestRecipeBook();
    TestPlayData();
    TestParticles();
    TestBoatPackets();
    TestMovement();
    TestRegistry();
    TestItemDetails();
    TestInventory();
    TestSpecialRecipes();
    TestSmithingResult();
    TestWorkstations();
    TestTeams();
    TestRegistryTraits();
    TestBlockStates();
    TestItemUse();
    TestActions();
    TestScreens();
    TestMapAndCompletion();
    TestSlabPlacement();
    TestPrediction();
    TestChatHistory();
    TestSections();

    if (argc >= 2)
        TestConnection(std::stoi(argv[1]), argc == 3 ? argv[2] : "");
}
