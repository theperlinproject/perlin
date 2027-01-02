#pragma once
#include "client/systems/hud/Motion.hpp"
#include "client/ui/Notifications.hpp"
#include "client/ui/Scene.hpp"
#include "client/ui/ScreenPlace.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace perlin {
    class RenderContext;
    struct Texture;
    enum class UiLayer : uint8_t;
}

namespace perlin::ui {
    class UiBackend {
    public:
        UiBackend();
        ~UiBackend();

        bool Initialize(RenderContext& renderer);
        void Shutdown();
        bool Ready() const {
            return ready;
        }
        using ImageSource = std::function<bool(const std::string& url, Texture& image)>;
        void SetImageSource(ImageSource source);

        // Text and pictures are laid out for the whole scale and drawn with unit pixels per GUI unit.
        void Resize(int guiW, int guiH, int scale, float unit);
        void Resize(int guiW, int guiH, int scale) {
            Resize(guiW, guiH, scale, static_cast<float>(scale));
        }
        const SceneDoc& Document() const;
        const SceneDoc& OverlayDocument() const;
        bool SetDocument(const Scene& scene, std::string& error);
        bool SetDocument(SceneDoc&& doc, std::string& error);
        bool SetDocument(const SceneDoc& doc, std::string& error) {
            return SetDocument(doc.scene, error);
        }
        bool SetOverlay(const Scene& scene, std::string& error);
        bool SetOverlay(const SceneDoc& doc, std::string& error) {
            return SetOverlay(doc.scene, error);
        }
        bool SetOverlay(SceneDoc&& doc, std::string& error);
        void ClearOverlay();
        // Transitions only affect the interactive panel and its retained exit visual.
        void SetScreenFades(bool enabled);
        void SetPanelMotion(const motion::Panels& panels);
        // Where the panel is drawn, in pixels, with the placement of plugins. For models on it.
        motion::Pose PanelPose() const;
        void MapPanelPointer(float& x, float& y) const;
        // A closed screen is still fading out.
        bool ScreenFadesOut() const;
        bool ExitingEmoteWheel() const;
        std::string AddGalleryImage(Texture texture);
        // Detached outgoing forms render without participating in hover or input.
        bool DetachOverlay(std::chrono::steady_clock::time_point deadline);
        bool SetExitOverlay(const SceneDoc& doc, std::string& error);
        void ClearExitOverlay();
        bool HasExitOverlay() const;
        bool ExitOverlayVisible() const;
        bool SetPluginLayer(const Scene& scene, std::string& error);
        bool SetPluginLayer(const SceneDoc& doc, std::string& error) {
            return SetPluginLayer(doc.scene, error);
        }
        void ClearPluginLayer();
        bool SetServerLayer(const Scene& scene, std::string& error);
        bool SetServerLayer(const SceneDoc& doc, std::string& error) {
            return SetServerLayer(doc.scene, error);
        }
        void ClearServerLayer();
        Notifications::Target RenderNotification(Notifications::Frame frame, bool menuCard, float pointerX,
                                                 float pointerY, bool titleFooter);
        // A layer that plugins fill with nodes of the game. It is rebuilt when `version` changes.
        // `layer` is the name under which plugins move it.
        void DrawHosted(const std::string& key, const std::string& layer, uint64_t version,
                        const std::function<void(SceneBuilder&)>& build, UiLayer band);
        void DropHosted(const std::string& key);
        float Unit() const; // framebuffer pixels per GUI unit
        void SetPrimaryDown(bool down);
        bool HasPluginLayer() const;
        bool HasOverlay() const;
        void MoveOverlayElement(const char* id, int guiX, int guiY);
        struct Rect {
            float x = 0, y = 0, w = 0, h = 0;
        };
        // Moves and fades the open screen as a whole. The pointer has to be moved back by who reads it.
        void SetScreenPlace(const ScreenPlace& place);
        // With the way in or out of the screen, for the open one and the one that closes.
        ScreenPlace PlacedScreen() const;
        // A plugin lets the open screen come and go.
        bool ScreenTravels() const;
        // Only what plugins do. The pointer goes back through this first, then through MapPanelPointer.
        draw::Affine PlacedTransform() const;
        // Both together: where the open screen is seen, in GUI units.
        draw::Affine SeenTransform() const;
        struct ScreenNode {
            const SceneNode* node = nullptr;
            int parent = -1; // index in the same list
            Rect rect;       // where it is seen
            bool hovered = false, takesPointer = false;
        };
        // What the open screen painted, outer nodes first. Valid until the scene changes.
        std::vector<ScreenNode> OverlayNodes();
        // Where the tooltip of the open screen is, in GUI units.
        std::optional<Rect> TooltipRect();
        // Frees an image that no scene shows any more. Returns false while one does.
        bool ReleaseImage(const std::string& source);

        void MouseMove(float guiX, float guiY);
        std::string OverlayHover();
        SceneHit OverlayHit();
        std::string OverlayHoveredAnimatedWidget();
        // Where the scene leaves room for a 3D model, in GUI units.
        struct ModelPreview {
            float x = 0, y = 0, w = 0, h = 0;
            float clipLeft = 0, clipTop = 0, clipRight = 0, clipBottom = 0;
            bool followsCursor = false, turnsWithDrag = false;
            std::optional<int64_t> actorId;
        };
        // The views remain valid until the next scene update.
        std::span<const ModelPreview> OverlayModels();
        std::span<const ModelPreview> HudModels();
        // A control that shows a part of the world. Its painter draws it between the quads around it.
        struct VolumeDraw {
            std::string_view key; // see WorldVolume
            Rect rect;            // in GUI units
            const float* model;   // turns GUI units into pixels, a 4x4 matrix
            std::array<int, 4> clip{};
            float opacity = 1;
            UiLayer layer;
        };
        void SetVolumePainter(std::function<void(const VolumeDraw&)> painter);
        bool OverlayHoverClickSound(std::string& name, float& volume, float& pitch);
        std::string HoverLink();
        void Update();
        void Render();
        void ReloadTextures();
        void UnloadDocuments();

    private:
        struct Impl;
        std::unique_ptr<Impl> impl;
        bool ready = false;
    };
}
