#pragma once
#include "ModPanel.hpp"
#include "ScriptEditor.hpp"
#include "client/ui/PauseMenu.hpp"
#include "SafeAreaPage.hpp"
#include "ScreenshotGallery.hpp"
#include "client/screen/PauseNavigation.hpp"
#include "ReportForm.hpp"
#include "ReportPicture.hpp"
#include "MyReports.hpp"
#include "options/SettingsPanel.hpp"
#include "client/screen/OverlayScreen.hpp"
#include "client/ui/Scene.hpp"
#include "client/ui/JavaAdvancements.hpp"
#include "client/ui/ModScreen.hpp"
#include "client/ui/Scrollbar.hpp"
#include "client/screen/ScreenHost.hpp"
#include "client/screen/screens/title/TitleScreen.hpp"
#include "client/systems/config/Options.hpp"
#include "client/systems/diagnostics/BenchmarkDriver.hpp"
#include "client/systems/diagnostics/LogSnapshot.hpp"
#include "client/systems/gfx/RenderContext.hpp"
#include "client/systems/mods/ModManager.hpp"
#include "client/systems/mods/ModUiRequest.hpp"
#include "client/systems/replay/ReplayController.hpp"
#include "client/systems/resources/ShaderPack.hpp"
#include <functional>
#include <memory>
#include "client/screen/Frame.hpp"
#include "client/systems/resources/PackInfo.hpp"
#include "client/systems/resources/ShaderPackCache.hpp"
#include "client/screen/screens/title/WardrobeState.hpp"
#include "client/systems/storage/CacheStorage.hpp"
#include <future>
#include <set>
#include <map>
#include <chrono>
#include <string>
#include <vector>
#include <string>
#include <vector>

namespace perlin::ui {
    class UiAssets;
    inline constexpr const char* kOptionsDoneId = "done";

    struct KeybindRow {
        bool header = false;
        std::string label, value;
        int color = 0;
        bool canReset = false;
    };
    struct KeybindLayout {
        float listTop = 32, listBottom = 0, pitch = 24, labelX = 0, keyX = 0, keyW = 75, resetX = 0,
              resetW = 50, doneX = 0, doneY = 0, doneW = 200, undoX = 0, undoW = 0;
        float contentH = 0, maxScroll = 0;
        float RowY(int i, float scroll) const {
            return listTop + 6.0f + static_cast<float>(i) * pitch - scroll;
        }
    };
    KeybindLayout ComputeKeybindLayout(int rows, int guiW, int guiH);
    Scrollbar KeybindScrollbar(const KeybindLayout& layout, float scroll, int guiW);
    ui::SceneDoc BuildKeybindsScreen(const std::vector<KeybindRow>& rows, const std::string& title,
                                     const std::string& done, const std::string& reset, float scroll,
                                     int guiW, int guiH, const std::string& undo = {}, bool canUndo = false);
    inline constexpr const char* kKeybindDoneId = "kbdone";
    inline constexpr const char* kKeybindUndoId = "kbundo";

    struct OptionsRow {
        std::string label;
        std::string value;
        float fraction = -1.0f;
        bool header = false;
        bool locked = false;
        bool wide = false;
        int tab = 0;
        std::string tip{};
        int impact = 0;
        std::string icon{};
        bool formatted = false;
    };

    struct OptionsLayout {
        int count = 0;
        std::vector<float> x, y, rowW;
        std::vector<char> visible;
        float w = 150.0f;
        float h = 20.0f;
        float doneX = 0, doneY = 0, doneW = 200.0f;
        float titleY = 15.0f;
        float listTop = 32.0f, listBottom = 0.0f, contentH = 0.0f, maxScroll = 0.0f;
        bool scrolling = false;
    };

    OptionsLayout ComputeOptionsLayout(const std::vector<OptionsRow>& rows, int guiW, int guiH, float scroll,
                                       int columns = 2);
    Scrollbar OptionsScrollbar(const OptionsLayout& layout, float scroll, int guiW);
    ui::SceneDoc BuildOptionsScreen(const std::vector<OptionsRow>& rows, const std::string& title,
                                    const std::string& done, float scroll, int guiW, int guiH, int hover = -1,
                                    int columns = 2);

    struct ListButton {
        std::string text;
        float w = 60.0f;
        bool enabled = true;
        int color = 0;
    };
    struct ListRow {
        bool header = false;
        std::string label, sub;
        int labelColor = 0;
        std::vector<ListButton> buttons;
    };
    struct ListLayout {
        float listTop = 32, listBottom = 0, pitch = 24, labelX = 0, rightX = 0, doneX = 0, doneY = 0,
              doneW = 200, contentH = 0, maxScroll = 0;
        float RowY(int i, float scroll) const {
            return listTop + 6.0f + static_cast<float>(i) * pitch - scroll;
        }
        float ButtonX(const ListRow& row, int index) const;
    };
    ListLayout ComputeListLayout(int rows, int guiW, int guiH);
    ui::SceneDoc BuildListScreen(const std::vector<ListRow>& rows, const std::string& title,
                                 const std::string& done, float scroll, int guiW, int guiH);

    struct WorldRow {
        enum class Kind { Section, Toggle, Segmented, Slider, Number, Button } kind = Kind::Section;
        std::string label, desc;
        bool on = false;
        std::vector<std::string> options;
        int selected = 0;
        float fraction = 0.0f;
        std::string value;
        bool editing = false;
        bool enabled = true;
    };
    struct WorldLayout {
        float panelX = 0, panelW = 0, listTop = 0, listBottom = 0, contentH = 0, maxScroll = 0, doneX = 0,
              doneY = 0, doneW = 200;
        std::vector<float> y, h;
    };
    WorldLayout ComputeWorldLayout(const std::vector<WorldRow>& rows, int guiW, int guiH, float scroll);
    ui::SceneDoc BuildWorldScreen(const std::vector<WorldRow>& rows, const std::string& title,
                                  const std::string& done, float scroll, int guiW, int guiH);

    struct PackEntry {
        std::string name, desc, icon;
        bool movable = false;
        bool canSelect = false, canUnselect = false, canUp = false, canDown = false, adjustable = false;
        bool removable = false;
    };
    struct PackScreenLayout {
        float panelW = 200, leftX = 0, rightX = 0, top = 36, bottom = 0, rowH = 36, btnY = 0, btnW = 200,
              openX = 0, doneX = 0;
        float maxScrollA = 0, maxScrollB = 0;
        float RowY(int i, float scroll) const {
            return top + 2.0f + static_cast<float>(i) * rowH - scroll;
        }
        // The button of a selected pack with settings of its own.
        static constexpr float kGear = 14, kGearY = 10;
        float GearX() const {
            return rightX + panelW - kGear - (maxScrollB > 0 ? 13.0f : 7.0f);
        }
        // The button that deletes a pack, at the left of the gear when there is one.
        float TrashX(bool selected, bool adjustable) const {
            if (selected)
                return GearX() - (adjustable ? kGear + 4.0f : 0.0f);
            return leftX + panelW - kGear - (maxScrollA > 0 ? 13.0f : 7.0f);
        }
    };
    // The question before a pack is deleted. It is not shown without a name.
    struct PackRemoval {
        std::string name, title, text, cancel, confirm;
    };
    struct PackRemovalLayout {
        float x, y, w, h = 84, buttonY, buttonW, cancelX, confirmX;
        PackRemovalLayout(int guiW, int guiH) : w(std::min(270.0f, static_cast<float>(guiW) - 14.0f)) {
            x = std::floor((static_cast<float>(guiW) - w) / 2.0f);
            y = std::floor((static_cast<float>(guiH) - h) / 2.0f);
            buttonY = y + 57.0f;
            buttonW = std::floor((w - 18.0f) / 2.0f);
            cancelX = x + 7.0f;
            confirmX = cancelX + buttonW + 4.0f;
        }
    };
    PackScreenLayout ComputePackScreenLayout(int available, int selected, int guiW, int guiH);
    ui::SceneDoc BuildPackScreen(const std::vector<PackEntry>& available,
                                 const std::vector<PackEntry>& selected, const std::string& title,
                                 const std::string& subtitle, const std::string& availableLabel,
                                 const std::string& selectedLabel, const std::string& open,
                                 const std::string& done, float scrollA, float scrollB, int guiW, int guiH,
                                 const PackRemoval& removal = {});

    struct ShaderScreenLayout {
        float colX = 0, colW = 300, listTop = 32, listBottom = 0, rowH = 22, contentH = 0, maxScroll = 0;
        float btnW1 = 0, row1Y = 0, row2Y = 0, openX = 0, settingsX = 0, thirdW = 0, cancelX = 0, applyX = 0,
              doneX = 0;
        float RowY(int i, float scroll) const {
            return listTop + 6.0f + static_cast<float>(i) * rowH - scroll;
        }
    };
    ShaderScreenLayout ComputeShaderScreenLayout(int rows, int guiW, int guiH);
    ui::SceneDoc BuildShaderScreen(const std::vector<std::string>& rows, int selectedRow, int toggleRow,
                                   const std::string& title, const std::string& subtitle,
                                   const std::string& dragText, const std::string& open,
                                   const std::string& settings, const std::string& cancel,
                                   const std::string& apply, const std::string& done, float scroll, int guiW,
                                   int guiH, const std::string& progressText = {}, float progress = -1.0f);

    SceneDoc BuildLogScreen(const std::vector<std::string>& lines, const std::string& status,
                            const std::string& copyLabel, bool canCopy, float scroll, int guiW, int guiH);

    ui::SceneDoc BuildPauseScreen(const PauseScreenText& text, int guiW, int guiH);

    struct WardrobeCard {
        std::string name;
        std::string img;
        bool selected = false;
    };
    struct WardrobeText {
        std::string title, skins, capes, addSkin, addCape, slim, slimOn, slimOff, done, dropHint, dragHint;
    };
    struct WardrobeLine {
        int kind = 0;
        int row = 0;
        float y = 0;
    };
    struct WardrobeLayout {
        float listX = 0, listW = 0, listTop = 0, listBottom = 0;
        float rightX = 0, rightW = 0;
        float prevX = 0, prevY = 0, prevW = 0, prevH = 0, nameY = 0, slimY = 0, slimX = 0, slimW = 0;
        float cardW = 44, cardH = 66, gap = 3, headH = 20, addW = 86, trashW = 20;
        int cols = 1;
        float doneX = 0, doneY = 0, doneW = 200, hintY = 0;
        int totalLines = 0, firstLine = 0, maxFirst = 0;
        std::vector<WardrobeLine> lines;
        float AddX() const {
            return listX + listW - addW;
        }
        float TrashX() const {
            return AddX() - 3.0f - trashW;
        }
        float ToggleW() const {
            return TrashX() - 4.0f - listX;
        }
        float CardX(int i) const {
            return listX + static_cast<float>(i % cols) * (cardW + gap);
        }
    };
    WardrobeLayout ComputeWardrobeLayout(int skinCards, int capeCards, bool skinOpen, bool capeOpen,
                                         int firstLine, int guiW, int guiH);
    ui::SceneDoc BuildWardrobeScene(const std::vector<WardrobeCard>& skins,
                                    const std::vector<WardrobeCard>& capes, bool skinOpen, bool capeOpen,
                                    int firstLine, const std::string& previewImg,
                                    const std::string& previewName, bool slim, bool canTrashSkin,
                                    bool canTrashCape, const WardrobeText& t, int guiW, int guiH);

    ui::SceneDoc BuildLanguageScreen(const std::vector<std::string>& rows, int selectedRow,
                                     const std::string& title, const std::string& subtitle,
                                     const std::string& done, float scroll, int guiW, int guiH);
}

namespace perlin::screen {
    struct OptionsModel;
    struct PauseFrame;

    struct PauseHost {
        Options& options;
        std::unique_ptr<RenderContext>& renderer;
        const std::string& runningRenderer;
        std::string& javaPackPending;
        replay::ReplayController& replay;
        TitleScreen& title;
        ui::UiAssets& uiAssets;
        mods::ModManager& manager;
        mods::UiRequest& modRequest;
        std::function<void(const std::string&)> toggleMod;
        std::function<bool()> benchmarkRunning;
        std::function<void(const bench::Settings&)> startBenchmark;
        std::function<void(bool)> setVersionMismatchNoAsk;
        std::function<void(bool)> toggleReplayRecording;
        std::function<void(ui::Hud&)> leaveToServerList;
        std::function<void()> commitTexturePacks;
        std::function<void()> applyTexturePacks;
        std::function<void()> applyShaderPack;
        std::function<bool()> discordSupported;
        std::function<bool()> updateSupported;
        std::function<void(const std::string&)> openUrl;
        std::function<bool(const char*)> pickFile;
        ShaderPackCache& packCache;
        std::function<std::string()> activeAccountId;
        std::function<void(const std::string&, const std::string&, const std::string&)> setAccountSkin;
        report::Sender& reports;
        const report::Setup& reportSetup;
        // in a singleplayer world, where leaving saves it ("Save and Quit to Title")
        std::function<bool()> inSingleplayer = [] {
            return false;
        };
        std::function<std::string()> activeJavaAuth = [] {
            return std::string();
        };
        std::function<void(std::shared_ptr<JavaWardrobe>, std::string, std::string)> loadJavaWardrobe = {};
        std::function<void(std::shared_ptr<JavaWardrobe>, std::string, JavaWardrobeChange)>
            applyJavaWardrobe = {};
        std::function<display::FullscreenModes()> fullscreenModes = [] {
            return display::FullscreenModes{};
        };
        std::function<std::vector<std::pair<int, std::string>>()> updateChoices;
        std::function<void(int)> selectUpdate;
        std::function<bool(std::function<void()>)> runWardrobeTask = {};
        std::function<void()> captureScreenshot = {};
        PackChoices* packChoices = nullptr;
        std::function<void(bool)> packSettingsChanged = {};
        report::History* reportHistory = nullptr;
        std::function<void()> saveReportHistory = {};
        std::function<void(const std::string& id)> deleteReport = {};
    };

    struct PackMenuInput {
        float gx = 0.0f, gy = 0.0f;
        bool click = false;
        float wheel = 0.0f;
    };

    struct PauseScreen : OverlayScreen {
        using Clock = std::chrono::steady_clock;
        using TimePoint = Clock::time_point;

        PauseScreen(Id id, Traits traits, const Host& host, const PauseHost& services)
            : OverlayScreen(id, traits), host(host), services(services) {}
        Claim Update(Frame& frame) override;
        void Leave(GameSession* live) override;
        void UpdatePauseScreen(ui::Hud& hud, GameSession* live, int fbW, int fbH);
        bool OnChatSettings() const {
            return view == pause_view::kOptions && (optionsUi.page == options_page::kChat ||
                                                    (panelSaved && optionsUi.page == options_page::kMain &&
                                                     panel.page == settings::Page::Chat));
        }

        // A text field of the report has the keyboard.
        bool WritesReport() const {
            return OnReport() && reportForm.Focused() != report_form::Field::None;
        }
        bool WantsKeyboard() const;
        // False unless a report is open and the file is a picture.
        bool TakeReportPicture(const std::string& path);

        settings::State panel;
        std::unique_ptr<Options> panelSaved;
        void BuildSettingsPanel(OptionsModel&, PauseFrame&);
        void UpdateSettingsPanel(OptionsModel&, PauseFrame&);
        void RestorePanelPage(settings::Page, const Options&, PauseFrame&);
        bool previewOpened = false, players = false;
        screenshots::Gallery gallery;
        void UpdateGallery(PauseFrame& f);
        // The page with the sliders for the edges of the screen. It goes back to where it was opened.
        void OpenSafeArea();
        int view = pause_view::kMenu;
        WardrobeState wardrobe;

        struct OptionsMenu {
            int drag = -1, page = options_page::kMain, sub = 0;
            std::string dragLabel;
            int bindCapture = -1, controlsTab = 0, bindDevice = 0;
            // The further key of the action that is bound, or -1 for its first one.
            int bindSlot = -1;
            bool bindWasCapturing = false;
            bool bindLeftArmed = false;
            struct BindUndo {
                int target = -1;
                int device = 0;
                std::string plugin, id;
                Binding previous;
                std::vector<Binding> alternates{};
            };
            std::vector<BindUndo> bindUndo;
            TimePoint bindStartedAt;
            bool touchEditing = false, touchEditHidden = false, touchEditSeen = false;
            float kbScroll = 0.0f, scroll = 0.0f;
            bool scrollDrag = false;
            float scrollGrab = 0.0f;
            int scrollKey = -1;
            int hoverRow = -1;
            int typingRow = -1;
            int typingKey = -1;
            std::string typingText;
            bool typingCommit = false;
            bool rightDown = false;
            TimePoint hoverSince;
            std::map<std::string, std::pair<int, double>> worldOverride;
            std::string signature;
        } optionsUi;

        struct PackMetaCacheEntry {
            std::string stamp;
            PackMeta meta;
        };
        struct PackMenu {
            float scrollActive = 0.0f, scrollAvailable = 0.0f, shaderScroll = 0.0f;
            float modScroll = 0.0f, modDetailScroll = 0.0f;
            ui::ScrollbarDrag scrollA, scrollB;
            int scrollPage = -1;
            std::string modSelected, modSearch;
            mod_panel::State browser;
            mod_panel::ScriptEditor script;
            std::string modTimingName, modTimingText;
            TimePoint modTimingAt{}, modIconCheck{};
            std::string shaderPending, metaStampDir;
            bool shaderPendingEnabled = false, shaderPendingInit = false;
            bool closeWhenLoaded = false, shaderLoadWatch = false;
            std::map<std::string, PackMetaCacheEntry> metaCache;
            std::map<std::string, std::string> modIconStamp;
            std::vector<std::string> foundCache;
            TimePoint foundAt;
            std::vector<std::string> pending;
            bool pendingInit = false;
            // The pack a player wants to delete, until the question is answered, and why it did not work.
            std::string removing, removeError;
            std::vector<std::string> modRowTips;
            // The pack whose settings page is open, and whether it has to open again for them.
            std::string adjusted;
            bool reopenAdjusted = false;
        } packUi;

        struct StorageMenu {
            storage::Inventory inventory;
            std::future<storage::Inventory> scan;
            std::set<std::string> selected, queued;
            bool initialized = false, confirming = false;
            float scroll = 0;
            ui::ScrollbarDrag drag;
            std::set<std::string> iconKeys;
            uint64_t iconRevision = 0;
            std::string status;
        } storageUi;

        struct LogMenu {
            diagnostics::LogSnapshot snapshot;
            std::vector<std::string> lines;
            bool initialized = false, dragging = false;
            float scroll = 0, lastY = 0;
            int width = -1;
            uint32_t fontVersion = 0;
            TimePoint nextRead{}, copiedUntil{};
            ui::ScrollbarDrag bar;
        } logUi;

    private:
        bool OnReport() const;
        void CloseReport(ui::Hud& hud);
        void SendReport();
        void UpdateReportPage(PauseFrame& f);
        void UpdateReportPicture(PauseFrame& f);
        void UpdateMyReports(PauseFrame& f);
        void ShowReport(ui::Hud& hud, int page);
        void CloseMyReports(ui::Hud& hud);
        int safeAreaBack = pause_view::kMenu, safeAreaDrag = -1;
        bool safeAreaReady = false; // the press that opened the page is over
        void UpdateSafeArea(PauseFrame& f);
        void CloseSafeArea(ui::Hud& hud);
        void UpdateLogsPage(PauseFrame& f);
        void UpdateStoragePage(PauseFrame& f, const PackMenuInput& in, OptionsModel* panelModel = nullptr);
        void BuildChatOptions(OptionsModel& m, PauseFrame& f);
        void BuildControlsOptions(OptionsModel& m, PauseFrame& f);
        void BuildJavaShaderSettingsOptions(OptionsModel& m, PauseFrame& f);
        void BuildKeyBindsOptions(OptionsModel& m, PauseFrame& f);
        void BuildMainOptions(OptionsModel& m, PauseFrame& f);
        void BuildModSettingsOptions(OptionsModel& m, PauseFrame& f);
        void BuildModsOptions(OptionsModel& m, PauseFrame& f);
        void BuildPerlinOptions(OptionsModel& m, PauseFrame& f);
        void BuildPackSettingsOptions(OptionsModel& m, PauseFrame& f);
        void OpenPackSettings(const std::string& name);
        void ClosePackSettings();
        void BuildResourcePacksOptions(OptionsModel& m, PauseFrame& f);
        void BuildShaderPacksOptions(OptionsModel& m, PauseFrame& f);
        void BuildShaderSettingsOptions(OptionsModel& m, PauseFrame& f);
        void BuildSkinOptions(OptionsModel& m, PauseFrame& f);
        void BuildSoundOptions(OptionsModel& m, PauseFrame& f);
        void BuildVideoOptions(OptionsModel& m, PauseFrame& f);
        void BuildWorldOptions(OptionsModel& m, PauseFrame& f);
        void LeavePackMenu(PauseFrame& f);
        void ListPacks(TimePoint now, const std::string& dir, bool allowMcpack);
        void OpenPackFolder(const std::string& dir);
        const PackMeta& PackMetaFor(const std::string& dir, const std::string& name);
        void UpdateKeybindPage(PauseFrame& f, OptionsModel* target = nullptr);
        void CommitPanelPacks();
        void ApplyDrafts();
        Options ShownOptions() const;
        void BuildProfilesPage(OptionsModel& m, PauseFrame& f);
        void LoadProfile(const std::string& name, PauseFrame& f);
        void SaveProfile();
        void KeepClosedPanel();
        void CaptureBinding(PauseFrame& f);
        void UndoBinding();
        void UpdateLanguagePage(PauseFrame& f, const PackMenuInput& in);
        void CloseModEditor();
        void UpdateModPanel(PauseFrame&, const PackMenuInput&, const std::vector<const mods::ModInfo*>&,
                            const std::vector<ui::ModEntry>&, int, const ui::ModDetail&);
        void UpdateModsPage(PauseFrame& f, const PackMenuInput& in);
        void UpdateOptionsMenu(PauseFrame& f);
        void UpdatePackMenu(PauseFrame& f);
        void UpdatePauseMenu(PauseFrame& f);
        void UpdateJavaStatistics(PauseFrame& f);
        void CloseAdvancements(GameSession* live);
        void UpdateAdvancements(PauseFrame& f);
        void UpdateAdvancementList(PauseFrame& f);
        void UpdateAdvancementTree(PauseFrame& f);
        ui::AdvancementPanel advancementPanel;
        std::string advancementTab;
        float advancementScroll = 0;
        ui::ScrollbarDrag advancementDrag;
        float javaStatsScroll = 0;
        ui::ScrollbarDrag javaStatsDrag;
        void UpdateResourcePackPage(PauseFrame& f, const PackMenuInput& in);
        void UpdateShaderPackPage(PauseFrame& f, const PackMenuInput& in);
        const Binding& BindingOf(Action a) const {
            return optionsUi.bindDevice == 1 ? services.options.GetPadKey(a) : services.options.GetKey(a);
        }
        std::vector<Binding>& AlternatesOf(Action a) {
            return services.options.alternateKeys[static_cast<size_t>(a)];
        }
        void RememberBinding(Action a) {
            optionsUi.bindUndo.push_back(
                {static_cast<int>(a), optionsUi.bindDevice, {}, {}, BindingOf(a), AlternatesOf(a)});
            if (optionsUi.bindUndo.size() > 64)
                optionsUi.bindUndo.erase(optionsUi.bindUndo.begin());
        }
        void StartCapture(int device, int action, int slot = -1);
        void StoreCaptured(Action a, const Binding& key);
        void SetBindingOf(Action a, const Binding& b) {
            if (!(BindingOf(a) == b))
                RememberBinding(a);
            if (optionsUi.bindDevice == 1)
                services.options.SetPadKey(a, b);
            else
                services.options.SetKey(a, b);
        }
        void UpdateWardrobe(PauseFrame& f);

        report_form::Form reportForm;
        report_form::PicturePage reportPicture;
        report::Draft reportTried;
        ui::Scene reportScene;
        struct {
            std::vector<report::Past> shown;
            bool open = false, news = false;
            std::string asked; // the report that may be deleted with the next press
            float scroll = 0;
            float grabbedY = 0, lastY = 0; // of a finger or the mouse
        } myReports;

        const Host& host;
        const PauseHost& services;
    };
}
