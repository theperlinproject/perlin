#pragma once
#include "client/screen/screens/forms/FormScreen.hpp"
#include "client/ui/Scrollbar.hpp"

namespace perlin::ui {
    bool ParseDdui(const DduiScreen& screen, const json::Value& root, FormModel& model);
    json::Value DduiControlValue(const FormElement& e);
    Scrollbar FallbackFormScrollbar(int guiW, float contentHeight, float viewHeight, float scroll);
    std::string FormatFormNumber(double v);
}
