#pragma once
#include "client/systems/resources/JavaPack.hpp"
#include "client/systems/resources/RuntimeAssetValidation.hpp"

#include <cstdint>
#include <atomic>
#include <memory>
#include <string>
#include <vector>
#include <utility>

namespace perlin {
    class TexturePack {
    public:
        static TexturePack& Instance();

        bool Open(const std::string& packsDir, const std::string& name, std::string& error);
        bool OpenStack(const std::string& packsDir, const std::vector<std::string>& names,
                       std::string& error);
        void Close();
        // A server resource pack (Java S48): the top pack of every stack until cleared.
        void SetServerOverlay(std::string path);
        bool ServerOverlayLoaded() const;
        bool Active() const;
        uint64_t Generation() const {
            return generation.load();
        }
        bool Load(const std::string& rel, Texture& out) const;
        bool LoadCandidates(const std::vector<std::string>& paths, Texture& out) const;
        javapack::GrassLayers LoadJavaGrassLayers(const std::vector<std::string>& sidePaths) const;
        bool Has(const std::string& rel) const;
        std::vector<std::string> ReadTextLayers(const std::string& rel) const;
        std::vector<std::string> ListFiles(const std::string& dirRel, const std::string& suffix) const;
        std::string Description() const;

        struct AssetLayer {
            std::string name;
            bool java;
        };
        std::pair<uint64_t, std::vector<AssetLayer>> AssetLayers() const;
        bool AssetRead(uint64_t version, uint32_t layer, const std::string& path, std::vector<uint8_t>& out,
                       size_t limit = 1u << 20) const;
        bool AssetFiles(uint64_t version, uint32_t layer, const std::string& directory,
                        const std::string& suffix, std::vector<std::string>& out) const;
        bool ReplaceRuntime(const std::string& owner, runtime_assets::Files files);
        bool RemoveRuntime(const std::string& owner);
        std::vector<std::string> RuntimeFiles(const std::string& owner) const;
        size_t LayerCount() const;
        bool LayerJava(size_t layer) const;
        bool LayerReadText(size_t layer, const std::string& rel, std::string& out) const;
        bool LayerLoad(size_t layer, const std::string& rel, Texture& out) const;

    public:
        struct Impl;

    private:
        TexturePack();
        ~TexturePack();
        std::unique_ptr<Impl> impl;
        std::atomic<uint64_t> generation{0};
    };
}
