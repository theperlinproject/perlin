#include "client/ui/FormInteraction.hpp"
#include <iostream>
using namespace perlin::ui;
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            std::cerr << "FAIL line " << __LINE__ << ": " #x "\n";                                           \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (false)
int main() {
    const std::vector<FormButton> rows{{"heading", "", "", "header"},
                                       {"play", "", "", "button"},
                                       {"separator", "", "", "divider"},
                                       {"settings", "", "", ""},
                                       {"info", "", "", "label"}};
    CHECK(FormButtonResponse(rows, 1) == 0);
    CHECK(FormButtonResponse(rows, 3) == 1);
    for (int i : {-1, 0, 2, 4, 5, 500})
        CHECK(!FormButtonResponse(rows, i));
    for (auto s : {"", "-1", "abc", "1x", "0:1", " 2", "999999999999999999999"})
        CHECK(!ParseFormIndex(s));
    CHECK(ParseFormIndex("0") == 0 && ParseFormIndex("42") == 42);
    const auto mapping = [](const char* s) {
        perlin::json::Value v;
        std::string error;
        if (!perlin::json::Value::Parse(s, v, error))
            std::abort();
        return PointerButtonMapping(v);
    };
    CHECK(!mapping(
        R"({"from_button_id":"button.controller_select","to_button_id":"button.form_button_click","mapping_type":"global","input_mode_condition":"gamepad_and_not_gaze"})"));
    CHECK(!mapping(R"({"from_button_id":"button.menu_select","ignored":true})"));
    CHECK(!mapping(R"({"input_mode_condition":"gamepad"})"));
    CHECK(mapping(
        R"({"from_button_id":"button.menu_select","to_button_id":"button.form_button_click","mapping_type":"pressed"})"));
    CHECK(mapping(R"({"from_button_id":"button.menu_ok","input_mode_condition":"not_gamepad"})"));
    std::cout << "form row validation, response indices and pointer mappings passed\n";
}
