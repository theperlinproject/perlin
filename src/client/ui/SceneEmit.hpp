#pragma once
#include "client/systems/bindings/TouchState.hpp"
#include "client/systems/text/FormatCodes.hpp"
#include "client/ui/FormInteraction.hpp"
#include "client/ui/Scene.hpp"
#include "client/ui/UiLayout.hpp"
#include "client/ui/Scrollbar.hpp"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace perlin::ui {
    struct HudState;
    struct ImageStyle {
        float u = 0, v = 0;
        float uw = -1, vh = -1;
        bool hasNine = false;
        float nine[4] = {0, 0, 0, 0};
        int tiled = 0;
        float tileScale = 1.0f, tileScaleY = 1.0f;
        bool separateTileScale = false;
        std::string clipDirection;
        float clipRatio = 1.0f;
        float r = 1, g = 1, b = 1, alpha = 1;
        bool keepRatio = false, cover = false, clipPixelPerfect = false;
        bool bilinear = false, grayscale = false, cursorEffect = false;
        float baseW = 0, baseH = 0;
        std::string id;
    };

    struct TextStyle {
        float scale = 1.0f;
        float r = 1, g = 1, b = 1, a = 1;
        bool shadow = false;
        bool outline = false;
        FontKind font = FontKind::Bitmap;
        std::string align = "left";
        float linePadding = 0;
    };

    struct BoxSound {
        std::string name, volume, pitch;
    };

    struct SceneBounds {
        float left = 0, top = 0, right = 0, bottom = 0;
        bool Empty() const {
            return right <= left || bottom <= top;
        }
        void Add(const SceneBounds& other) {
            if (other.Empty())
                return;
            *this = Empty() ? other
                            : SceneBounds{std::min(left, other.left), std::min(top, other.top),
                                          std::max(right, other.right), std::max(bottom, other.bottom)};
        }
    };

    // Drawn around a point at another size and opacity.
    struct SceneTransform {
        float x = 0, y = 0, scale = 1, alpha = 1;
    };

    class SceneWriter {
    public:
        SceneWriter() : mainBuilder(main) {}
        SceneWriter(const SceneWriter&) = delete;
        SceneWriter& operator=(const SceneWriter&) = delete;

        void Image(float ax, float ay, float w, float h, int z, std::string texture, const ImageStyle& style);
        void Item(float ax, float ay, float w, float h, int z, std::string itemKey, float alpha = 1.0f,
                  bool glint = false);
        // A part of the world, see WorldVolume::Key.
        void Volume(float ax, float ay, float w, float h, int z, std::string key, float alpha);
        void Rect(float ax, float ay, float w, float h, int z, float r, float g, float b, float a);
        void Text(float ax, float ay, float w, float h, int z, const std::vector<std::string>& lines,
                  const TextStyle& style);
        void Gradient(float ax, float ay, float w, float h, int z, bool vertical, const float c1[4],
                      const float c2[4]);
        void Link(float ax, float ay, float w, float h, int z, const std::string& command);

        static constexpr int kAutoZ = INT32_MIN;
        SceneNode& BeginBox(float ax, float ay, float w, float h, int z, const std::string& cls,
                            const std::string& id, bool clip, float scroll = 0.0f, const BoxSound& sound = {},
                            bool inheritedClip = false, std::string_view animatedWidgetPath = {});
        void EndBox();
        void Append(const std::vector<SceneNode>& nodes);
        // For everything drawn until the next call.
        void SetTransform(const SceneTransform& next) {
            transform = next;
        }
        SceneTransform hudSpace;
        void Translate(float dx, float dy) {
            ox -= dx;
            oy -= dy;
        }
        void TranslateY(float delta) {
            oy -= delta;
        }
        // A zero-size box at the origin whose subtree draws to the named UI layer ("debug"); close with EndBox.
        void BeginLayer(int z, const std::string& layer);

        void BeginSection();
        void EndSection(const std::string& name);
        std::map<std::string, std::vector<SceneNode>>& Sections() {
            return sections;
        }

        std::vector<SceneNode>& Nodes() {
            return main;
        }
        size_t Elements() const {
            return count;
        }
        // Without the boxes that only hold others.
        size_t Painted() const {
            return count - boxes;
        }
        // What was drawn since the last call.
        SceneBounds TakeDrawn() {
            return std::exchange(drawn, {});
        }

    private:
        void Place(float& ax, float& ay, float& w, float& h) const;
        SceneBuilder& Builder() {
            return sectionBuilder ? *sectionBuilder : mainBuilder;
        }

        std::vector<SceneNode> main;
        SceneBuilder mainBuilder;
        std::vector<SceneNode> pending;
        std::unique_ptr<SceneBuilder> sectionBuilder;
        std::map<std::string, std::vector<SceneNode>> sections;
        size_t count = 0, boxes = 0;
        SceneBounds drawn;
        SceneTransform transform;
        float ox = 0, oy = 0;
        std::vector<std::pair<float, float>> origins;
    };

    using CustomRenderer = std::function<void(const LNode&, SceneWriter&)>;

    enum class EmitLayout { Hud, Screen, Chest };

    // The scene id of a control that edits a row of a settings form, or nothing for another control.
    std::string WidgetCommand(const LNode& node);

    // Validate a form independently of transient visibility during its entrance.
    // Pending does not create hitboxes, nor does it change scene rendering.
    enum class FormContentState { Missing, Pending, Present };
    // Validation is about successful construction, not continuous visibility.
    // Once a form has produced its authored controls, later visibility changes,
    // scrolling and animations cannot force a switch to a different layout.
    struct FormContentGate {
        bool validated = false;
        bool Accept(FormContentState state) {
            if (state == FormContentState::Present)
                validated = true;
            return validated || state == FormContentState::Pending;
        }
    };
    // A pack can put a form control inside another factory whose local index starts at zero.
    inline int FormRow(const LNode& node, std::string_view collection) {
        const int row = node.CollectionIndex(collection);
        return row >= 0 ? row : node.index;
    }

    FormContentState CheckFormButtons(const LNode& root, const SceneDoc& scene, const AnimHost& anim,
                                      bool requireSubmit = false);
    bool FormRowsAreInformational(const SceneDoc& scene, const std::vector<FormButton>& rows);
    // Whether the pack shows text of its own next to a close button, besides what the server `sent`.
    bool FormIsPackPage(const LNode& root, const SceneDoc& scene,
                        std::initializer_list<std::string_view> sent);
    FormContentState CheckFormText(const LNode& root, const SceneDoc& scene, const AnimHost& anim,
                                   const std::string& needle);

    // The command of the first button that binds the shortcut key event `source` (such as
    // "button.slot1") for the whole screen, or an empty string.
    std::string ShortcutCommand(const LNode& root, std::string_view source);

    // The buttons that a pack places on the HUD for the slots of the hotbar.
    std::vector<TouchSlotButton> HudSlotButtons(const LNode& root);

    using CyclerPages = std::unordered_map<std::string, size_t>;
    // Turns every image and text cycler that listens to `event`. Returns whether a page changed.
    bool TurnCyclerPages(const LNode& root, std::string_view event, CyclerPages& pages);

    class SceneEmitter {
    public:
        void Register(const std::string& name, CustomRenderer renderer) {
            renderers[name] = std::move(renderer);
        }
        SceneDoc Emit(const LNode& root, float guiW, float guiH, EmitLayout layout = EmitLayout::Hud);
        // Borrow the evaluated nodes only until the next evaluation.
        void IndexScroll(const LNode& root);
        void ClearScrollIndex();
        bool HasScrollIndex() const {
            return projection.root != nullptr;
        }
        bool ProjectScroll(float request);
        void SetCullScrolledText(bool enabled) {
            cullScrolledText = enabled;
        }
        const std::vector<std::string>& UnknownRenderers() const {
            return unknown;
        }
        // Draw vanilla's backdrop behind the action bar, as Bedrock does. Panels of packs are always drawn.
        bool actionBarBackground = false;
        void SetPointer(float x, float y) {
            pointerX = x;
            pointerY = y;
        }
        bool PointerMoved(float x, float y) const {
            return followsPointer && (x != pointerX || y != pointerY);
        }
        // The returned mapping remains valid until the next emission, even without animation listeners.
        std::string_view FirePointerAction(AnimHost* host, const SceneHit& hit, bool secondary) const;
        void SetSlotFinder(std::function<std::optional<SlotRef>(const LNode&)> finder) {
            slotFinder = std::move(finder);
        }
        // Null keeps the full item tooltip. Empty text hides it. Valid until the next emission.
        const std::string* SlotTooltipOverride(const SceneHit& hit) const {
            const auto it = slotTooltips.find(hit);
            return it == slotTooltips.end() ? nullptr : &it->second;
        }
        bool AllowsSlotTransfer(const SceneHit& hit) const;
        void SetElements(std::unordered_map<std::string, std::string> map) {
            elements = std::move(map);
        }
        float ContentHeight() const {
            return contentHeight;
        }
        float ViewportHeight() const {
            return viewportHeight;
        }
        struct ScrollThumb {
            float top = 0, height = 0, trackTop = 0, trackHeight = 0, range = 0, x = 0, width = 0;
            bool horizontal = false;
            Scrollbar Bar() const {
                return {x, trackTop, width, trackHeight, top, height, range};
            }
        };
        float ScrollSpeed() const {
            return scrollSpeed;
        }
        const ScrollThumb& Thumb() const {
            return thumb;
        }
        // Whether `n` is the bar of a list that can scroll, and where that bar is.
        static bool IsScrollBar(const LNode& n) {
            return n.scrollTrackHeight > 0 && n.scrollMax > 0 && n.enabled;
        }
        static ScrollThumb ThumbOf(const LNode& n, float shift = 0) {
            if (n.scrollHorizontal)
                return {n.ax,
                        n.w,
                        n.scrollTrackX,
                        n.scrollTrackWidth,
                        n.scrollMax,
                        n.scrollTrackTop,
                        n.scrollTrackHeight,
                        true};
            return {n.ay + shift,        n.h,         n.scrollTrackTop,
                    n.scrollTrackHeight, n.scrollMax, n.scrollTrackX,
                    n.scrollTrackWidth,  false};
        }

        // Names the toggles and text boxes of a screen that is not a form.
        void SetWidgetNamer(std::function<std::string(const LNode&)> namer) {
            widgetNamer = std::move(namer);
        }
        void SetEditText(
            std::function<bool(const LNode&, std::string& text, std::string& placeholder, bool& focused)>
                fn) {
            editText = std::move(fn);
        }

        const std::unordered_map<std::string, std::pair<float, float>>& SliderTracks() const {
            return sliderTracks;
        }
        void SetHudState(const HudState* s) {
            hudState = s;
        }

    private:
        const HudState* hudState = nullptr;
        EmitLayout emitLayout = EmitLayout::Hud;
        float pointerX = 0, pointerY = 0, shiftX = 0, shiftY = 0;
        bool followsPointer = false;
        const LNode* parent = nullptr;
        // Wraps controls that plugins change. Returns true if nothing else has to be drawn for the node.
        bool VisitChanged(const LNode& n, SceneWriter& out);
        const LNode* changed = nullptr;
        void EmitRelabeled(const LNode& source, const std::string& text, SceneWriter& out);
        bool relabeling = false;
        std::vector<SceneNode> chatViews; // boxes around the chat, from the inside to the outside
        bool slidingText = false;
        struct PointerActions {
            std::string primary, secondary;
            bool hoverOnly = false;
        };
        std::map<SceneHit, PointerActions> pointerActions;
        void Visit(const LNode& n, SceneWriter& out);
        void VisitProjected(const LNode& n, SceneWriter& out);
        void EmitImage(const LNode& n, SceneWriter& out);
        void EmitLabel(const LNode& n, SceneWriter& out);
        void VisitButton(const LNode& n, SceneWriter& out);
        void VisitScroll(const LNode& n, SceneWriter& out);
        void VisitToggle(const LNode& n, SceneWriter& out);
        void VisitSlider(const LNode& n, SceneWriter& out);
        void VisitEditBox(const LNode& n, SceneWriter& out);
        std::function<bool(const LNode&, std::string&, std::string&, bool&)> editText;
        std::unordered_map<std::string, std::pair<float, float>> sliderTracks;

        std::string progressName, progressHoverName;
        float progressWidth = -1, progressLeft = 0;
        struct EditBoxText {
            std::string label, placeholder, shown;
            bool hidePlaceholder = false;
        };
        const EditBoxText* activeEdit = nullptr;
        float contentHeight = 0, viewportHeight = 0;
        float scrollSpeed = 16;
        const LNode* scrollClip = nullptr;
        const LNode* labelClip = nullptr;
        bool cullScrolledText = true;
        struct RowIndex {
            std::vector<float> prefixBottom, suffixTop;
        };
        struct ScrollLayout {
            const LNode* root = nullptr;
            const LNode* port = nullptr;
            const LNode* box = nullptr;
            float offset = 0, translation = 0, thumbDelta = 0;
            std::unordered_map<const LNode*, RowIndex> rows;
            std::unordered_map<const LNode*, int> layers;
            std::unordered_map<const LNode*, std::vector<SceneNode>> painted;
            size_t cachedNodes = 0;
        } projection;
        float contentDelta = 0;
        bool paintingRow = false;
        void VisitChildren(const LNode& n, SceneWriter& out);
        void VisitPlaced(const LNode& n, SceneWriter& out);
        int PanelLayer(const LNode& n) const;
        std::string viewportName;
        ScrollThumb thumb, fallbackThumb;
        std::function<std::optional<SlotRef>(const LNode&)> slotFinder;
        std::function<std::string(const LNode&)> widgetNamer;
        void ReadSlotTooltip(const SceneHit& hit, const LNode& slot);
        std::map<SceneHit, std::string> slotTooltips;
        std::optional<SlotRef> currentSlot;
        std::unordered_map<std::string, std::string> elements;
        const LNode* grouped = nullptr;

        size_t lastNodes = 0;
        std::unordered_map<std::string, CustomRenderer> renderers;
        std::vector<std::string> unknown;
    };

    // Marks where a pack shows the player, another actor or a part of the world, which the game draws.
    void RegisterPlayerPreviews(SceneEmitter& emitter);

}
