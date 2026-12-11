#pragma once
#include "client/systems/attachable/Animation.hpp"
#include "client/systems/attachable/Geometry.hpp"
#include "client/systems/attachable/Molang.hpp"

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace perlin::attachable {
    struct ItemState {
        std::string identifier;
        bool mainHand = true;
        bool firstPerson = true;
        bool enchanted = false;
        bool blocking = false;
        bool bindPose = false;
        bool using_ = false;
        float usedTicks = 0;
        float maxUseTicks = 72000;
        int animationFrame = 0;
        float partial = 0;
        double lifeSeconds = 0;
        std::string mainHandItem, offHandItem;
    };

    struct Part {
        std::string texture;
        std::vector<Quad> quads;
    };

    struct Frame {
        bool valid = false;
        std::vector<Part> parts;
        bool glint = false;
    };

    class Attachables {
    public:
        explicit Attachables(std::function<bool(const std::string&, Texture&)> loadTexture);
        ~Attachables();
        Attachables(const Attachables&) = delete;
        Attachables& operator=(const Attachables&) = delete;
        void Configure(const std::string& root);
        bool Has(const std::string& identifier);
        struct Instance;
        Frame Evaluate(const ItemState& state, int slot);
        Frame Evaluate(const ItemState& state, std::shared_ptr<Instance>& instance);
        bool ArmorInfo(const std::string& identifier, std::string& geometry, std::string& texture);
        void Clear();

    private:
        struct RenderController {
            std::shared_ptr<molang::Expr> geometry;
            std::vector<std::shared_ptr<molang::Expr>> textures;
            std::shared_ptr<const molang::ArrayTable> arrays;
        };
        struct Entry {
            bool loaded = false, ok = false;
            std::string identifier, name;
            std::map<std::string, std::string> textures, geometries, animations;
            std::vector<std::shared_ptr<molang::Expr>> initialize, preAnimation;
            std::vector<std::pair<std::string, std::shared_ptr<molang::Expr>>> animate;
            std::vector<std::string> renderControllers;
        };

        Entry* Load(const std::string& identifier);
        void LoadSupport(Entry& entry);
        bool ReadFile(const std::string& rel, std::string& out) const;

        void RefreshServerIndex();
        std::string serverKey;
        std::unordered_map<std::string, std::string> serverFiles;
        void LoadRenderControllers(const std::string& text);
        const Texture* TextureFor(const std::string& path);

        std::function<bool(const std::string&, Texture&)> loadTexture;
        std::string root;
        std::unordered_map<std::string, Entry> entries;
        AnimationLibrary animations;
        GeometryLibrary geometries;
        std::unordered_map<std::string, RenderController> controllers;
        std::unordered_map<std::string, bool> loadedFiles;
        uint64_t generation = 0;
        std::unordered_map<int, std::shared_ptr<Instance>> instances;
        std::unordered_map<std::string, std::unique_ptr<Texture>> textureCache;
    };
}
