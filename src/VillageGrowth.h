#pragma once
#include "MapImageGenerator.h"
#include "SettlementAssetPolicy.h"
#include "SettlementCivic.h"
#include "SettlementFacilities.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <queue>
#include <random>
#include <string>

namespace village_growth {
struct Asset { int id,w,d,rotation,doorX,doorY,side,limitGroup,maxCount,residential; };
struct Point { int x,y; };
// Village paths are trodden, not surveyed: their edges bulge outward in small
// clumps. Only ground turns into road, so no route or lot changes.
inline void RoughenLanes(MapPlan& plan) {
    const int w=plan.width,d=plan.depth;
    std::vector<unsigned char> protect(plan.biomes.size(),0);
    for(const auto&r:plan.regions) {
        if(r.kind!="asset_plot"&&r.kind!="village_open_space"&&r.kind!="settlement_facility"&&r.kind!="asset_bridge")continue;
        for(int y=std::max(0,r.y0-1);y<=std::min(d-1,r.y1+1);++y)
            for(int x=std::max(0,r.x0-1);x<=std::min(w-1,r.x1+1);++x)protect[y*w+x]=1;
    }
    for(int pass=0;pass<2;++pass) {
        const auto before=plan.biomes;
        for(int y=4;y<d-4;++y)for(int x=4;x<w-4;++x) {
            const int i=y*w+x;const auto b=before[i];
            if((b!=PLAIN&&b!=DESERT&&b!=FOREST)||protect[i]||(!plan.settlementMask.empty()&&!plan.settlementMask[i]))continue;
            if(before[i-1]!=ROAD&&before[i+1]!=ROAD&&before[i-w]!=ROAD&&before[i+w]!=ROAD)continue;
            std::uint32_t noise=plan.seed^(static_cast<std::uint32_t>(x/3)*73856093U)^
                (static_cast<std::uint32_t>(y/3)*19349663U)^(static_cast<std::uint32_t>(pass)*83492791U);
            noise^=noise>>16;noise*=0x7feb352dU;noise^=noise>>15;noise*=0x846ca68bU;noise^=noise>>16;
            if(noise%100<(pass?20U:50U))plan.biomes[i]=ROAD;
        }
    }
}

// Village lanes give way to the homes on them: a street leans toward a home
// that stands back and wanders a little elsewhere, two columns at a time. It
// only takes ground it can use, and door paths and street markers follow it.
inline void BendLanes(MapPlan& plan,std::vector<int>& rank,std::vector<int>& roadId,int width) {
    const int w=plan.width,d=plan.depth,reach=width-1;
    std::vector<unsigned char> lot(plan.biomes.size(),0);
    for(const auto&r:plan.regions) {
        if(r.kind!="asset_plot"&&r.kind!="village_open_space"&&r.kind!="settlement_facility"&&r.kind!="asset_bridge")continue;
        for(int y=std::max(0,r.y0-1);y<=std::min(d-1,r.y1+1);++y)
            for(int x=std::max(0,r.x0-1);x<=std::min(w-1,r.x1+1);++x)lot[y*w+x]=1;
    }
    const auto ground=static_cast<std::uint8_t>(plan.settlementSite=="oasis"?DESERT:PLAIN);
    for(auto&street:plan.regions) {
        if(street.kind!="village_middle_road"||street.y1-street.y0+1!=width||street.x1-street.x0+1<width*4)continue;
        const int x0=street.x0,y0=street.y0,id=street.id,columns=street.x1-x0+1,blocks=(columns+1)/2;
        auto other=[&](int i){return rank[i]>0&&roadId[i]!=id;};
        // A path from a home facing east or west runs into the end of the street.
        auto path=[&](int i){return rank[i]==0&&plan.biomes[i]==ROAD;};
        // Junctions, the plaza, bridges and such entrances stay where they were laid.
        std::vector<unsigned char> fixed(columns,0);
        for(int c=0;c<columns;++c) {
            bool held=false;
            for(int y=y0-1;y<=y0+width;++y) {
                const int i=y*w+x0+c;
                const bool strip=y>=y0&&y<y0+width;
                // A street carried on from this one joins it end to end.
                held|=other(i)||(strip&&(other(i-1)||other(i+1)||path(i-1)||path(i+1)||
                    rank[i]!=width||plan.biomes[i]==BRIDGE));
            }
            if(held)for(int k=std::max(0,c-2);k<=std::min(columns-1,c+2);++k)fixed[k]=1;
        }
        // Whether the whole street width, with two clear rows beside it, fits
        // `shift` rows away.
        auto fits=[&](int x,int shift) {
            for(int y=y0+shift-2;y<y0+shift+width+2;++y) {
                if(y<1||y>=d-1)return false;
                const int i=y*w+x;
                if(other(i))return false;
                if(y<y0+shift||y>=y0+shift+width)continue;
                const auto b=plan.biomes[i];
                if(lot[i]||(b!=PLAIN&&b!=DESERT&&b!=FOREST&&b!=ROAD))return false;
                if(!plan.settlementMask.empty()&&!plan.settlementMask[i])return false;
            }
            return true;
        };
        std::vector<int> low(blocks,-reach),high(blocks,reach);
        for(int c=0;c<columns;++c) {
            int up=0,down=0;
            if(!fixed[c]) {
                while(up<reach&&fits(x0+c,-up-1))++up;
                while(down<reach&&fits(x0+c,down+1))++down;
            }
            low[c/2]=std::max(low[c/2],-up);high[c/2]=std::min(high[c/2],down);
        }
        // Neighbouring blocks differ by one row at most, so the lane never breaks.
        for(int b=1;b<blocks;++b){low[b]=std::max(low[b],low[b-1]-1);high[b]=std::min(high[b],high[b-1]+1);}
        for(int b=blocks-2;b>=0;--b){low[b]=std::max(low[b],low[b+1]-1);high[b]=std::min(high[b],high[b+1]+1);}
        auto knot=[&](int k) {
            std::uint32_t mix=plan.seed^(static_cast<std::uint32_t>(id)*73856093U)^(static_cast<std::uint32_t>(k)*19349663U);
            mix^=mix>>16;mix*=0x7feb352dU;mix^=mix>>15;mix*=0x846ca68bU;mix^=mix>>16;
            return static_cast<int>(mix%(2*reach+1))-reach;
        };
        std::vector<int> pull(columns,0),homes(columns,0);
        for(const auto&m:plan.markers) {
            if(m.kind!="asset_approach"||m.x<x0||m.x>=x0+columns||m.y<y0||m.y>=y0+width)continue;
            for(const auto&r:plan.regions) {
                if(r.kind!="asset_plot"||r.id!=m.id)continue;
                const bool north=m.y==y0;
                const int yard=north?y0-r.y1-1:r.y0-y0-width;
                const int lean=std::clamp(yard-2,0,reach)*(north?-1:1);
                for(int x=std::max(x0,r.x0);x<=std::min(x0+columns-1,r.x1);++x){pull[x-x0]+=lean;++homes[x-x0];}
            }
        }
        std::vector<int> shift(columns,0);
        int previous=0;
        for(int b=0;b<blocks;++b) {
            const int c=b*2,next=std::min(columns-1,c+1);
            int target=knot(b/6)+(knot(b/6+1)-knot(b/6))*(b%6)/6;
            const int n=homes[c]+homes[next];
            if(n)target=static_cast<int>(std::lround(static_cast<double>(pull[c]+pull[next])/n));
            int from=low[b],to=high[b];
            if(b){from=std::max(from,previous-1);to=std::min(to,previous+1);}
            previous=std::clamp(target,from,to);
            shift[c]=shift[next]=previous;
        }
        // Door paths that have to grow once their end of the street moves away.
        std::vector<Point> paths;
        for(auto&m:plan.markers) {
            const bool street_side=m.kind=="asset_approach"||m.kind=="village_open_space_approach"||
                m.kind=="settlement_facility_access"||m.kind=="settlement_mayor";
            if(!street_side||m.x<x0||m.x>=x0+columns||m.y<y0||m.y>=y0+width)continue;
            const bool north=m.y==y0;
            const int edge=north?y0-1:y0+width;
            if(m.kind!="settlement_mayor"&&plan.biomes[edge*w+m.x]==ROAD&&rank[edge*w+m.x]==0) {
                for(int x=m.x;x<=std::min(x0+columns-1,m.x+1);++x) {
                    const int s=shift[x-x0];
                    if(north)for(int y=y0;y<y0+s;++y)paths.push_back({x,y});
                    else for(int y=y0+width+s;y<y0+width;++y)paths.push_back({x,y});
                }
            }
            // Routes are two cells wide: stand where both columns carry road.
            const int a=shift[m.x-x0],b=shift[std::min(columns-1,m.x+1-x0)];
            m.y+=north?std::max(a,b):std::min(a,b);
        }
        for(int c=0;c<columns;++c) {
            if(!shift[c])continue;
            for(int y=y0;y<y0+width;++y){const int i=y*w+x0+c;plan.biomes[i]=ground;rank[i]=0;roadId[i]=0;}
        }
        for(int c=0;c<columns;++c) {
            if(!shift[c])continue;
            for(int y=y0+shift[c];y<y0+shift[c]+width;++y){const int i=y*w+x0+c;plan.biomes[i]=ROAD;rank[i]=width;roadId[i]=id;}
        }
        for(const Point&p:paths)plan.biomes[p.y*w+p.x]=ROAD;
        const auto [north,south]=std::minmax_element(shift.begin(),shift.end());
        street.y0=y0+std::min(0,*north);street.y1=y0+width-1+std::max(0,*south);
    }
}

// `relax` asks for less when the request cannot be met: from 1 the mayor's
// house, equipment and some main roads are optional and the plaza may leave the
// water; from 2 the plaza is small; from 3 there is no equipment; 4 has local
// streets only. Road widths are never changed.
inline bool Grow(MapPlan& plan,const MapGenParams& params,int attempt,std::string& error,int relax=0) {
    auto get=[&](const std::string& key,int fallback) {
        auto i=params.extra.find(key); return i==params.extra.end()?fallback:static_cast<int>(std::lround(i->second));
    };
    const int w=plan.width,d=plan.depth,area=w*d;
    const bool urban=plan.type=="town";
    const int base=std::clamp(get("assetRoadWidth",2),2,6),mainWidth=base*4,middleWidth=base*2;
    const int mainCount=relax>=4?0:std::clamp(get("villageMainRoadCount",urban?4:3),0,4);
    const int target=std::clamp(get("assetPlotCount",urban?28:16),1,128);
    const int northKeep=std::clamp(get("northFacingHouseKeepPercent",10),0,100);
    const int sideKeep=std::clamp(get("sideFacingHouseKeepPercent",75),0,100);
    const bool civicEnabled=get("settlementCivicPlan",0)>0 && relax<3;
    const double wealth=settlement_civic::Wealth(plan,params);
    plan.countryWealth=wealth;
    std::mt19937 rng(params.seed+static_cast<unsigned>(attempt)*0x9e3779b9U);
    std::vector<Asset> assets;
    for(int i=0;i<get("assetCount",0);++i) {
        const auto k="asset"+std::to_string(i);
        if(get(k+"Category",0)!=0 || get(k+"DoorSide",-1)<0) continue;
        if(get("existingRoyalResidence",0) && get(k+"LimitGroup",0)==2)continue;
        Asset a{get(k+"Id",-1),get(k+"Width",0),get(k+"Depth",0),get(k+"Rotation",0),
            get(k+"DoorX",-1),get(k+"DoorY",-1),get(k+"DoorSide",-1),get(k+"LimitGroup",get(k+"Id",-1)+1000),get(k+"MaxCount",0),get(k+"Residential",0)};
        if(!SettlementBuildingOrientationAllowed(a.w,a.d,a.rotation,a.side))continue;
        if(a.id>=0 && a.w>=2 && a.d>=2 && a.doorX>=0 && a.doorY>=0 && a.doorX+1<a.w && a.doorY+1<a.d)
            assets.push_back(a);
    }
    if(assets.empty()) {error="Settlement growth needs front-facing buildings with identified exterior doors";return false;}
    std::vector<Asset> mayorAssets;
    if(civicEnabled&&wealth>=2.0){
        for (const auto& asset : assets) {
            const bool ordinaryResidence = asset.limitGroup == 0 || asset.limitGroup == asset.id + 1000;
            if (ordinaryResidence && asset.residential && asset.side == 2 && std::max(asset.w,asset.d) > 12)
                mayorAssets.push_back(asset);
        }
        std::stable_sort(mayorAssets.begin(),mayorAssets.end(),[](const auto&a,const auto&b){return a.w*a.d>b.w*b.d;});
        if(mayorAssets.empty()&&!relax){error="Wealth 2.0 requires a large residential asset with a south-facing exterior door";return false;}
    }
    std::shuffle(assets.begin(),assets.end(),rng);
    // Houses are drawn before any lot is taken: south-facing types are dealt in
    // turn from a shuffled deck, and the large ones are placed first. Otherwise
    // small homes fill every frontage and large ones never fit.
    auto isLarge=[](const Asset& a){return std::max(a.w,a.d)>12;};
    std::vector<Asset> smallTypes,largeTypes;
    for(const auto&a:assets) {
        if(a.side!=2)continue;
        auto& deck=isLarge(a)?largeTypes:smallTypes;
        if(std::none_of(deck.begin(),deck.end(),[&](const auto&t){return t.id==a.id;}))deck.push_back(a);
    }
    // Wealth sets the share of large houses: a tenth when poorest, half at
    // most. Without any small building there is nothing to make room for.
    const double largeShare=.1+.4*std::clamp((wealth-.7)/1.8,0.0,1.0);
    const bool shareApplies=std::any_of(assets.begin(),assets.end(),[&](const auto&a){return !isLarge(a);});
    auto largeAllowed=[&](int houses){return shareApplies?static_cast<int>(houses*largeShare+1e-9):houses;};
    std::vector<Asset> drawn;
    std::map<int,int> dealt;
    auto deal=[&](const std::vector<Asset>& deck,int count) {
        for(bool more=true;more;) {
            more=false;
            for(const auto&a:deck) {
                if(count<=0)break;
                if(a.maxCount>0 && dealt[a.limitGroup]>=a.maxCount)continue;
                ++dealt[a.limitGroup];drawn.push_back(a);--count;more=true;
            }
        }
    };
    auto draw=[&](int largeCount) {
        drawn.clear();dealt.clear();
        deal(largeTypes,largeCount);
        std::stable_sort(drawn.begin(),drawn.end(),[](const Asset&a,const Asset&b){return a.w*a.d>b.w*b.d;});
        deal(smallTypes,target-static_cast<int>(drawn.size()));
    };
    // Refills after the deck use compact types, which fit the leftover rows.
    const std::vector<Asset>& refill=shareApplies?smallTypes:largeTypes;
    std::vector<int> rank(area,0),roadId(area,-1),occupied(area,0);
    std::vector<MapPlanRegion> bridges;
    std::vector<unsigned char> bridgeEnvelope(area,0);
    for(auto r:plan.regions)if(r.kind=="asset_bridge"){
        r.parentId=-1;r.parentIndex=-1;bridges.push_back(r);
        for(int y=std::max(0,r.y0-2);y<=std::min(d-1,r.y1+2);++y)
            for(int x=std::max(0,r.x0-2);x<=std::min(w-1,r.x1+2);++x)bridgeEnvelope[y*w+x]=1;
    }
    auto ground=[&](int x,int y) {
        if(x<1||y<1||x>=w-1||y>=d-1) return false;
        const auto b=plan.biomes[y*w+x];
        return b==PLAIN||b==DESERT||b==FOREST||b==ROAD||b==BRIDGE||b==TOWN_PAVEMENT;
    };
    const bool forest = plan.settlementSite == "forest";
    // Forest openings are cut by the selected main roads, never inherited
    // from the terrain planner's historical approach paths.
    if (forest) for(int y=0;y<d;++y) for(int x=0;x<w;++x)
        if(x<4||y<4||x>=w-4||y>=d-4) plan.biomes[y*w+x]=TOWN_TREES;
    auto square=[&](int x,int y,int width,bool developed,bool clearing=false) {
        const int margin=clearing?0:1;
        if(x<margin||y<margin||x+width>w-margin||y+width>d-margin) return false;
        for(int yy=y;yy<y+width;++yy) for(int xx=x;xx<x+width;++xx)
            if(occupied[yy*w+xx] || (!ground(xx,yy)&&!(clearing&&plan.biomes[yy*w+xx]==TOWN_TREES)) ||
               (developed&&!plan.settlementMask.empty()&&!plan.settlementMask[yy*w+xx])) return false;
        return true;
    };
    // Waterfront settlements grow from a dry square touching the shoreline.
    std::vector<int> waterDistance(area,w+d);
    std::queue<int> water;
    for(int i=0;i<area;++i) if(plan.biomes[i]==RIVER||plan.biomes[i]==LAKE||plan.biomes[i]==TOWN_SEA) {
        waterDistance[i]=0;water.push(i);
    }
    while(!water.empty()) {
        int i=water.front();water.pop();
        for(Point p: {Point{i%w-1,i/w},Point{i%w+1,i/w},Point{i%w,i/w-1},Point{i%w,i/w+1}})
            if(p.x>=0&&p.y>=0&&p.x<w&&p.y<d && waterDistance[p.y*w+p.x]>waterDistance[i]+1) {
                waterDistance[p.y*w+p.x]=waterDistance[i]+1;water.push(p.y*w+p.x);
            }
    }
    const bool waterfront=plan.settlementSite=="oasis" || plan.settlementSite=="lake" ||
        plan.settlementSite=="river" || plan.settlementSite=="coast";
    const int plazaSize=get("settlementPlazaSize",relax>=2?(mainCount?mainWidth:middleWidth):
        mainWidth+(urban?8:4)+(waterfront&&mainCount==4?mainWidth:0));
    if (plazaSize < 2 || plazaSize > std::min(w, d)) {
        error = "Settlement plaza size must be between 2 and the shorter map dimension";
        return false;
    }
    Point center{-1,-1}; double best=-1e20;
    bool anyShore=false;
    auto findCenter=[&](){
    for(int y=plazaSize;y<d-plazaSize;y+=(waterfront?1:2)) for(int x=plazaSize;x<w-plazaSize;x+=(waterfront?1:2)) {
        if(!square(x-plazaSize/2,y-plazaSize/2,plazaSize,true)) continue;
        bool bridgeOverlap=false;
        for(int yy=y-plazaSize/2;yy<y-plazaSize/2+plazaSize;++yy)
            for(int xx=x-plazaSize/2;xx<x-plazaSize/2+plazaSize;++xx)bridgeOverlap|=bridgeEnvelope[yy*w+xx]!=0;
        if(bridgeOverlap)continue;
        if(get("preserveSettlementRoads",0)) {
            bool seedRoad=false;
            for(int yy=y-plazaSize/2;yy<y-plazaSize/2+plazaSize;++yy)for(int xx=x-plazaSize/2;xx<x-plazaSize/2+plazaSize;++xx)
                seedRoad|=plan.biomes[yy*w+xx]==ROAD || plan.biomes[yy*w+xx]==TOWN_PAVEMENT;
            if(!seedRoad)continue;
        }
        if(waterfront && !anyShore) {
            int shore=w+d;
            const int left=x-plazaSize/2,top=y-plazaSize/2;
            for(int k=0;k<plazaSize;++k) {
                shore=std::min({shore,waterDistance[top*w+left+k],waterDistance[(top+plazaSize-1)*w+left+k],
                    waterDistance[(top+k)*w+left],waterDistance[(top+k)*w+left+plazaSize-1]});
            }
            if(shore!=1)continue;
        }
        int room=0;
        for(int yy=std::max(1,y-20);yy<std::min(d-1,y+20);yy+=2)
            for(int xx=std::max(1,x-20);xx<std::min(w-1,x+20);xx+=2)
                if(ground(xx,yy)&&(plan.settlementMask.empty()||plan.settlementMask[yy*w+xx])) ++room;
        const double score=room*.35-(std::abs(x-w/2)+std::abs(y-d/2))*.6-
            std::min(40,std::abs(waterDistance[y*w+x]-12))*.3+std::uniform_real_distribution<double>(0,8)(rng);
        if(score>best) {best=score;center={x,y};}
    }
    };
    findCenter();
    if(center.x<0 && waterfront && !plan.settlementMask.empty()) {
        // A shorter inlet can leave the historic clearing inland. Extend it
        // over connected dry ground so the plaza can still touch the bank.
        std::queue<int> fringe;
        std::vector<int> steps(area,0);
        for(int i=0;i<area;++i) {
            if(!plan.settlementMask[i] || !ground(i%w,i/w)) continue;
            if((i%w>0 && !plan.settlementMask[i-1]) ||
                (i%w+1<w && !plan.settlementMask[i+1]) ||
                (i>=w && !plan.settlementMask[i-w]) ||
                (i+w<area && !plan.settlementMask[i+w])) fringe.push(i);
        }
        while(!fringe.empty()) {
            const int i=fringe.front();fringe.pop();
            if(steps[i]>=plazaSize*2) continue;
            for(const Point delta:{Point{-1,0},Point{1,0},Point{0,-1},Point{0,1}}) {
                const int x=i%w+delta.x,y=i/w+delta.y;
                if(!ground(x,y) || plan.settlementMask[y*w+x]) continue;
                const int next=y*w+x;
                plan.settlementMask[next]=1;
                steps[next]=steps[i]+1;
                fringe.push(next);
            }
        }
        findCenter();
    }
    if(center.x<0 && relax) {
        // Away from the water, then outside the cleared ground.
        anyShore=true;findCenter();
        if(center.x<0){plan.settlementMask.clear();findCenter();}
    }
    if(center.x<0) {error="No dry village center can fit the requested main-road width";return false;}
    plan.regions.clear();plan.markers.clear();
    const int px=center.x-plazaSize/2,py=center.y-plazaSize/2;
    auto inPlaza=[&](int x,int y) {return x>=px&&y>=py&&x<px+plazaSize&&y<py+plazaSize;};
    for(int y=py;y<py+plazaSize;++y) for(int x=px;x<px+plazaSize;++x) {
        plan.biomes[y*w+x]=urban?TOWN_PAVEMENT:ROAD; rank[y*w+x]=mainWidth;
    }
    plan.plazaEnabled=true;plan.plazaStyle=urban?"market_square":"founding_square";
    plan.regions.push_back({"village_center",0,px,py,px+plazaSize-1,py+plazaSize-1});
    plan.regions.back().growthStage=0;
    // Centre remains index zero for civic parent links; retained crossings follow it.
    plan.regions.insert(plan.regions.end(),bridges.begin(),bridges.end());
    plan.markers.push_back({"village_center",center.x,center.y,0});
    auto paint=[&](const std::vector<Point>& path,int width,int id) {
        int x0=w,y0=d,x1=0,y1=0;
        for(Point p:path) for(int dy=0;dy<width;++dy) for(int dx=0;dx<width;++dx) {
            int x=p.x+dx,y=p.y+dy,i=y*w+x;
            x0=std::min(x0,x);y0=std::min(y0,y);x1=std::max(x1,x);y1=std::max(y1,y);
            if(inPlaza(x,y)) continue;
            if(rank[i]<width) {rank[i]=width;roadId[i]=id;}
            if(plan.biomes[i]==RIVER) plan.biomes[i]=BRIDGE;
            else if(plan.biomes[i]!=BRIDGE) plan.biomes[i]=ROAD;
        }
        plan.regions.push_back({width==mainWidth?"village_main_road":"village_middle_road",id,x0,y0,x1,y1});
        auto& r=plan.regions.back();r.width=width;r.growthStage=width==mainWidth?1:2;
    };
    if(get("preserveSettlementRoads",0)) {
        const auto inherited=plan.biomes;
        for(int y=1;y<d-1;++y)for(int x=1;x<w-1;++x)if(inherited[y*w+x]==ROAD||inherited[y*w+x]==TOWN_PAVEMENT) {
            rank[y*w+x]=std::max(rank[y*w+x],base);
            const int sx=x-middleWidth/2,sy=y-middleWidth/2;
            if(square(sx,sy,middleWidth,true))for(int yy=sy;yy<sy+middleWidth;++yy)for(int xx=sx;xx<sx+middleWidth;++xx){
                rank[yy*w+xx]=std::max(rank[yy*w+xx],middleWidth);roadId[yy*w+xx]=0;
                if(!inPlaza(xx,yy))plan.biomes[yy*w+xx]=ROAD;
            }
        }
    }
    // Build a road BEFORE any houses. Wide-road footprints are checked at
    // every search node, so a centerline cannot squeeze through a narrow gap.
    auto route=[&](Point start,Point dir,int width,bool major,int maxLength) {
        std::vector<Point> path;
        if(!square(start.x,start.y,width,!major,major&&forest)) return path;
        const int parentWidth = std::max(width, rank[start.y*w+start.x]);
        // A river crossing needs dry full-width land at BOTH ends. Probe in
        // the street's direction, limiting bridge spans to 24 cells; lakes,
        // sea and roads running along the river never qualify.
        auto riverSquare=[&](int x,int y) {
            if(x<1||y<1||x+width>=w||y+width>=d) return false;
            for(int yy=y;yy<y+width;++yy) for(int xx=x;xx<x+width;++xx)
                if(!ground(xx,yy)&&plan.biomes[yy*w+xx]!=RIVER) return false;
            return true;
        };
        std::vector<signed char> crossingAllowed(area,-1);
        auto crossing=[&](int x,int y) {
            if(!major || !riverSquare(x,y)) return false;
            int i=y*w+x;
            if(crossingAllowed[i]>=0) return crossingAllowed[i]!=0;
            bool both=true;
            for(int sign : {-1,1}) {
                bool bank=false;
                for(int k=1;k<=24;++k) {
                    int xx=x+dir.x*k*sign, yy=y+dir.y*k*sign;
                    if(square(xx,yy,width,false)) {bank=true;break;}
                    if(!riverSquare(xx,yy)) break;
                }
                both=both&&bank;
            }
            crossingAllowed[i]=both?1:0;
            return both;
        };
        std::vector<int> prev(area,-1),distance(area,0);
        std::queue<int> q; const int s=start.y*w+start.x;
        q.push(s);prev[s]=s;int goal=-1;double goalScore=0;
        while(!q.empty()) {
            int i=q.front();q.pop();Point p{i%w,i/w};
            const int forward=(p.x-start.x)*dir.x+(p.y-start.y)*dir.y;
            const int sideways=std::abs((p.x-start.x)*dir.y-(p.y-start.y)*dir.x);
            const double score=waterfront?std::max(forward-sideways*.55,sideways*.25+forward*.1):forward-sideways*.55;
            const bool reachesEdge = !forest || !major ||
                (dir.x<0&&p.x==0)||(dir.x>0&&p.x+width==w)||
                (dir.y<0&&p.y==0)||(dir.y>0&&p.y+width==d);
            if(reachesEdge && square(p.x,p.y,width,!major,major&&forest) && (forward>=width*2 || (waterfront&&sideways>=width*2)) && score>goalScore) {goal=i;goalScore=score;}
            if(distance[i]>=maxLength) continue;
            for(Point step: {Point{0,-1},Point{1,0},Point{0,1},Point{-1,0}}) {
                Point n{p.x+step.x,p.y+step.y};
                if(!square(n.x,n.y,width,!major,major&&forest) && !crossing(n.x,n.y)) continue;
                const int ni=n.y*w+n.x;
                if(prev[ni]>=0) continue;
                const int f=(n.x-start.x)*dir.x+(n.y-start.y)*dir.y;
                if(f < -width) continue;
                bool blocked=false;
                if(major) for(int yy=n.y;yy<n.y+width&&!blocked;++yy) for(int xx=n.x;xx<n.x+width;++xx)
                    if(rank[yy*w+xx] && !inPlaza(xx,yy)) {blocked=true;break;}
                // A middle street leaves its parent; it must not travel
                // sideways along an existing road and merely relabel it.
                if(!major && f>parentWidth && rank[ni]>=middleWidth) blocked=true;
                if(blocked) continue;
                prev[ni]=i;distance[ni]=distance[i]+1;q.push(ni);
            }
        }
        if(goal<0) return path;
        for(int i=goal;;i=prev[i]) {path.push_back({i%w,i/w});if(i==s)break;}
        std::reverse(path.begin(),path.end());return path;
    };
    const Point dirs[4]={{0,-1},{1,0},{0,1},{-1,0}};
    // Vertical arms come first: they are the spines that east-west streets, and
    // therefore south-facing rows, branch from. Order: N/S, then E/W.
    const int turn=static_cast<int>(rng()%4);
    const int order[4]={turn%2?2:0,turn%2?0:2,turn/2?3:1,turn/2?1:3};
    bool opened[4]={};
    int id=1;
    auto openArm=[&](int direction,int width,bool major,int maxLength) {
        const Point dir=dirs[direction];
        Point start{center.x-width/2,center.y-width/2};
        if(dir.x>0)start.x=px+plazaSize-width;
        if(dir.x<0)start.x=px;
        if(dir.y>0)start.y=py+plazaSize-width;
        if(dir.y<0)start.y=py;
        const auto path=route(start,dir,width,major,maxLength);
        if(path.empty())return false;
        paint(path,width,id++);opened[direction]=true;
        if(major)plan.markers.push_back({"village_outbound_road",path.back().x,path.back().y,id-1});
        return true;
    };
    const auto bare=plan;const auto bareRank=rank;const auto bareRoadId=roadId;
    auto openMains=[&](const int (&sequence)[4]) {
        plan=bare;rank=bareRank;roadId=bareRoadId;id=1;
        std::fill(std::begin(opened),std::end(opened),false);
        int arms=0;
        for(int i=0;i<4 && arms<mainCount;++i) if(openArm(sequence[i],mainWidth,true,w+d)) ++arms;
        return arms>=mainCount;
    };
    bool mains=openMains(order);
    // Terrain can make vertical-first impossible; then take any rotation.
    for(int i=0;i<4 && !mains;++i) {
        const int rotated[4]={(turn+i)%4,(turn+i+(mainCount==2?2:1))%4,
            (turn+i+(mainCount==2?1:2))%4,(turn+i+3)%4};
        mains=openMains(rotated);
    }
    if(!mains) {
        if(!relax){error="Requested main roads cannot leave the village center on this terrain";return false;}
        openMains(order);
    }
    const bool noArms=std::none_of(std::begin(opened),std::end(opened),[](bool arm){return arm;});
    // A village without outward trading routes still needs local access.
    // These streets stay within the developed clearing and create no exits.
    if(mainCount==0 || noArms) {
        const int length=std::max(32,std::min(w,d)/2);
        for(int i=0;i<2;++i) openArm(order[i],middleWidth,false,length);
        if(!opened[0]&&!opened[2]) for(int i=2;i<4;++i) openArm(order[i],middleWidth,false,length);
    }
    int placed=0,openLots=0;
    std::map<int,int> facilityCounts;
    const int openLotBudget=std::max(1,(target+3)/4);
    bool needsMayor=!mayorAssets.empty(),civicReady=!civicEnabled;
    struct CivicFront {int x,y,side,width;double distance;};
    auto civicFronts=[&](){
        std::vector<CivicFront> result;
        for(int y=3;y<d-3;++y)for(int x=3;x<w-3;++x){
            const int width=rank[y*w+x];if(width<middleWidth)continue;
            if(std::hypot(x-center.x,y-center.y)>33)continue;
            for(int side=0;side<4;++side){const auto n=dirs[side];
                const double distance=std::hypot(x-(side==3)-center.x,y-(side==0)-center.y);if(distance>32)continue;
                if(rank[(y-n.y)*w+x-n.x])continue;
                if(rank[(y+(side%2))*w+x+(side%2==0)]!=width)continue;
                result.push_back({x,y,side,width,distance});
            }
        }
        std::stable_sort(result.begin(),result.end(),[](const auto&a,const auto&b){return a.distance<b.distance;});
        return result;
    };
    auto reserveCivicLot=[&](const CivicFront& f,int width,int depth,int doorX,int doorY,MapPlanRegion region,bool house){
        int x=f.x-doorX,y=f.y-doorY;
        if(f.side==0)y=f.y+3;if(f.side==1)x=f.x-width-2;
        if(f.side==2)y=f.y-depth-2;if(f.side==3)x=f.x+3;
        if(x<3||y<3||x+width+3>=w||y+depth+3>=d)return false;
        for(int yy=y-2;yy<y+depth+2;++yy)for(int xx=x-2;xx<x+width+2;++xx){
            const int at=yy*w+xx;
            if(occupied[at]||bridgeEnvelope[at]||rank[at]||!ground(xx,yy)||(!plan.settlementMask.empty()&&!plan.settlementMask[at]))return false;
        }
        int strongest=0;
        for(int yy=y-3;yy<=y+depth+2;++yy)for(int xx=x-3;xx<=x+width+2;++xx)strongest=std::max(strongest,rank[yy*w+xx]);
        if(strongest>f.width)return false;
        const bool park=region.kind=="village_open_space";
        for(int yy=y-2;yy<y+depth+2;++yy)for(int xx=x-2;xx<x+width+2;++xx){
            occupied[yy*w+xx]=1;
            plan.biomes[yy*w+xx]=static_cast<std::uint8_t>(urban&&!park?TOWN_STONE_FLOOR:(plan.settlementSite=="oasis"?DESERT:PLAIN));
        }
        if(house)for(int yy=y;yy<y+depth;++yy)for(int xx=x;xx<x+width;++xx)plan.biomes[yy*w+xx]=TOWN_WOOD_FLOOR;
        const int dx=x+doorX,dy=y+doorY;
        // Open ground is entered from anywhere, so a park gets no path.
        if(park){}
        else if(f.side%2==0){
            const int from=f.side==0?f.y:y+depth,to=f.side==0?y-1:f.y;
            for(int yy=from;yy<=to;++yy)for(int k=0;k<2;++k)plan.biomes[yy*w+dx+k]=ROAD;
        }else{
            const int from=f.side==3?f.x:x+width,to=f.side==3?x-1:f.x;
            for(int xx=from;xx<=to;++xx)for(int k=0;k<2;++k)plan.biomes[(dy+k)*w+xx]=ROAD;
        }
        region.x0=x;region.y0=y;region.x1=x+width-1;region.y1=y+depth-1;
        region.parentIndex=0;region.parentId=0;region.growthStage=0;region.frontageWidth=f.width;
        if(house){region.doorX=dx;region.doorY=dy;}
        const int index=static_cast<int>(plan.regions.size());plan.regions.push_back(region);
        const int ax=f.x-(f.side==3),ay=f.y-(f.side==0);
        MapPlanMarker access{house?"asset_approach":park?"village_open_space_approach":"settlement_facility_access",ax,ay,region.id};
        access.regionIndex=index;access.regionId=region.id;access.role=house?"village_head":region.role;plan.markers.push_back(access);
        if(house){
            MapPlanMarker home{"settlement_mayor",ax,ay,region.id};
            home.role="village_head";home.regionIndex=index;home.regionId=region.id;plan.markers.push_back(home);
        }
        return true;
    };
    auto prepareCivic=[&](){
        if(civicReady)return true;
        if(needsMayor){
            const auto fronts=civicFronts();
            for(const auto&a:mayorAssets){
                for(const auto&f:fronts){
                    if(f.side!=2)continue;
                    MapPlanRegion house{"asset_plot",placed};
                    house.role="MA"+std::string(a.id<10?"00":a.id<100?"0":"")+std::to_string(a.id);
                    house.rotation=a.rotation;house.residentProfile="village_head";house.livingArrangement="mayors_residence";
                    if(!reserveCivicLot(f,a.w,a.d,a.doorX,a.doorY,house,true))continue;
                    ++placed;++facilityCounts[a.limitGroup];needsMayor=false;break;
                }
                if(!needsMayor)break;
            }
            if(needsMayor)return false;
        }
        // All requested equipment is reserved as a unit, before ordinary
        // homes. Failed street trials must not leave half a civic centre.
        const auto beforePlan=plan;const auto beforeOccupied=occupied;
        const auto fronts=civicFronts();int number=0;
        const auto program=settlement_civic::Program(params,wealth);
        // All equipment shares one park at least as big as a house lot, so no
        // small plot is left holding nothing but a path. Larger pieces go first.
        std::vector<int> order(program.size());
        for(std::size_t i=0;i<order.size();++i)order[i]=static_cast<int>(i);
        std::stable_sort(order.begin(),order.end(),[&](int a,int b){return program[a].w*program[a].d>program[b].w*program[b].d;});
        for(const auto&f:fronts){
            if(f.distance>24)continue;
            const int rotation=(f.side+2)%4;
            std::vector<MapPlanRegion> items;
            int rowX=0,rowY=0,rowDepth=0,used=0;
            for(int index:order){
                const auto&object=program[index];
                const int width=rotation%2?object.d:object.w,depth=rotation%2?object.w:object.d;
                if(rowX&&rowX+width>16){rowY+=rowDepth+2;rowX=rowDepth=0;}
                MapPlanRegion item{"settlement_facility",90000+index};item.role=object.role;
                item.rotation=rotation;item.objectType=object.type;item.objectVariant=object.variant;item.objectHeight=object.h;
                item.x0=rowX;item.y0=rowY;item.x1=rowX+width-1;item.y1=rowY+depth-1;
                items.push_back(item);
                used=std::max(used,rowX+width);rowX+=width+2;rowDepth=std::max(rowDepth,depth);
            }
            const int width=std::max(12,used+2),depth=std::max(12,rowY+rowDepth+2);
            const int doorX=f.side==1?width-2:f.side==3?0:(width-2)/2;
            const int doorY=f.side==0?0:f.side==2?depth-2:(depth-2)/2;
            MapPlanRegion park{"village_open_space",95000};park.role="park";
            if(!reserveCivicLot(f,width,depth,doorX,doorY,park,false))continue;
            const int left=plan.regions.back().x0+(width-used)/2,top=plan.regions.back().y0+(depth-rowY-rowDepth)/2;
            for(auto item:items){
                item.x0+=left;item.x1+=left;item.y0+=top;item.y1+=top;
                item.parentIndex=0;item.parentId=0;item.growthStage=0;item.frontageWidth=f.width;
                const int index=static_cast<int>(plan.regions.size());plan.regions.push_back(item);
                MapPlanMarker access{"settlement_facility_access",f.x-(f.side==3),f.y-(f.side==0),item.id};
                access.regionIndex=index;access.regionId=item.id;access.role=item.role;plan.markers.push_back(access);
            }
            civicReady=true;return true;
        }
        // A crowded centre with no room for one park keeps separate sites.
        for(const auto&object:program){
            bool fitted=false;
            for(const auto&f:fronts){
                if(f.distance>24)continue;
                const int rotation=(f.side+2)%4;
                const int width=rotation%2?object.d:object.w,depth=rotation%2?object.w:object.d;
                const int doorX=f.side==1?width-2:f.side==3?0:std::max(0,(width-2)/2);
                const int doorY=f.side==0?0:f.side==2?depth-2:std::max(0,(depth-2)/2);
                MapPlanRegion facility{"settlement_facility",90000+number};facility.role=object.role;
                facility.rotation=rotation;facility.objectType=object.type;facility.objectVariant=object.variant;facility.objectHeight=object.h;
                if(!reserveCivicLot(f,width,depth,doorX,doorY,facility,false))continue;
                fitted=true;++number;break;
            }
            if(!fitted){plan=beforePlan;occupied=beforeOccupied;return false;}
        }
        civicReady=true;return true;
    };
    // Summed-area tables answer "does this rectangle touch a marked cell".
    auto integral=[&](auto marked) {
        std::vector<int> sum((w+1)*(d+1),0);
        for(int y=0;y<d;++y)for(int x=0;x<w;++x)
            sum[(y+1)*(w+1)+x+1]=sum[y*(w+1)+x+1]+sum[(y+1)*(w+1)+x]-sum[y*(w+1)+x]+(marked(y*w+x,x,y)?1:0);
        return sum;
    };
    auto within=[&](const std::vector<int>& sum,int x0,int y0,int x1,int y1) {
        return sum[y1*(w+1)+x1]-sum[y0*(w+1)+x1]-sum[y1*(w+1)+x0]+sum[y0*(w+1)+x0];
    };
    auto developed=[&](int i){return plan.settlementMask.empty()||plan.settlementMask[i];};
    auto buildable=[&](int i,int x,int y){return !occupied[i]&&!bridgeEnvelope[i]&&!rank[i]&&ground(x,y)&&developed(i);};
    // Lot plus front yard up to the street (end coordinates excluded). A
    // village home may stand `setback` cells further back than the minimum.
    struct Yard { int x,y,x0,y0,x1,y1; };
    auto yardOf=[&](const Asset& a,int fx,int fy,int side,int setback) {
        const int x=side==1?fx-a.w-2-setback:side==3?fx+3+setback:fx-a.doorX;
        const int y=side==0?fy+3+setback:side==2?fy-a.d-2-setback:fy-a.doorY;
        Yard r{x,y,x-2,y-2,x+a.w+2,y+a.d+2};
        if(side==0)r.y0=fy+1;
        if(side==1)r.x1=fx;
        if(side==2)r.y1=fy;
        if(side==3)r.x0=fx+1;
        return r;
    };
    // Turn one frontage into a plot (or open ground). (fx,fy) is the street
    // cell in front of the door; the caller has already checked the space.
    auto reserveLot=[&](const Asset& a,int fx,int fy,int side,int width,bool openLot,int setback) {
        const Yard yard=yardOf(a,fx,fy,side,setback);
        const int x=yard.x,y=yard.y;
        for(int yy=yard.y0;yy<yard.y1;++yy)for(int xx=yard.x0;xx<yard.x1;++xx)occupied[yy*w+xx]=1;
        for(int yy=y-2;yy<y+a.d+2;++yy) for(int xx=x-2;xx<x+a.w+2;++xx) {
            plan.biomes[yy*w+xx]=static_cast<uint8_t>(urban?TOWN_STONE_FLOOR:(plan.settlementSite=="oasis"?DESERT:PLAIN));
        }
        for(int yy=y;yy<y+a.d;++yy) for(int xx=x;xx<x+a.w;++xx) plan.biomes[yy*w+xx]=TOWN_WOOD_FLOOR;
        const int dx=x+a.doorX,dy=y+a.doorY;
        // Exact door projection, including recessed/off-center entrances. Open
        // lots are walked onto from anywhere, so they get no path.
        if(openLot) {}
        else if(side%2==0) {
            const int from=side==0?fy:y+a.d;
            const int to=side==0?y-1:fy;
            for(int yy=from;yy<=to;++yy) for(int k=0;k<2;++k) plan.biomes[yy*w+dx+k]=ROAD;
        } else {
            const int from=side==3?fx:x+a.w;
            const int to=side==3?x-1:fx;
            for(int xx=from;xx<=to;++xx) for(int k=0;k<2;++k) plan.biomes[(dy+k)*w+xx]=ROAD;
        }
        const int lotId=openLot?target+openLots:placed;
        MapPlanRegion r{openLot?"village_open_space":"asset_plot",lotId,x,y,x+a.w-1,y+a.d-1};
        r.role="MA"+std::string(a.id<10?"00":(a.id<100?"0":""))+std::to_string(a.id);
        r.rotation=a.rotation;r.doorX=dx;r.doorY=dy;r.frontageWidth=width;
        r.growthStage=width==mainWidth?2:3;
        if(openLot){
            // Poorer villages till more of these lots and leave some bare (half
            // of the poor share each); towns and villages from 1.6 up have none.
            // A village's other lots are half fields; inside a town one in ten.
            const unsigned poorShare=urban?0U:static_cast<unsigned>(std::lround(std::clamp((1.6-wealth)/.9,0.0,1.0)*60));
            std::uint32_t use=plan.seed^(static_cast<std::uint32_t>(x)*73856093U)^(static_cast<std::uint32_t>(y)*19349663U);
            use^=use>>16;use*=0x7feb352dU;use^=use>>15;use*=0x846ca68bU;use^=use>>16;
            const unsigned draw=use%100;
            const bool field=urban?draw<10:draw<poorShare||!((use>>8)&1);
            r.role=draw<poorShare/2?"vacant_lot":field?"farm":"park";
            r.rotation=0;r.doorX=r.doorY=-1;
            for(int yy=y-2;yy<y+a.d+2;++yy)for(int xx=x-2;xx<x+a.w+2;++xx){
                auto& b=plan.biomes[yy*w+xx];
                if(b==TOWN_WOOD_FLOOR||b==TOWN_STONE_FLOOR)b=static_cast<std::uint8_t>(plan.settlementSite=="oasis"?DESERT:PLAIN);
            }
        }
        plan.regions.push_back(r);
        plan.markers.push_back({openLot?"village_open_space_approach":"asset_approach",
            fx-(side==3),fy-(side==0),lotId});
        if(openLot)++openLots;else {++placed;++facilityCounts[a.limitGroup];}
    };
    // A new straight east-west street piece: it leaves existing road behind
    // column `from` and covers from..to in rows y..y+middleWidth-1.
    struct Street { int y,from,to,step; };
    // Visit every place where such a piece can start. `visit(y,from,step,open)`
    // may walk columns while open(column) holds.
    auto eachStreetStart=[&](auto visit) {
        const auto paved=integral([&](int i,int,int){return rank[i]>=middleWidth;});
        const auto any=integral([&](int i,int,int){return rank[i]>0;});
        const auto free=integral([&](int i,int x,int y){return !occupied[i]&&!bridgeEnvelope[i]&&ground(x,y)&&developed(i);});
        for(int y=4;y+middleWidth+4<=d;++y) for(int step:{-1,1}) {
            // Keep parallel streets apart: no road within four rows either way.
            // Village lanes keep a different distance from row to row.
            std::uint32_t mix=plan.seed^(static_cast<std::uint32_t>(y)*19349663U)^(static_cast<std::uint32_t>(step+2)*83492791U);
            mix^=mix>>16;mix*=0x7feb352dU;mix^=mix>>15;
            const int apart=urban?4:4+static_cast<int>(mix%9);
            auto open=[&](int x){
                return x>=2&&x<w-2 && !within(any,x,std::max(0,y-apart),x+1,std::min(d,y+middleWidth+apart)) &&
                    within(free,x,y,x+1,y+middleWidth)==middleWidth;
            };
            for(int from=3;from<w-3;++from) {
                const int behind=step>0?from-middleWidth:from+1;
                if(behind<0||behind+middleWidth>w)continue;
                if(within(paved,behind,y,behind+middleWidth,y+middleWidth)!=middleWidth*middleWidth)continue;
                if(open(from))visit(y,from,step,open);
            }
        }
    };
    auto paveStreet=[&](const Street& street) {
        // Paint from the road it leaves, so the region records the junction.
        const int behind=street.from-street.step*middleWidth;
        const int left=std::min(behind,street.to);
        const int right=std::max(behind,street.to);
        std::vector<Point> path;
        for(int x=left;x<=right-middleWidth+1;++x)path.push_back({x,street.y});
        if(path.empty())path.push_back({left,street.y});
        paint(path,middleWidth,id++);
    };
    // The clearing was sized without knowing the drawn houses. When one does
    // not fit, open more dry ground around it rather than dropping the house.
    int widened=0;
    auto widenClearing=[&]() {
        if(plan.settlementMask.empty()||get("preserveSettlementRoads",0)||widened>=3)return false;
        ++widened;
        for(int step=0;step<8;++step) {
            const auto before=plan.settlementMask;
            for(int y=1;y<d-1;++y)for(int x=1;x<w-1;++x) {
                const int i=y*w+x;
                if(!before[i]&&ground(x,y)&&(before[i-1]||before[i+1]||before[i-w]||before[i+w]))plan.settlementMask[i]=1;
            }
        }
        return true;
    };
    // A south-facing home takes the frontage nearest the centre: either along
    // an existing street, or along a street extended just far enough for it.
    auto placeSouth=[&](const Asset& a) {
        if(a.maxCount>0 && facilityCounts[a.limitGroup]>=a.maxCount)return false;
        const auto blocked=integral([&](int i,int x,int y){return !buildable(i,x,y);});
        const auto wider=integral([&](int i,int,int){return rank[i]>middleWidth;});
        // Village homes keep uneven front yards and side gaps; a home that
        // only fits without them still gets built.
        int setback=0,left=0,right=0;
        if(!urban){setback=static_cast<int>(rng()%7);left=static_cast<int>(rng()%9);right=static_cast<int>(rng()%9);}
        double best=std::numeric_limits<double>::infinity();
        int doorStreet=0,streetY=0,streetWidth=0;
        Street street{0,0,0,0};
        auto consider=[&](int fx,int fy,int width,int added,const Street& piece) {
            const int x=fx-a.doorX,y=fy-a.d-2-setback;
            if(x-left<3||y<3||x+a.w+right+3>=w||fy+1>=d)return false;
            if(within(blocked,x-2-left,y-2,x+a.w+2+right,fy))return false;
            if(width<mainWidth && within(wider,x-3,y-3,x+a.w+3,fy+1))return false;
            const double score=std::hypot(x+a.w*.5-center.x,y+a.d*.5-center.y)+
                (added?8+added*.5:0)+std::uniform_real_distribution<double>(0,3)(rng);
            if(score<best){best=score;doorStreet=fx;streetY=fy;streetWidth=width;street=piece;}
            return true;
        };
        for(;;) {
        for(int y=3;y<d-3;++y) for(int x=3;x<w-3;++x) {
            const int r=rank[y*w+x];
            if(r<middleWidth||inPlaza(x,y)||rank[(y-1)*w+x]||rank[y*w+x+1]!=r)continue;
            consider(x,y,r,0,{0,0,0,0});
        }
        eachStreetStart([&](int y,int from,int step,const auto& open) {
            for(int to=from;open(to);to+=step) {
                // The door's far column sits on the newest street column.
                const int fx=step>0?to-1:to;
                const int x=fx-a.doorX;
                int end=to;
                while((step>0?end<x+a.w-1:end>x) && open(end+step))end+=step;
                if(consider(fx,y,middleWidth,std::abs(end-from)+1,{y,from,end,step}))break;
            }
        });
        if(std::isfinite(best)||(!setback&&!left&&!right))break;
        setback=left=right=0;
        }
        if(!std::isfinite(best))return false;
        if(street.step)paveStreet(street);
        reserveLot(a,doorStreet,streetY,2,streetWidth,false,setback);
        const int x=doorStreet-a.doorX,y=streetY-a.d-2-setback;
        for(int yy=y-2;yy<streetY;++yy) {
            for(int k=1;k<=left;++k)occupied[yy*w+x-2-k]=1;
            for(int k=0;k<right;++k)occupied[yy*w+x+a.w+2+k]=1;
        }
        return true;
    };
    auto placeWidening=[&](const Asset& a) {
        if(a.maxCount>0 && facilityCounts[a.limitGroup]>=a.maxCount)return false;
        do { if(placeSouth(a))return true; } while(widenClearing());
        return false;
    };
    std::size_t nextDrawn=0,nextRefill=0;
    auto southRows=[&](int limit) {
        while(placed<limit && nextDrawn<drawn.size())placeWidening(drawn[nextDrawn++]);
        for(std::size_t misses=0;placed<limit && misses<refill.size();) {
            if(placeWidening(refill[nextRefill++%refill.size()]))misses=0;else ++misses;
        }
    };
    // North, east and west entrances are hard to use in game, so they only fill
    // frontage that the south rows left behind, and never open a street.
    auto fillGaps=[&]() {
        struct Front { int x,y,side,width;double score; };
        std::vector<Front> fronts;
        for(int y=3;y<d-3;++y) for(int x=3;x<w-3;++x) {
            const int r=rank[y*w+x]; if(r<middleWidth||inPlaza(x,y))continue;
            // Door side points from building to street. The two street cells
            // beneath the opening must both belong to that street hierarchy.
            for(int side:{0,1,3}) {
                const Point n=dirs[side];
                if(rank[(y-n.y)*w+x-n.x])continue;
                const int neighbor=(side%2==0)?y*w+x+1:(y+1)*w+x;
                if(rank[neighbor]!=r)continue;
                const double dist=std::hypot(x-center.x,y-center.y);
                fronts.push_back({x,y,side,r,dist+std::uniform_real_distribution<double>(0,3)(rng)});
            }
        }
        std::sort(fronts.begin(),fronts.end(),[](const Front&a,const Front&b){return a.score<b.score;});
        for(const Front& f:fronts) {
            if(placed>=target)break;
            for(std::size_t ai=0;ai<assets.size();++ai) {
                const Asset& a=assets[(ai+static_cast<std::size_t>(placed))%assets.size()];
                if(a.side!=f.side)continue;
                // One stable draw per frontage, independent of asset alternatives:
                // trying another church rotation cannot reroll the orientation
                // probability or evade the shared facility cap.
                std::uint32_t draw=plan.seed ^ (static_cast<std::uint32_t>(f.x)*73856093U) ^
                    (static_cast<std::uint32_t>(f.y)*19349663U) ^ (static_cast<std::uint32_t>(f.side)*83492791U);
                draw^=draw>>16;draw*=0x7feb352dU;draw^=draw>>15;draw*=0x846ca68bU;draw^=draw>>16;
                const int keep=a.side==0?northKeep:sideKeep;
                const bool openLot=draw%100>=static_cast<unsigned>(keep);
                if(openLot && openLots>=openLotBudget)continue;
                if(!openLot && a.maxCount>0 && facilityCounts[a.limitGroup]>=a.maxCount)continue;
                auto fitsAt=[&](int setback) {
                    const Yard yard=yardOf(a,f.x,f.y,f.side,setback);
                    if(yard.x<3||yard.y<3||yard.x+a.w+3>=w||yard.y+a.d+3>=d)return false;
                    for(int yy=yard.y0;yy<yard.y1;++yy) for(int xx=yard.x0;xx<yard.x1;++xx)
                        if(!buildable(yy*w+xx,xx,yy))return false;
                    return true;
                };
                int setback=urban||openLot?0:static_cast<int>((draw>>8)%4);
                if(setback&&!fitsAt(setback))setback=0;
                if(!fitsAt(setback))continue;
                // A village home also wants its own distance from what is
                // already there; a frontage that cannot give it stays empty.
                auto crowded=[&](int pad) {
                    const Yard spot=yardOf(a,f.x,f.y,f.side,setback);
                    for(int yy=std::max(0,spot.y0-pad);yy<std::min(d,spot.y1+pad);++yy)
                        for(int xx=std::max(0,spot.x0-pad);xx<std::min(w,spot.x1+pad);++xx)
                            if(occupied[yy*w+xx]&&!rank[yy*w+xx])return true;
                    return false;
                };
                if(!urban&&!openLot&&crowded(static_cast<int>((draw>>12)%9)))break;
                const Yard yard=yardOf(a,f.x,f.y,f.side,setback);
                const int x=yard.x,y=yard.y;
                int strongest=0;
                for(int yy=y-3;yy<=y+a.d+2;++yy) for(int xx=x-3;xx<=x+a.w+2;++xx)
                    strongest=std::max(strongest,rank[yy*w+xx]);
                if(strongest>f.width)continue;
                reserveLot(a,f.x,f.y,f.side,f.width,openLot,setback);
                break;
            }
        }
    };
    // Civic sites need frontage near the centre. Streets added for them are
    // tried one at a time and undone unless everything then fits, because a
    // street also takes up the open ground the equipment needs.
    auto trialCivic=[&](const auto& open) {
        const auto oldPlan=plan;const auto oldRank=rank;const auto oldRoadId=roadId;
        const auto oldOccupied=occupied;const auto oldCounts=facilityCounts;
        const bool oldNeedsMayor=needsMayor;
        const int oldPlaced=placed,oldId=id;
        open();
        if(prepareCivic())return true;
        plan=oldPlan;rank=oldRank;roadId=oldRoadId;occupied=oldOccupied;facilityCounts=oldCounts;
        needsMayor=oldNeedsMayor;placed=oldPlaced;id=oldId;
        return false;
    };
    auto civicStreets=[&]() {
        struct Trial { Street street;double distance; };
        std::vector<Trial> trials;
        eachStreetStart([&](int y,int from,int step,const auto& open) {
            int to=from;
            while(std::abs(to-from)<23 && open(to+step))to+=step;
            if(std::abs(to-from)>=11)
                trials.push_back({{y,from,to,step},std::hypot((from+to)*.5-center.x,y-center.y)});
        });
        std::stable_sort(trials.begin(),trials.end(),[](const auto&a,const auto&b){return a.distance<b.distance;});
        std::vector<Street> tried;
        for(const auto& t:trials) {
            if(tried.size()>=32)break;
            if(std::any_of(tried.begin(),tried.end(),[&](const auto& o){
                return o.step==t.street.step && std::abs(o.y-t.street.y)<middleWidth && std::abs(o.from-t.street.from)<8;
            }))continue;
            tried.push_back(t.street);
            if(trialCivic([&]{paveStreet(t.street);}))return true;
        }
        return false;
    };
    if(!prepareCivic() && !civicStreets()) {
        // Water or terrain can rule that out; then leave the plaza another way.
        for(int i=0;i<4 && !civicReady;++i) {
            if(opened[order[i]] || !openArm(order[i],middleWidth,false,std::max(24,std::min(w,d)/3)))continue;
            if(!prepareCivic())civicStreets();
        }
        // A crowded centre needs more open ground before more streets.
        while(!civicReady && widenClearing()) if(!prepareCivic())civicStreets();
        widened=0;
    }
    if(relax && !civicReady) {
        // Keep whatever fits: first without the mayor's house, then without
        // the equipment too.
        if(needsMayor){needsMayor=false;if(!prepareCivic())civicStreets();}
        civicReady=true;
    }
    auto largeHouseCount=[&](){
        int count=0;
        for(const auto&r:plan.regions)if(r.kind=="asset_plot")count+=std::max(r.x1-r.x0,r.y1-r.y0)+1>12;
        return count;
    };
    if(civicReady) {
        const bool otherFacings=std::any_of(assets.begin(),assets.end(),[](const auto&a){return a.side!=2;});
        const int gapShare=otherFacings?std::max(1,target/4):0;
        const auto startPlan=plan;const auto startRank=rank;const auto startRoadId=roadId;
        const auto startOccupied=occupied;const auto startCounts=facilityCounts;
        const int startPlaced=placed,startOpenLots=openLots,startId=id,startWidened=widened;
        bool startOpened[4];std::copy(std::begin(opened),std::end(opened),startOpened);
        // A mayor residence is already standing and counts as a large house.
        for(int quota=std::max(0,(shareApplies?largeAllowed(target):target)-startPlaced);;) {
            draw(quota);nextDrawn=nextRefill=0;
            southRows(target-gapShare);
            fillGaps();
            southRows(target);
            // Only when the spines are used up, open another one from the plaza.
            for(int i=0;i<2 && placed<target;++i) {
                if(opened[order[i]])continue;
                const auto oldPlan=plan;const auto oldRank=rank;const auto oldRoadId=roadId;const auto oldOccupied=occupied;
                const int before=placed,beforeId=id,beforeWidened=widened,beforeOpenLots=openLots;
                if(!openArm(order[i],middleWidth,false,std::max(32,std::min(w,d)/2)))continue;
                southRows(target);
                fillGaps();
                if(placed==before){
                    plan=oldPlan;rank=oldRank;roadId=oldRoadId;occupied=oldOccupied;
                    id=beforeId;widened=beforeWidened;openLots=beforeOpenLots;
                }
            }
            // The share holds for the houses that stand, not only the target:
            // when small ones did not fit, draw fewer large ones and rebuild.
            const int allowed=largeAllowed(placed);
            if(quota==0||largeHouseCount()<=allowed)break;
            quota=std::max(0,std::min(quota-1,allowed-startPlaced));
            plan=startPlan;rank=startRank;roadId=startRoadId;occupied=startOccupied;facilityCounts=startCounts;
            placed=startPlaced;openLots=startOpenLots;id=startId;widened=startWidened;
            std::copy(std::begin(startOpened),std::end(startOpened),opened);
        }
    }
    // Lots were reserved row by row, so neighbours tend to share one front
    // line. Once every home stands, slide each south-facing one forward or
    // back over ground that is still free, away from its neighbours' line.
    auto staggerHomes=[&]() {
        struct Home { std::size_t region; int street; };
        std::vector<Home> homes;
        for(const auto&m:plan.markers) {
            if(m.kind!="asset_approach")continue;
            for(std::size_t i=0;i<plan.regions.size();++i) {
                const auto&r=plan.regions[i];
                if(r.kind=="asset_plot"&&r.id==m.id&&m.y>r.y1)homes.push_back({i,m.y});
            }
        }
        std::sort(homes.begin(),homes.end(),[&](const Home&a,const Home&b){return plan.regions[a.region].x0<plan.regions[b.region].x0;});
        const auto soil=static_cast<std::uint8_t>(plan.settlementSite=="oasis"?DESERT:PLAIN);
        for(const Home&home:homes) {
            auto&r=plan.regions[home.region];
            const int hw=r.x1-r.x0+1,hd=r.y1-r.y0+1,fy=home.street,now=fy-r.y1-3;
            if(now<0)continue;
            auto freeRow=[&](int y) {
                if(y<1)return false;
                for(int x=r.x0-2;x<r.x1+3;++x)if(!buildable(y*w+x,x,y)||rank[(y-1)*w+x]>r.frontageWidth)return false;
                return true;
            };
            int deepest=now;
            while(deepest<10&&fy-hd-2-(deepest+1)>=3&&freeRow(fy-hd-4-(deepest+1)))++deepest;
            std::vector<int> best;int bestGap=-1;
            for(int setback=0;setback<=deepest;++setback) {
                const int bottom=fy-3-setback;
                int gap=4;
                for(const auto&b:plan.regions) {
                    if(b.kind!="asset_plot"||&b==&r||std::abs(b.y1-bottom)>16)continue;
                    if(std::max(b.x0-r.x1,r.x0-b.x1)-1>20)continue;
                    gap=std::min(gap,std::abs(b.y1-bottom));
                }
                if(gap>bestGap){bestGap=gap;best.clear();}
                if(gap==bestGap)best.push_back(setback);
            }
            const int setback=best[rng()%best.size()];
            if(setback==now)continue;
            const int top=fy-hd-2-setback,dx=r.doorX,door=r.doorY-r.y0;
            for(int y=r.y0;y<fy;++y)for(int x=r.x0;x<=r.x1;++x)
                if(y<=r.y1||x==dx||x==dx+1)plan.biomes[y*w+x]=soil;
            for(int y=r.y0-2;y<fy;++y)for(int x=r.x0-2;x<r.x1+3;++x)occupied[y*w+x]=0;
            for(int y=top-2;y<fy;++y)for(int x=r.x0-2;x<r.x1+3;++x)occupied[y*w+x]=1;
            for(int y=top-2;y<top+hd+2;++y)for(int x=r.x0-2;x<r.x1+3;++x)plan.biomes[y*w+x]=soil;
            for(int y=top;y<top+hd;++y)for(int x=r.x0;x<r.x0+hw;++x)plan.biomes[y*w+x]=TOWN_WOOD_FLOOR;
            for(int y=top+hd;y<=fy;++y)for(int k=0;k<2;++k)plan.biomes[y*w+dx+k]=ROAD;
            r.y0=top;r.y1=top+hd-1;r.doorY=top+door;
        }
    };
    if(!urban&&civicReady)staggerHomes();
    if(needsMayor||!civicReady){error=needsMayor?"No large south-facing mayor residence fits near the centre":"No connected civic equipment sites fit near the settlement centre";return false;}
    if(!placed) {error="No door-aligned building frontages fit this village; increase map size or reduce road width";return false;}
    if(urban) {
        const bool fullyPaved=plan.cityType=="paved_city";
        for(int i=0;i<area;++i) if(plan.biomes[i]==ROAD && (fullyPaved || rank[i]>=mainWidth))
            plan.biomes[i]=TOWN_PAVEMENT;
    }
    if(!urban)BendLanes(plan,rank,roadId,middleWidth);
    if(get("wallHeight",0)>0 && !plan.settlementMask.empty()) {
        for(int y=1;y<d-1;++y) for(int x=1;x<w-1;++x) {
            const int i=y*w+x;
            if(!plan.settlementMask[i]||rank[i]||occupied[i]||bridgeEnvelope[i]||!ground(x,y))continue;
            bool boundary=false;
            for(Point n:dirs) if(!plan.settlementMask[(y+n.y)*w+x+n.x])boundary=true;
            if(boundary)plan.biomes[i]=WALL;
        }
    }
    if(!urban)RoughenLanes(plan);
    plan.selectionReason=urban?"town_growth":"village_growth";
    double distanceToCenter=0;
    for(const auto&r:plan.regions) if(r.kind=="asset_plot")
        distanceToCenter+=std::hypot((r.x0+r.x1)*.5-center.x,(r.y0+r.y1)*.5-center.y);
    // Compact layouts must not win by dropping the large houses.
    plan.qualityScore=placed*1000.0+largeHouseCount()*500.0-distanceToCenter*.1;
    return true;
}

inline void ExtendMainRoadsToEdge(MapPlan& plan) {
    const int w=plan.width,d=plan.depth;
    if ((plan.type!="town" && plan.type!="village") || w<2 || d<2 ||
        plan.biomes.size()!=static_cast<std::size_t>(w)*d) return;
    std::vector<unsigned char> protectedCells(plan.biomes.size(),0);
    for (const auto& region:plan.regions) {
        if (region.kind!="asset_plot" && region.kind!="asset_bridge" && region.kind!="asset_wall" &&
            region.kind!="settlement_facility" && region.kind!="village_center" && region.kind!="village_open_space" &&
            region.kind!="settlement_prop" && region.kind!="settlement_crop" &&
            region.kind!="settlement_flower" && region.kind!="settlement_plant") continue;
        for (int y=std::max(0,region.y0);y<=std::min(d-1,region.y1);++y)
            for (int x=std::max(0,region.x0);x<=std::min(w-1,region.x1);++x)
                protectedCells[y*w+x]=1;
    }
    for (const auto& marker:plan.markers)
        if (marker.x>=0 && marker.x<w && marker.y>=0 && marker.y<d)
            protectedCells[marker.y*w+marker.x]=1;
    for (const auto& marker:plan.markers) {
        if (marker.kind!="village_outbound_road") continue;
        auto road=std::find_if(plan.regions.begin(),plan.regions.end(),[&](const auto& r) {
            return r.kind=="village_main_road" && r.id==marker.id;
        });
        if (road==plan.regions.end() || road->width<=0 || road->width>std::min(w,d)) continue;
        const int width=road->width;
        for (const Point dir: {Point{0,-1},Point{1,0},Point{0,1},Point{-1,0}}) {
            if (!((dir.x<0 && marker.x==1) || (dir.x>0 && marker.x+width==w-1) ||
                  (dir.y<0 && marker.y==1) || (dir.y>0 && marker.y+width==d-1))) continue;
            std::vector<std::pair<int,int>> cells;
            for (int k=0;k<width;++k) {
                const int x=dir.x<0?0:dir.x>0?w-1:marker.x+k;
                const int y=dir.y<0?0:dir.y>0?d-1:marker.y+k;
                if (x<0 || y<0 || x>=w || y>=d) {cells.clear();break;}
                const int i=y*w+x, inside=(y-dir.y)*w+x-dir.x;
                const auto edge=plan.biomes[i], adjacent=plan.biomes[inside];
                if (protectedCells[i] || (edge!=PLAIN && edge!=DESERT && edge!=FOREST &&
                    edge!=HILL && edge!=DESERTHILL && edge!=ROAD && edge!=TOWN_PAVEMENT) ||
                    (adjacent!=ROAD && adjacent!=TOWN_PAVEMENT)) {cells.clear();break;}
                cells.push_back({i,inside});
            }
            for (const auto& [i,inside]:cells) {
                plan.biomes[i]=plan.biomes[inside];
                if (plan.heightOffsets.size()==plan.biomes.size()) plan.heightOffsets[i]=0;
                if (plan.shoreCuts.size()==plan.biomes.size()) plan.shoreCuts[i]=0;
                road->x0=std::min(road->x0,i%w);road->x1=std::max(road->x1,i%w);
                road->y0=std::min(road->y0,i/w);road->y1=std::max(road->y1,i/w);
            }
        }
    }
}

inline bool Generate(MapPlan& plan,const MapGenParams& params,std::string& error) {
    const auto it=params.extra.find("candidateCount");
    const int count=it==params.extra.end()?6:std::clamp(static_cast<int>(it->second),1,12);
    // An odd settlement is better than none: when the request cannot be met,
    // ask for less, one step at a time. Report the first reason if all fail.
    std::string first;
    for(int relax=0;relax<=4;++relax) {
        MapPlan best;double score=-std::numeric_limits<double>::infinity();
        for(int i=0;i<count;++i) {
            MapPlan candidate=plan;
            if(!Grow(candidate,params,i,error,relax))continue;
            if(candidate.qualityScore>score) {score=candidate.qualityScore;best=std::move(candidate);}
        }
        if(!std::isfinite(score)){if(!relax)first=error;continue;}
        plan=std::move(best);
        if(relax)plan.selectionReason+="_relaxed";
        error.clear();
        AssignFacilities(plan);
        return true;
    }
    error=first;
    return false;
}
}
