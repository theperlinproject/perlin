#pragma once
#include <span>
#include <chrono>
#include <atomic>
#include "client/systems/resources/ServerPacks.hpp"
#include "client/systems/resources/TextureAnimation.hpp"
#include "client/systems/sprites/PackFileLookup.hpp"
#include "client/systems/sprites/UiTextureMeta.hpp"
#include <cstdint>
#include "client/systems/resources/TextureLoader.hpp"
#include "client/systems/hud/HudState.hpp"

#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace perlin::attachable {
    struct Quad;
}

namespace perlin {
    struct BlockAppearance;
    class BlockLibrary;
    class ServerBlocks;
    class TexturePack;
}

namespace perlin::ui {
    // Special item icons are drawn with a margin, because Java lets those models reach outside their slot
    // (the top of the shield, banners, beds). Such an icon is kOverflowIconPx square, its 16x16 slot being the
    // central kOverflowIconSlotPx. No pack sprite has this size (they are multiples of 16).
    inline constexpr int kOverflowIconPx = 90;
    inline constexpr int kOverflowIconSlotPx = 60;

    struct ItemSprite {
        bool ok = false;
        bool block = false;
        bool handheld = false;
        bool fromBlock = false;
        bool generic = false;
        int w = 0, h = 0;
        std::vector<uint8_t> rgba;
        int tile = 0;
        std::vector<uint8_t> top, left, right;
        std::shared_ptr<const TextureFrames> frames;
        uint32_t tint = 0xffffffff;
    };

    class UiAssets {
    public:
        UiAssets();
        static UiAssets& Instance();

        void Configure(const std::string& vanillaRoot, const BlockLibrary* blocks);
        static std::atomic<uint32_t>& RootGeneration() {
            static std::atomic<uint32_t> generation{0};
            return generation;
        }
        const std::string& VanillaRoot() const {
            return root;
        }

        // A private workspace for HUD preparation. Only the render thread publishes it.
        void PrepareHudImages(const std::string& vanilla, const std::vector<std::string>& paths);
        void PublishHudImages(UiAssets& prepared);
        // Image for worker threads. Image itself keeps the assets locked while it reads and decodes the file,
        // and the render thread needs them many times a frame.
        static bool DecodeDetached(const std::string& vanilla, const std::string& rel, Texture& out);
        // Decodes pictures on the calling thread before Image asks for them. It skips what Image gave before.
        void PrepareImages(const std::string& vanilla, std::span<const std::string> paths,
                           std::chrono::steady_clock::time_point deadline);
        bool Image(const std::string& rel, Texture& out);
        bool PackImage(const std::string& rel, Texture& out);
        // A special item model's texture: a pack image, or a sheet the client extracted from the Java jar
        // into the data folder (the bed sheets).
        bool ModelTexture(const std::string& rel, Texture& out);
        bool ImageSize(const std::string& rel, int& w, int& h);
        // Whether the image is cut from the sheets of a Java resource pack. For the render thread.
        bool FromJavaPack(const std::string& rel);
        TextureSidecar Sidecar(const std::string& rel);

        const ItemSprite* Item(const std::string& key);
        bool ItemTextureFrame(const std::string& key, size_t frame, Texture& out);
        // Whether the block an item may show is built. A server's own blocks come after the others.
        bool BlocksReady(std::string_view itemKey = {});
        bool ItemIcon(const std::string& key, Texture& out);
        void SetBedrockRendering(bool enabled) {
            bedrockRendering = enabled;
        }
        // An inventory model, carried cube or server mesh with a compact texture atlas.
        // Used for held and dropped blocks; unlike ItemIcon, it keeps 3D geometry.
        bool ItemMesh(const HudItem& item, bool bedrock, std::vector<attachable::Quad>& out, Texture& atlas);
        bool HasHead(const std::string& key);
        void SetHead(const std::string& key, Texture head);
        void EraseHead(const std::string& key);
        bool Head(const std::string& key, Texture& out);
        void ClearItemCache();
        void ClearLevelCache();
        // `forget` also drops what a server brought.
        std::string LoadFont(const std::string& dataDir, bool forget = false);
        uint32_t Generation() const {
            return generation;
        }
        // Changes with the packs that images come from.
        uint64_t TextureGeneration() const;

        std::string Localize(const std::string& key);
        std::string ItemName(const std::string& identifier);
        std::optional<bool> HandEquipped(const std::string& identifier) const;
        std::string ItemName(const std::string& identifier, int aux);

    private:
        // Protected by the asset mutex, or private to the HUD preparation worker.
        mutable ServerPacks::LookupSnapshot packRoots;
        mutable PackFileLookup packFiles;
        std::map<std::string, bool> javaImages;
        uint64_t javaImagesGeneration = ~0ull;
        const std::vector<ServerPacks::LookupRoot>& ImageRoots() const;
        bool MayHaveAsset(const ServerPacks::LookupRoot& dir, const std::string& name) const;
        bool ReadFile(const std::string& rel, std::string& out) const;
        bool FindImage(const std::string& rel, Texture& out, bool includeVanilla = true) const;
        // FindImage's lookup order, reading only image headers where the file is on disk.
        bool FindImageSize(const std::string& rel, int& w, int& h) const;
        void LoadItemTextureTable();
        // The faces of a server block shown as a cube, unless its item has its own icon.
        const BlockAppearance* CubeItem(const std::string& id) const;
        std::string FindByStem(const std::string& stem);
        // The icon that a pack gives an item whose definition the server does not send.
        std::string PackIcon(const std::string& id);
        void ReadPackIcons(const std::string& pack);
        void BuildStemIndex();
        void LoadLang();
        bool FlatSprite(const std::string& shortName, int aux, ItemSprite& out, int64_t dyeColor = -1,
                        const std::string& iconKey = {});
        bool BakeModelIcon(const std::string& name, int32_t hash, int size, Texture& out,
                           bool inventory = false);
        // A server block with geometry of its own, unless its item has its own icon.
        bool BakeServerBlockIcon(const std::string& key, Texture& out);
        // A Java special item model (shield, chest, banner, head, conduit, shulker box, ...) drawn with
        // its "gui" display transform, as a kOverflowIconPx image with the slot in the middle.
        bool BakeSpecialIcon(const std::string& name, Texture& out, const std::string& headTexture = {});

        ServerPacks& serverPacks;
        TexturePack& texturePack;
        ServerBlocks& serverBlocks;
        std::string root;
        const BlockLibrary* blocks = nullptr;
        bool bedrockRendering = false;
        std::mutex mutex;
        std::unordered_map<std::string, ItemSprite> items;
        std::unordered_set<std::string> unbuiltIcons;
        std::unordered_map<std::string, Texture> heads;
        std::unordered_map<std::string, std::vector<std::string>> itemTextures;
        bool itemTableLoaded = false;
        uint32_t itemTableGeneration = 0;
        std::unordered_map<std::string, std::string> lang;
        bool langLoaded = false;
        uint32_t generation = 0;
        std::unordered_map<std::string, TextureSidecar> sidecars;
        std::unordered_map<std::string, Texture> preparedImages;
        uint64_t preparedGeneration = 0;
        std::unordered_set<std::string> givenImages;
        uint64_t givenGeneration = 0;
        uint64_t sidecarGeneration = 0, sizeGeneration = 0;
        std::unordered_map<std::string, std::pair<int, int>> sizeCache;
        std::unordered_map<std::string, std::string> stemIndex;
        std::unordered_map<std::string, std::string> packIcons;
        bool stemIndexBuilt = false;
        uint32_t stemGeneration = 0;
    };

    void BakeCubeIcon(const ItemSprite& sprite, int size, Texture& out);
}
