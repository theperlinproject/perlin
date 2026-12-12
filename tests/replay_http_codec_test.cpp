#include "client/systems/replay/ReplayHttpCodec.hpp"
#include "util/JsonValue.hpp"
#include <cstdlib>
#include <iostream>
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            std::cerr << "Failed at line " << __LINE__ << '\n';                                              \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (0)
int main() {
    using namespace perlin;
    using namespace replay::http;
    abi::ReplayActionData a;
    CHECK(!ReadAction("{}", a));
    CHECK(!ReadAction(R"({"action":-1})", a));
    CHECK(!ReadAction(R"({"action":2,"path":3})", a));
    CHECK(!ReadAction(R"({"action":8,"exportSettings":{"width":1e100}})", a));
    CHECK(!ReadAction(R"({"action":6,"timeline":{"camera":[false]}})", a));
    CHECK(ReadAction(
        R"({"action":8,"exportSettings":{"container":"png","width":1280,"height":720,"fps":30}})", a));
    CHECK(a.action == abi::ReplayAction::ExportStart && a.exportSettings.container == "png" &&
          a.exportSettings.width == 1280 && a.exportSettings.fps == 30);
    CHECK(ReadAction(
        R"({"action":6,"timeline":{"camera":[{"timeMs":2000,"x":3.5,"fov":75}],"speed":[{"value":2}],"freezeTimeOfDay":true}})",
        a));
    CHECK(a.timeline.camera.size() == 1 && a.timeline.camera[0].fov == 75 && a.timeline.freezeTimeOfDay);
    abi::ReplayActionData b;
    CHECK(ReadAction("{\"action\":6,\"timeline\":" + WriteTimeline(a.timeline) + "}", b));
    CHECK(b.timeline.camera[0].x == 3.5 && b.timeline.speed[0].value == 2 && b.timeline.freezeTimeOfDay);
    json::Value j;
    std::string error;
    abi::ReplayCommandInfo result{1, true, true, "", "example.perlinreplay"};
    CHECK(json::Value::Parse(WriteResult(result), j, error) && j.Find("done")->BoolOr(false));
    abi::ReplayStateInfo state;
    state.exportState = abi::ReplayExportState::Succeeded;
    state.framesWritten = 100;
    CHECK(json::Value::Parse(WriteState(state), j, error) && j.Find("framesWritten")->NumberOr(0) == 100 &&
          j.Find("exportState")->NumberOr(0) == 2);
}
