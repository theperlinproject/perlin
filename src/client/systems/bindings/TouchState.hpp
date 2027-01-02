#pragma once
#include "client/systems/bindings/KeyMapping.hpp"
#include "client/systems/bindings/UiArea.hpp"

#include <map>
#include <string>
#include <vector>

namespace perlin {
    struct TouchPlace {
        float x = -1.0f;
        float y = -1.0f;
        float scale = 1.0f;
        bool hidden = false;
        bool operator==(const TouchPlace&) const = default;
    };

    // A button of a resource pack that selects a hotbar slot, in GUI units.
    struct TouchSlotButton {
        float x = 0, y = 0, w = 0, h = 0;
        int slot = 0;
        bool operator==(const TouchSlotButton&) const = default;
    };

    struct TouchState {
        bool flying = false;
        bool inWater = false;
        bool riding = false;
        bool editing = false;
        // Only what moves a free camera, and the button that ends its flight.
        bool cameraOnly = false;
        float hudScale = 0;
        // Where the interface is. The buttons keep to it when the player chose it.
        UiArea area;
        bool keepsToArea = false;
        float hotbarScale = 1.f;
        float scale = 1.0f;
        float opacity = 0.85f;
        bool dpad = true;
        bool autoSprint = true;
        // The stick starts under the finger, anywhere in its half of the screen.
        bool floatingStick = false;
        int interaction = 0;
        float circleSize = 1.0f;
        float holdDelay = 0.4f;
        float breaking = 0;         // progress of the block that the player breaks, 0 to 1
        bool aimsAtNothing = false; // neither a block nor an entity within reach
        float dpadGap = 0.12f;
        bool debugButtons = true;
        bool hudHidden = false;
        bool leftHanded = false;
        bool invertY = false;
        bool circle = true;
        float sensitivity = 1.0f;
        std::map<std::string, TouchPlace> layout;
        std::vector<TouchSlotButton> slotButtons;
        KeyBindings bindings = DefaultBindings();
    };
}
