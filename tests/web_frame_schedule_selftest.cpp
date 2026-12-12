#include "client/platform/web/WebFrameSchedule.hpp"
#include <cassert>
using namespace perlin::web_detail;
int main() {
    assert((ChooseSchedule(true, 0, false, false) == Schedule{ScheduleMode::Refresh, 1}));
    assert((ChooseSchedule(false, 0, false, false) == Schedule{ScheduleMode::Immediate, 0}));
    assert((ChooseSchedule(false, 0, true, false) == Schedule{ScheduleMode::Timer, 1}));
    assert(ChooseSchedule(false, 120, false, false).mode == ScheduleMode::Timer);
    assert(FrameCap(0, 30, true, false, false) == 30);
    assert(FrameCap(144, 30, true, false, false) == 30);
    assert(FrameCap(144, 30, false, true, false) == 5);
    assert(FrameCap(0, 30, false, false, false) == 0);
    assert(FrameCap(60, 30, true, true, true) == 0);
}
