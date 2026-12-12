#include "client/systems/replay/EditorCameraInput.hpp"
#include "client/systems/replay/ReplayPose.hpp"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <limits>

using namespace perlin::replay;
int main() {
    EditorCameraInput input;
    auto tick = [&](bool r, bool l, bool viewport, bool blocked, bool latched, bool captured,
                    bool wantCapture, bool wantLook) {
        const auto result = input.Update(r, l, viewport, blocked, latched, captured);
        assert(result.capture == wantCapture && result.look == wantLook);
    };
    // A press outside the viewport never acquires camera control on crossing it.
    tick(true, false, false, false, false, false, false, false);
    tick(true, false, true, false, false, false, false, false);
    tick(false, false, true, false, false, false, false, false);
    tick(true, false, true, false, false, false, true, false);
    tick(true, false, true, false, false, true, true, true);
    // Modal opens while RMB is down. Closing it must not resume camera control.
    tick(true, false, true, true, false, true, false, false);
    tick(true, false, true, false, false, true, false, false);
    tick(false, false, true, false, false, false, false, false);
    tick(true, false, true, false, false, false, true, false);
    tick(true, false, true, false, false, true, true, true);
    // Left-button interactions cancel camera control.
    tick(true, true, true, false, false, true, false, false);
    tick(true, false, true, false, false, true, false, false);
    tick(false, false, true, false, false, false, false, false);
    tick(false, false, true, false, true, false, true, false);
    tick(false, false, true, false, true, true, true, true);
    input.Cancel();
    tick(false, false, true, true, false, true, false, false);
    tick(false, false, true, false, false, false, false, false);
    const Pose feet{12, 64, -4, 90, -10, true};
    const auto eye = StartEyePose(feet);
    assert(eye.known && std::abs(eye.y - (64 + perlin::kPlayerEyeHeight)) < .0001f);
    assert(eye.x == feet.x && eye.z == feet.z && eye.yaw == feet.yaw && eye.pitch == feet.pitch);
    assert(StartEyePose({}).y == 0);
    Record auth{Dir::ToServer, 10, 144, std::vector<uint8_t>(20)};
    float data[] = {-10, 90, 12, eye.y, -4};
    std::memcpy(auth.body.data(), data, sizeof data);
    Pose out{};
    assert(ReadAuthInputPose(auth, out));
    assert(out.y == eye.y && out.yaw == 90 && out.pitch == -10);
    auth.body.resize(19);
    assert(!ReadAuthInputPose(auth, out));
    auth.body.resize(20);
    data[3] = std::numeric_limits<float>::quiet_NaN();
    std::memcpy(auth.body.data(), data, sizeof data);
    assert(!ReadAuthInputPose(auth, out));
    auth.dir = Dir::ToClient;
    assert(!ReadAuthInputPose(auth, out));
    std::puts("replay camera ownership and pose tests passed");
}
