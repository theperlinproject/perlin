#include "world/movement/java/1.12.2/Physics.hpp"
#include "world/movement/java/1.12.2/Interaction.hpp"
#include "world/movement/java/1.12.2/Collision.hpp"
#include <cstdlib>
#include <iostream>
#include <map>
using namespace perlin::physics;
namespace old = perlin::physics::java189;
namespace modern = perlin::physics::java1122;
int checks = 0;
void Check(bool value, const char* msg) {
    ++checks;
    if (!value) { std::cerr << "FAIL: " << msg << '\n'; std::exit(1); }
}
struct Terrain final : World {
    std::map<std::array<int,3>, uint16_t> blocks;
    uint16_t Raw(int x, int y, int z) const {
        auto it = blocks.find({x,y,z});
        return it == blocks.end() ? 0 : it->second;
    }
    BlockShape Query(int x, int y, int z) const override {
        return modern::Collision(Raw(x,y,z), x,y,z, [&](int a,int b,int c) { return Raw(a,b,c); });
    }
};
int main() {
    bool sprint = true;
    int duration = 600, tap = 0;
    for (int i=0;i<800;++i) {
        modern::UpdateSprint(sprint, duration, tap, false, true, 1, true, false, false, true, false, false);
        Check(sprint && duration == 0, "1.12 sprint has no expiration timer");
    }
    Check(modern::UpdateSprint(sprint,duration,tap,false,true,0,true,false,false,true,false,false) && !sprint,"sprint ends when forward released");
    Check(modern::CanStartElytra(true,false,false,-.1,false,false,true,430), "usable elytra");
    Check(!modern::CanStartElytra(true,false,false,-.1,false,false,true,431), "broken elytra");
    Check(!modern::CanStartElytra(true,true,false,-.1,false,false,true,0), "jump rising edge");
    Check(!modern::CanStartElytra(true,false,false,.1,false,false,true,0), "no activation ascending");
    Check(!modern::CanStartElytra(true,false,false,-.1,true,false,true,0), "no activation in creative flight");
    Terrain world;
    State s; s.x=s.z=.5; s.y=10;
    Check(modern::ResizePose(s,world,true,false,false) && s.collisionHeight == 1.65f && modern::EyeHeight(s,true,false,false) == 1.62f-.08f,"sneak pose");
    world.blocks[{0,11,0}] = uint16_t((44<<4)|8);
    s.y=9.8; s.hasBox=false;
    Check(!modern::ResizePose(s,world,false,false,false) && s.collisionHeight == 1.65f,"cannot stand into a ceiling");
    world.blocks.clear();
    Check(modern::ResizePose(s,world,false,false,true) && s.collisionHeight == .6f && modern::EyeHeight(s,false,false,true) == .4f,"elytra pose");
    Check(modern::ResizePose(s,world,false,false,false) && s.collisionHeight == 1.8f,"stand again");
    State a; a.y=100; a.vx=.004;
    State b=a;
    old::Tick(a,{},world);
    modern::Tick(b,{},world,0,false,0);
    Check(a.x==0 && b.x>.0039,"version-specific velocity epsilon");
    State lev; lev.y=100; lev.fallDistance=4;
    modern::Tick(lev,{},world,0,false,1);
    Check(std::abs(lev.vy - .01 * double(.98f))<1e-10,"levitation gravity replacement");
    Check(lev.fallDistance == 0,"levitation clears fall distance");
    State flight; flight.y=100; flight.vz=1;
    modern::Tick(flight,{},world,0,true,0);
    Check(flight.gliding && flight.collisionHeight==.6f && flight.z>.98 && flight.vy<0 && flight.vy>-.03,"level elytra travel");
    State boosted; boosted.gliding=true; boosted.yaw=0;
    modern::BoostAttachedRockets(boosted,0,1);
    Check(std::abs(boosted.vz-.85)<1e-6 && std::abs(boosted.vy)<1e-8,"one attached rocket");
    modern::BoostAttachedRockets(boosted,0,1);
    Check(std::abs(boosted.vz-1.275)<1e-6,"two attached rocket ticks");
    const auto prevBoost=boosted.vz; boosted.gliding=false;
    modern::BoostAttachedRockets(boosted,0,5);
    Check(boosted.vz==prevBoost,"no boost outside gliding");
    const auto get=[](int,int,int){return uint16_t(0);};
    Check(old::LegacyCollision(60<<4,0,0,0,get).boxes[0].y1==1 && modern::Collision(60<<4,0,0,0,get).boxes[0].y1==.9375,"farmland version split");
    Check(modern::Collision(208<<4,0,0,0,get).boxes[0].y1==.9375,"grass path");
    Check(modern::Collision(205<<4,0,0,0,get).boxes[0].y1==.5,"purpur slab");
    Check(modern::Collision((205<<4)|8,0,0,0,get).boxes[0].y0==.5,"upper purpur slab");
    Check(modern::Collision(203<<4,0,0,0,get).boxes.size()>1,"purpur stair");
    Check(modern::Collision((198<<4)|4,0,0,0,get).boxes[0].x1==1,"horizontal end rod");
    Check(modern::Collision(217<<4,0,0,0,get).boxes.empty(),"structure void not solid");
    Check(modern::Collision(212<<4,0,0,0,get).friction==.98f,"frosted ice friction");
    Check(!modern::StartsUsing(276,20,false,false,false) && modern::StartsUsing(442,20,false,false,false),"shield replaces sword blocking");
    Check(modern::StartsUsing(432,20,false,false,false),"chorus fruit at full hunger");
    Check(!modern::StartsUsing(261,20,false,false,false) && modern::StartsUsing(261,20,false,false,true),"bow needs arrows");
    Check(modern::ThrowsOnClient(438,false) && !modern::ThrowsOnClient(438,true),"splash potion stack consumption");
    Check(modern::AirUseSucceeds(401,true) && !modern::AirUseSucceeds(401,false),"elytra rocket use");
    std::cout<<"java1122_physics_selftest: "<<checks<<" checks passed\n";
}
