#pragma once
#include "MapImageGenerator.h"
#include <algorithm>
#include <cmath>
#include <random>
#include <string>
#include <vector>

namespace village_growth {
// Says what some homes are used for (shop, church, ...). This is plan metadata
// only: layout and building models stay as they are. Each use is drawn on its
// own, so wealth tilts the chances but never decides them.
inline void AssignFacilities(MapPlan& plan) {
    const int w=plan.width;
    const bool urban=plan.type=="town";
    const double wealth=plan.countryWealth;
    const std::string& site=plan.settlementSite;
    for(auto&r:plan.regions)r.facility.clear();

    double cx=w*.5,cy=plan.depth*.5;
    for(const auto&m:plan.markers)if(m.kind=="village_center"){cx=m.x;cy=m.y;}
    int mainRoads=0,mainWidth=0;
    for(const auto&r:plan.regions)if(r.kind=="village_main_road"){++mainRoads;mainWidth=std::max(mainWidth,r.width);}
    std::vector<int> water;
    for(int i=0;i<static_cast<int>(plan.biomes.size());++i) {
        const auto b=plan.biomes[i];
        if(b==RIVER||b==LAKE||b==TOWN_SEA)water.push_back(i);
    }

    // Only south-facing homes can be walked into comfortably.
    struct Home { std::size_t region;double center,water;bool onMain,large;int area; };
    std::vector<Home> homes;
    for(const auto&m:plan.markers) {
        if(m.kind!="asset_approach")continue;
        for(std::size_t i=0;i<plan.regions.size();++i) {
            const auto&r=plan.regions[i];
            if(r.kind!="asset_plot"||r.id!=m.id||m.y<=r.y1||r.residentProfile=="village_head")continue;
            const double x=(r.x0+r.x1)*.5,y=(r.y0+r.y1)*.5;
            double shore=1e9;
            for(const int cell:water)shore=std::min(shore,std::hypot(cell%w-x,cell/w-y));
            const int width=r.x1-r.x0+1,depth=r.y1-r.y0+1;
            homes.push_back({i,std::hypot(x-cx,y-cy),shore,mainWidth>0&&r.frontageWidth>=mainWidth,
                std::max(width,depth)>12,width*depth});
        }
    }
    if(homes.empty())return;

    std::mt19937 rng(plan.seed^0x5f3759dfU);
    // Common (75), sometimes (40) or rare (10); a suitable site raises a use
    // one step and wealth moves it by 15 points either way.
    auto rolls=[&](int level,bool suits) {
        const int chances[4]={10,40,75,90};
        const int chance=std::clamp(chances[std::min(3,level+(suits?1:0))]+
            (wealth<1.15?-15:wealth>=2.0?15:0),5,95);
        return static_cast<int>(rng()%100)<chance;
    };
    const bool waterside=site=="coast"||site=="river"||site=="lake",oasis=site=="oasis",crossroads=mainRoads>=4;
    struct Use { const char* name;bool wanted; };
    const bool shop=urban||rolls(1,oasis);
    std::vector<Use> uses{
        {"tavern",rolls(urban?2:1,crossroads)},
        {"inn",rolls(urban?2:0,crossroads||oasis)},
        {"church",rolls(urban?2:1,false)},
        {"warehouse",rolls(1,waterside)},
        {"mansion",rolls(urban?1:0,false)},
        {"hospital",rolls(urban?1:0,false)},
    };
    if(!urban)uses.push_back({"shop",shop});
    std::shuffle(uses.begin(),uses.end(),rng);
    if(urban) {
        // A town always trades; richer ones keep more shops.
        uses.insert(uses.begin(),{"shop",true});
        const int low=wealth>=2.0?2:1,high=wealth<1.15?2:wealth<2.0?3:4;
        for(int extra=low+static_cast<int>(rng()%(high-low+1));extra>1;--extra)uses.push_back({"shop",true});
    }

    // Homes stay the majority.
    int room=std::max(1,static_cast<int>(homes.size())/2);
    for(const auto&use:uses) {
        if(!use.wanted||room<=0)continue;
        const std::string name=use.name;
        // Lower is a better spot for this use.
        auto score=[&](const Home&h) {
            if(name=="shop")return h.center;
            if(name=="tavern"||name=="inn")return (h.onMain?0.:1000.)+h.center;
            if(name=="church")return urban?h.center:-h.center;
            if(name=="warehouse")return water.empty()?-h.center:h.water;
            if(name=="mansion")return (h.large?0.:1000.)-h.center;
            return 0.;
        };
        std::vector<std::pair<double,std::size_t>> open;
        for(std::size_t i=0;i<homes.size();++i)
            if(plan.regions[homes[i].region].facility.empty())open.push_back({score(homes[i]),i});
        if(open.empty())break;
        std::shuffle(open.begin(),open.end(),rng);
        std::stable_sort(open.begin(),open.end(),[](const auto&a,const auto&b){return a.first<b.first;});
        // Any of the three best spots; richer settlements lean to the biggest.
        std::size_t count=1;
        while(count<open.size()&&count<3&&open[count].first-open[0].first<200)++count;
        std::size_t pick=rng()%count;
        if(rng()%100<static_cast<unsigned>(std::clamp((wealth-.7)/1.8,0.0,1.0)*100))
            for(std::size_t i=0;i<count;++i)if(homes[open[i].second].area>homes[open[pick].second].area)pick=i;
        plan.regions[homes[open[pick].second].region].facility=name;
        --room;
    }
}
}
