#pragma once
#include "client/screen/OverlayScreen.hpp"
#include "client/screen/ScreenHost.hpp"
#include "client/screen/Frame.hpp"
#include <chrono>
#include <string>
#include <vector>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>
#include <string>
#include <memory>
#include <vector>

#include "client/systems/input/InputManager.hpp"
#include "client/ui/JsonUi.hpp"
#include "client/ui/FormInteraction.hpp"
#include "client/systems/multiplayer/DduiState.hpp"
#include "client/ui/Scene.hpp"
#include "client/ui/SceneEmit.hpp"
#include "client/ui/UiLayout.hpp"
#include "client/screen/screens/books/BookScreen.hpp"

namespace perlin::ui {
    struct FormElement {
        enum class Kind {
            Label,
            Header,
            Divider,
            Input,
            Toggle,
            Slider,
            StepSlider,
            Dropdown,
            Button,
            Spacer
        };
        Kind kind = Kind::Label;
        std::string text, placeholder, value, wirePath, description;
        bool visible = true, disabled = false;
        bool flag = false;
        double number = 0, min = 0, max = 1, step = 1;
        int index = 0;
        std::vector<std::string> options;
        std::vector<double> optionValues;
        mutable float trackX = 0, trackW = 0;
    };

    struct FormModel {
        enum class Type { Simple, Modal, Custom };
        uint32_t id = 0;
        Type type = Type::Simple;
        std::string title, content, button1, button2, submit;
        std::vector<FormButton> buttons;
        std::vector<FormElement> elements;
        bool ddui = false, showClose = true;
        int focus = -1;
        int openDropdown = -1;
    };

    inline constexpr const char* kFormCloseId = "close";

    class FormUi {
    public:
        FormUi();
        ~FormUi();
        void Reset();
        void Warm(const std::vector<std::string>& packDirs);
        bool Ready() const {
            return state.load() == 2;
        }
        uint64_t Revision() const {
            return revision;
        }
        bool WaitReady(int timeoutMs);
        bool Build(const FormModel& form, int guiW, int guiH, float scroll, SceneDoc& doc,
                   float& contentHeight, float& viewHeight);
        const std::string& Problem() const {
            return problem;
        }

        bool Building() const {
            return state.load() == 1;
        }

        bool ServerStyled() const {
            return Ready() && library.RootCount() > 3 &&
                   library.DefinedBefore("server_form", library.RootCount() - 3);
        }

        bool Animating() const {
            return anim.animating;
        }
        bool BeginExit() {
            if (anim.rootKey.empty())
                return false;
            anim.now = std::chrono::duration<double>(std::chrono::steady_clock::now() - animStart).count();
            anim.Fire("screen.exit_pop");
            return true;
        }
        bool ExitAnimating() const {
            return anim.TransitionActive("screen.exit_pop");
        }
        std::chrono::steady_clock::time_point ExitDeadline() const {
            const double duration = anim.now + anim.TransitionRemaining("screen.exit_pop");
            return animStart + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                   std::chrono::duration<double>(duration));
        }
        const SceneEmitter::ScrollThumb& Thumb() const {
            return emitter.Thumb();
        }
        void BeginForm() {
            anim = AnimHost{};
            buttonValidation = {};
            textValidation = {};
            animStart = std::chrono::steady_clock::now();
        }

    private:
        UiLibrary library;
        std::unique_ptr<Node> tree, modalTree;
        SceneEmitter emitter;
        FormContentGate buttonValidation, textValidation;
        UiServices services;
        AnimHost anim;
        std::unordered_map<std::string, json::Value> animCache;
        std::chrono::steady_clock::time_point animStart = std::chrono::steady_clock::now();
        std::string problem;
        std::thread worker;
        std::atomic<int> state{0};
        uint64_t revision = 0;
        std::string key;
    };

    bool FormImageBytes(const std::string& url, std::string& out);
    uint32_t FormImageVersion();
    bool FormDrag(FormModel& form, int index, float guiX);
    int FormSliderAt(const std::string& hoverId);
    bool ParseForm(uint32_t id, const std::string& json, FormModel& out);
    SceneDoc BuildFormScene(const FormModel& form, int guiW, int guiH, float scroll, float& contentHeight,
                            float& viewHeight);
    bool FormClick(FormModel& form, const std::string& id, std::string& response);

    bool FormDismissDropdown(FormModel& form, const std::string& hoverId);
    std::string FormCustomResponse(const FormModel& form);
    bool FormEdit(FormModel& form, const InputManager::Typed& t);
}

namespace perlin::screen {
    struct FormScreen : OverlayScreen {
        FormScreen(Id id, Traits traits, const Host& host) : OverlayScreen(id, traits), host(host) {}
        Claim Update(Frame& frame) override;

        ui::FormModel model;
        std::optional<ui::BookScreenModel> book;
        bool WantsBookKeyboard() const {
            return book && book->WantsKeyboard();
        }
        ui::FormUi ui;
        bool engine = false, engineFailed = false;
        uint64_t uiRevision = 0;
        float scroll = 0.0f, contentH = 0.0f, viewH = 0.0f;
        int dragSlider = -1;
        bool dragScroll = false;
        float dragScrollOffset = 0;
        std::chrono::steady_clock::time_point lastWarm, lastAnim;
        std::chrono::milliseconds animDelay{33};
        bool previewOpened = false, closing = false;

        std::optional<ui::DduiScreen> ddui;
        uint64_t dduiRevision = UINT64_MAX;

    private:
        void UpdateForm(ui::Hud& hud, GameSession* live, int fbW, int fbH);
        bool UpdateBook(ui::Hud& hud, GameSession* live, int fbW, int fbH);
        const Host& host;
    };
}
