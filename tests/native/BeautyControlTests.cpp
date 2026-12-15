#include "BeautyControls.h"
#include <iostream>
#include <stdexcept>

using namespace pottrace::beauty;
void check(bool test, const char* why) {
    if (!test) throw std::runtime_error(why);
}
int main() {
    try {
        const Settings original{0,0,0};
        BeautyControls panel;
        check(!panel.take(1,0), "sent without player");
        panel.bind({1,10});
        auto first = panel.take(1,0);
        check(first && first->settings == original, "effect on by default");
        panel.enable(true);
        auto active = panel.take(1,100);
        check(active && active->settings == Settings{20,8,0}, "natural preset");
        panel.select(Preset::Clear);
        check(panel.settings() == Settings{12,18,3}, "clear preset");
        panel.select(Preset::Soft);
        check(panel.settings() == Settings{35,10,5}, "soft preset");
        auto soft = panel.take(1,200);
        check(soft && soft->revision > active->revision, "preset not immediate");
        check(panel.adjust({42,9,-12}), "adjust");
        check(!panel.take(1,1000), "events not coalesced");
        check(!panel.adjust({-5,9,0}) && panel.settings() == Settings{42,9,-12}, "invalid value accepted");
        check(panel.adjust({43,8,-12}), "second adjust");
        auto drag = panel.take(1,17000);
        check(drag && drag->settings == Settings{43,8,-12}, "latest value not sent");
        check(!panel.take(1,17001), "sent idle parameter");
        panel.adjust({44,8,-12});
        auto released = panel.take(1,17002,true);
        check(released && released->settings == Settings{44,8,-12}, "missing final value");
        panel.compare(true);
        auto held = panel.take(1,34002);
        check(held && held->settings == original, "comparison");
        panel.compare(false);
        auto restored = panel.take(1,34003);
        check(restored && restored->settings == released->settings, "focus loss did not restore");
        auto next = panel.take(2,34004);
        check(next && next->frame == 2 && next->settings == released->settings, "new frame ignored");
        check(!panel.take(1,35000,true), "stale frame");
        panel.bind({1,11});
        auto switched = panel.take(1,36000);
        check(switched && switched->settings == original, "default carry");
        panel.enable(true);
        panel.carry(true);
        panel.bind({1,12});
        auto carried = panel.take(1,37000);
        check(carried && carried->target == Target{1,12} && carried->settings == released->settings,
            "lost same-instance settings");
        panel.bind({2,1});
        auto other = panel.take(1,38000);
        check(other && other->settings == original, "carried across players");
        panel.enable(true);
        panel.bind({2,2});
        auto reset = panel.take(1,39000);
        check(reset && reset->settings == original, "carried after switching target");
        panel.enable(true);
        panel.disconnect();
        check(!panel.take(1,40000,true), "sent after controller exit");
        panel.bind({3,1});
        panel.enable(true);
        check(panel.adjust({20,8,0,true,false,22,15}), "cannot enable local face processing");
        panel.select(Preset::Soft);
        check(panel.settings()==Settings{35,10,5,true,false,22,15}, "preset overwrote geometry");
        check(!panel.adjust({10,0,0,true,false,0,-1}), "negative eye size");
        panel.compare(true);
        check(panel.take(1,1)->settings==original, "comparison leaked geometry");
        std::cout << "Beauty control tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
