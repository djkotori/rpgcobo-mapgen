#include "CanyonMapImageGenerator.h"
#include "MapQuality.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

MapGenParams BasicParams(std::uint32_t seed) {
    MapGenParams params;
    params.width = 180;
    params.depth = 176;
    params.seed = seed;
    params.extra["generationRetries"] = 2;
    params.extra["riverChance"] = 0;
    params.extra["northBoundary"] = params.extra["southBoundary"] = 0;
    return params;
}

MapPlan Generate(const MapGenParams& params) {
    CanyonMapImageGenerator generator(params);
    MapPlan plan;
    std::string error;
    if (!generator.Generate(plan, error)) throw std::runtime_error(error);
    return plan;
}

int Count(const MapPlan& plan, CanyonBiome biome) {
    const std::uint8_t value = CanyonBiomeId(biome);
    return static_cast<int>(std::count(plan.biomes.begin(), plan.biomes.end(), value));
}

void TestDeterministicAndConnected() {
    const MapGenParams params = BasicParams(1485627272U);
    const MapPlan first = Generate(params);
    const MapPlan second = Generate(params);
    Require(first.biomes == second.biomes, "same seed and parameters must produce identical canyon biomes");
    Require(first.regions.size() == second.regions.size(),
        "same seed and parameters must produce identical canyon room counts");

    const MapQualityMetrics quality = EvaluateMapQuality(first);
    Require(quality.largestWalkableComponentRatio >= 0.98,
        "at least 98% of canyon walkable cells must be connected");
    Require(quality.walkableCells == quality.totalCells, "dry cells must tile the entire map");
    Require(std::all_of(first.biomes.begin(), first.biomes.end(),
        [](std::uint8_t biome) { return biome <= CanyonBiomeId(CanyonBiome::Bridge); }),
        "canyon output must use only canyon biome IDs");
    Require(first.resolvedParams.at("w") == first.width, "resolved width must be reported");
    Require(first.resolvedParams.at("d") == first.depth, "resolved depth must be reported");
}

void TestExplicitCellularParameters() {
    MapGenParams params = BasicParams(77);
    params.extra["cellularFrequency"] = 0.018;
    params.extra["cellularJitter"] = 0.8;
    const MapPlan plan = Generate(params);
    Require(plan.resolvedParams.at("cellularFrequency") == 0.018,
        "explicit cellularFrequency must be preserved");
    Require(plan.resolvedParams.at("cellularJitter") == 0.8,
        "explicit cellularJitter must be preserved");
    Require(Count(plan, CanyonBiome::FloorLv1) + Count(plan, CanyonBiome::FloorLv2) +
        Count(plan, CanyonBiome::FloorLv3) + Count(plan, CanyonBiome::FloorLv4) +
        Count(plan, CanyonBiome::FloorLv5) > 0, "canyon must contain room floors");
    int sideCells = 0;
    for (std::uint8_t biome : plan.biomes) {
        if (biome <= CanyonBiomeId(CanyonBiome::FloorLv5Side) && biome % 2 == 1) ++sideCells;
    }
    Require(sideCells > 0, "canyon must contain SIDE terrain inside cells");
}

void TestCellEdgesAndTrails() {
    auto params = BasicParams(42);
    params.width = params.depth = 200;
    params.extra["cellularFrequency"] = .02;
    params.extra["cellularJitter"] = 0;
    params.extra["riverChance"] = 1;
    params.extra["riverWidth"] = 4;
    params.extra["riverWidthVariation"] = 0;
    params.extra["cliffDetailWeight"] = 0; // Check the original channel before bank displacement.
    params.extra["riverBranchCount"] = 1;
    params.extra["minLevel"] = 1;
    params.extra["maxLevel"] = 5;
    const auto plan = Generate(params);
    int water = 0, ends = 0;
    for (int y=0; y<200; ++y) for (int x=0; x<200; ++x) {
        const auto b = plan.biomes[y*200+x];
        if (b<12 || b>14) continue;
        // At zero jitter, all shared edges lie on the 25 + 50*k grid.
        Require(std::min(std::abs(x%50-25),std::abs(y%50-25)) <= 4,
                "river cut through a cell interior");
        ++water;
        if (!y) ends |= 1;
        if (y==199) ends |= 2;
        if (!x || x==199) ends |= 4;
    }
    Require(water>500 && ends==7,"missing trunk or tributary");
    for (int cy=50; cy<=150; cy+=50) for (int cx=50; cx<=150; cx+=50) {
        int main=0, side=0, level=-1;
        for (int y=cy-19; y<=cy+19; ++y) for (int x=cx-19; x<=cx+19; ++x) {
            const auto b=plan.biomes[y*200+x];
            Require(b<10,"unexpected gap or obstacle in cell");
            if (level<0) level=b/2;
            Require(b/2==level,"trail changed cell elevation");
            if (b%2) ++side; else ++main;
        }
        Require(main>30 && side>30,"cell interior needs both a route and side terrain");
    }
}

void TestTerraces() {
    for (int seed=0; seed<32; ++seed) {
        auto params=BasicParams(seed);
        params.width=seed%2 ? 128 : 224;
        params.depth=seed%3 ? 200 : 144;
        params.extra["riverChance"]=seed%2;
        const auto plan=Generate(params);
        const auto q=EvaluateMapQuality(plan);
        Require(q.Passed(),"canyon seed "+std::to_string(seed)+": "+(q.Passed()?"":q.issues.front()));
        Require((q.waterCells>0)==(seed%2!=0),"riverChance endpoint ignored");
        for (const auto& marker:plan.markers) if (marker.kind=="stair")
            Require(plan.biomes[marker.y*plan.width+marker.x]==CanyonBiomeId(CanyonBiome::Stair),
                    "crossing erased a stair marker");
        int north=0,south=0;
        for (int x=0;x<plan.width;++x) {
            int last=5,water=3;
            for (int y=0;y<plan.depth;++y) {
                const int b=plan.biomes[y*plan.width+x];
                Require(b<10 || (b>=12 && b<=16),"gap in cell partition");
                if (b<10) {
                    Require(b/2<=last,"cell rises southward");
                    last=b/2;
                    if (!y) north+=last;
                    if (y==plan.depth-1) south+=last;
                } else if (b<15) {
                    Require(b-11<=water,"river rises southward");
                    water=b-11;
                }
            }
        }
        Require(north>south,"north should be visibly higher");
    }
}

void TestBoundariesAndLadders() {
    int ladders=0;
    for (int north=0; north<=3; ++north) for (int south=0; south<=2; ++south) {
        auto params=BasicParams(42);
        params.extra["northBoundary"]=north;
        params.extra["southBoundary"]=south;
        params.extra["cliffDetailWeight"]=0; // Check the base Manhattan silhouette.
        auto plan=Generate(params);
        const auto& g=plan.biomes;
        const int w=plan.width, h=plan.depth;
        Require(EvaluateMapQuality(plan).Passed(),"intentional boundary counted as a gap");
        for (int side=0; side<2; ++side) {
            const int mode=side ? south : north;
            int shortest=h,longest=0,previous=0,diagonal=0,longestDiagonal=0;
            for (int x=0; x<w; ++x) {
                int d=0;
                for (; d<h/2; ++d) {
                    const int b=g[(side ? h-1-d : d)*w+x];
                    if (b<10 || b==15) break;
                    Require((mode==1 && b==11) || (mode==2 && b>=12 && b<=14) ||
                            (mode==3 && b==10),"wrong boundary biome");
                }
                if (x>0) {
                    Require(std::abs(d-previous)<=1,"rim steeper than a Manhattan bisector");
                    diagonal = d==previous ? 0 : diagonal+1;
                    longestDiagonal=std::max(longestDiagonal,diagonal);
                }
                previous=d;
                shortest=std::min(shortest,d);
                longest=std::max(longest,d);
            }
            Require(mode ? shortest>0 && longest>shortest : longest==0,"wrong boundary shape");
            if (mode) Require(longestDiagonal>=6,"missing sustained 45-degree rim segment");
        }
        Require(Count(plan,CanyonBiome::Stair)==2*plan.markers.size(),"stray ladder pixel");
        for (const auto& m:plan.markers) {
            const int i=m.y*w+m.x;
            Require(m.x>0 && m.x+2<w && m.y>0 && m.y+1<h && g[i]==15 && g[i+1]==15,
                    "ladder must span two pixels on one row");
            const int high=g[i-w]/2, low=g[i-1]/2;
            Require(high<5 && high>low && g[i+2]/2==low,"ladder not on lower terrace");
            for (int dx=-1; dx<=2; ++dx)
                Require(g[i-w+dx]/2==high,"ladder needs four flat upper pixels");
            ++ladders;
        }
        plan.biomes[h/2*w+w/2]=11;
        Require(!EvaluateMapQuality(plan).Passed(),"interior hole ignored");
    }
    Require(ladders>0,"no ladders tested");
    auto params=BasicParams(1);
    params.extra["southBoundary"]=3;
    MapPlan plan;
    std::string error;
    Require(!CanyonMapImageGenerator(params).Generate(plan,error),"south cliff accepted");
}

void TestWaterHeight() {
    auto params=BasicParams(42);
    params.width=params.depth=200;
    params.extra["cellularJitter"]=0;
    params.extra["cellularFrequency"]=.02;
    params.extra["riverDropOffset"]=4;
    params.extra["minLevel"]=1;
    params.extra["maxLevel"]=5;
    const auto dry=Generate(params);
    params.extra["riverChance"]=1;
    const auto wet=Generate(params);
    int drops=0;
    for (int i=0; i<40000; ++i) {
        const int b=wet.biomes[i];
        if (b<12 || b>14) continue;
        if (dry.biomes[i]<10) Require(b-11<=dry.biomes[i]/2+1,"water above terrain");
        if (i>=200 && wet.biomes[i-200]>b && wet.biomes[i-200]<=14) {
            const int y=i/200;
            Require(y%50>=19 && y%50<=22,"drop not upstream of grid edge");
            ++drops;
        }
    }
    Require(drops>0,"no water drop tested");
}

void TestCliffDetail() {
    auto params=BasicParams(6462285);
    params.width=params.depth=200;
    params.extra["cellularFrequency"]=.046;
    params.extra["cellularJitter"]=.5;
    params.extra["riverChance"]=1;
    params.extra["northBoundary"]=3;
    params.extra["southBoundary"]=1;
    params.extra["cliffDetailWeight"]=0;
    const auto base=Generate(params);
    int previous=0;
    for (double weight : {.5,1.}) {
        params.extra["cliffDetailWeight"]=weight;
        const auto plan=Generate(params);
        Require(plan.biomes==Generate(params).biomes && EvaluateMapQuality(plan).Passed(),
                "cliff detail must be reproducible and preserve terrain order");
        int changed=0,cliffs=0,holes=0,banks=0;
        for (int i=0; i<40000; ++i) {
            const int a=base.biomes[i], b=plan.biomes[i];
            if (a==b) continue;
            Require(a!=15 && b!=15,"detail moved ladder");
            if (a>=10 || b>=10) {
                Require((a<10)!=(b<10),"changed water level or boundary material");
                bool adjacent=false;
                for (int j : {i-200,i+200,i-1,i+1})
                    if (j>=0 && j<40000 && std::abs(i%200-j%200)<=1 &&
                        (base.biomes[j]<10)==(b<10)) adjacent=true;
                Require(adjacent,"bank displacement exceeds one pixel");
                if (a==10 || b==10) ++cliffs;
                else if (a==11 || b==11) ++holes;
                else ++banks;
                continue;
            }
            Require(a%2==b%2,"detail repainted a path");
            ++changed;
        }
        for (const auto& m:base.markers) {
            for (int y=m.y-1; y<=m.y+1; ++y) for (int x=m.x-1; x<=m.x+2; ++x)
                Require(base.biomes[y*200+x]==plan.biomes[y*200+x],"ladder landing changed");
        }
        Require(changed>previous,"stronger detail should move more terrace pixels");
        Require(cliffs && holes && banks,"missing cliff, hole or river bank detail");
        previous=changed;
    }
}

void TestDetailWidth() {
    for (int width : {1, 4, 8}) {
        auto params=BasicParams(9201763);
        params.width=params.depth=200;
        params.extra["cellularFrequency"]=.03;
        params.extra["riverChance"]=1;
        params.extra["riverWidth"]=width;
        params.extra["northBoundary"]=3;
        params.extra["southBoundary"]=1;
        params.extra["cliffDetailWeight"]=0;
        const auto base=Generate(params);
        params.extra["cliffDetailWeight"]=1;
        const auto plan=Generate(params);
        for (int step : {1,200}) for (int i=step; i<40000-step; ++i) {
            if (step==1 && (i%200==0 || i%200==199)) continue;
            const auto& g=plan.biomes;
            const auto& old=base.biomes;
            if (g[i]>=15 || g[i-step]>=15 || g[i+step]>=15) continue;
            if ((g[i-step]<10)!=(g[i]<10) && (g[i+step]<10)!=(g[i]<10)) {
                for (int j : {i-step,i,i+step})
                    Require((old[j]<10)==(g[j]<10),"new one-pixel bank tooth or notch");
            }
            if (g[i]>=10 || g[i-step]>=10 || g[i+step]>=10) continue;
            for (int sign : {-1,1}) {
                if (sign*(g[i]/2-g[i-step]/2)>0 && sign*(g[i]/2-g[i+step]/2)>0)
                    Require(old[i]<10 && old[i-step]<10 && old[i+step]<10 &&
                            sign*(old[i]/2-old[i-step]/2)>0 && sign*(old[i]/2-old[i+step]/2)>0,
                            "new one-pixel terrace tooth or notch");
            }
        }
    }
}

void TestBridges() {
    const auto bridge=CanyonBiomeId(CanyonBiome::Bridge);
    Require(bridge==16,"bridge ID must stay distinct from floor and stair IDs");
    bool horizontal=false, vertical=false;
    for (int seed=0; seed<12; ++seed) {
        auto params=BasicParams(seed);
        params.extra["riverChance"]=1;
        params.extra["riverBranchCount"]=1;
        params.extra["cliffDetailWeight"]=1;
        const auto plan=Generate(params);
        const auto& g=plan.biomes;
        const int w=plan.width, h=plan.depth;
        Require(Count(plan,CanyonBiome::Bridge)>0,"missing river bridge");
        Require(EvaluateMapQuality(plan).Passed(),"bridge not counted as walkable");
        for (int i=0; i<w*h; ++i) {
            if (g[i]!=bridge || (i%w && g[i-1]==bridge) || (i>=w && g[i-w]==bridge)) continue;
            int dx=1, dy=1;
            while (i%w+dx<w && g[i+dx]==bridge) ++dx;
            while (i/w+dy<h && g[i+dy*w]==bridge) ++dy;
            Require(dx==4 || dy==4,"bridge width must be four pixels");
            for (int y=0; y<dy; ++y) for (int x=0; x<dx; ++x)
                Require(g[i+y*w+x]==bridge,"bridge deck must be rectangular");
            bool across=dy==4 && i%w>0 && i%w+dx<w;
            bool down=dx==4 && i>=w && i/w+dy<h;
            for (int k=0; k<4; ++k) {
                across=across && g[i+k*w-1]<10 && g[i+k*w+dx]<10;
                down=down && g[i+k-w]<10 && g[i+k+dy*w]<10;
            }
            Require(across || down,"bridge must meet land at both ends");
            horizontal|=across;
            vertical|=down;
        }
    }
    Require(horizontal && vertical,"both bridge orientations must be covered");
}

void TestDenseCellFloorBalance() {
    for (double frequency : {.067, .074, .081}) {
        int counts[10] = {};
        for (int seed=0; seed<8; ++seed) {
            auto params = BasicParams(seed);
            params.width = params.depth = 200;
            params.extra["cellularFrequency"] = frequency;
            params.extra["cellularJitter"] = .74;
            params.extra["northHighBias"] = .16;
            params.extra["minLevel"] = 1;
            params.extra["maxLevel"] = 5;
            const auto plan = Generate(params);
            for (auto b : plan.biomes) if (b<10) ++counts[b];
        }
        for (int i=0; i<10; i+=2) {
            const int total = counts[i]+counts[i+1];
            Require(counts[i+1] > .30*total && counts[i+1] < .70*total,
                    "dense canyon lost floor balance at level "+std::to_string(i/2+1));
        }
    }
}

void TestCellGroupFrequency() {
    auto params=BasicParams(1);
    params.width=params.depth=200;
    params.extra["cellularFrequency"]=.046;
    params.extra["minLevel"]=1;
    params.extra["maxLevel"]=5;
    params.extra["cliffDetailWeight"]=0;
    int previous=0;
    std::size_t cells=0;
    for (double frequency : {.5,1.,2.}) {
        params.extra["cellGroupFrequency"]=frequency;
        const auto plan=Generate(params);
        if (!cells) cells=plan.regions.size();
        Require(plan.regions.size()==cells,"group frequency changed the cell partition");
        Require(EvaluateMapQuality(plan).Passed(),"grouped terrain violates canyon invariants");
        // Count connected terraces independently of the generator's cell graph.
        auto grid=plan.biomes;
        for (const auto& m:plan.markers) {
            const int i=m.y*plan.width+m.x;
            grid[i]=grid[i+1]=grid[i-1];
        }
        int groups=0;
        for (int i=0; i<40000; ++i) {
            if (grid[i]==255) continue;
            const int level=grid[i]/2;
            ++groups;
            std::vector<int> pending{i};
            grid[i]=255;
            while (!pending.empty()) {
                const int j=pending.back();
                pending.pop_back();
                for (int k : {j-200,j+200,j-1,j+1}) {
                    if (k<0 || k>=40000 || std::abs(k%200-j%200)>1 || grid[k]/2!=level) continue;
                    grid[k]=255;
                    pending.push_back(k);
                }
            }
        }
        Require(groups>previous,"higher group frequency must split the reference terrain");
        Require(plan.selectionReason.find("groups="+std::to_string(groups)+",")!=std::string::npos,
                "reported group count differs from terrain");
        previous=groups;
    }
    params.extra["minLevel"]=params.extra["maxLevel"]=2;
    const auto flat=Generate(params);
    Require(flat.selectionReason.find("groups=1,")!=std::string::npos,"single level must remain flat");
}

void TestGroupElevationBalance() {
    constexpr int samples = 16;
    double drift = 0;
    for (int seed=0; seed<samples; ++seed) {
        auto params = BasicParams(seed);
        params.width = params.depth = 160;
        params.extra["cellularFrequency"] = .098;
        params.extra["northHighBias"] = .53;
        const auto meanStepY = [&](double frequency) {
            params.extra["cellGroupFrequency"] = frequency;
            const auto plan = Generate(params);
            int steps = 0, sumY = 0;
            for (int i=plan.width; i<plan.width*plan.depth; ++i) {
                const auto north = plan.biomes[i-plan.width], south = plan.biomes[i];
                if (north>=10 || south>=10 || north/2==south/2) continue;
                Require(north/2>south/2,"group refinement inverted a terrace");
                ++steps;
                sumY += i/plan.width;
            }
            Require(steps>0,"missing elevation breaks on dense map");
            return double(sumY)/(steps*plan.depth);
        };
        const double baseline = meanStepY(1.);
        drift += meanStepY(2.)-baseline;
    }
    Require(std::abs(drift/samples)<.06,"group refinement systematically shifts terrace boundaries");
}

void TestNorthGradient() {
    constexpr int samples = 8;
    double bend[5] = {}, slope[3] = {};
    constexpr double curves[] = {-1.,-.3,0.,.3,1.};
    for (int seed=0; seed<samples; ++seed) {
        auto params = BasicParams(seed);
        params.width = params.depth = 200;
        params.extra["cellularFrequency"] = .098;
        params.extra["cellGroupFrequency"] = 1;
        params.extra["centerValleyRate"] = 0;
        params.extra["minLevel"] = 1;
        params.extra["maxLevel"] = 5;
        auto terrain = [&](double bias, double curve) {
            params.extra["northHighBias"] = bias;
            params.extra["northHighCurvature"] = curve;
            return Generate(params);
        };
        for (int k=0; k<5; ++k) {
            const auto curved = terrain(1.,curves[k]);
            int floors=0, highest=0, middle=0, middleY=0;
            for (int i=0; i<200*200; ++i) {
                const int x=i%200;
                // Equal areas: middle 20% vs both outer 10%, north vs south 20%.
                if (curved.biomes[i]<10) {
                    const int level=curved.biomes[i]/2+1;
                    ++floors;
                    if (level==5) ++highest;
                    if (level==3) {
                        ++middle;
                        middleY+=i/200;
                    }
                    const int weight = x>=80 && x<120 ? 1 : (x<20 || x>=180 ? -1 : 0);
                    bend[k] += weight*(curved.biomes[i]/2);
                }
            }
            if (curves[k]!=0.) {
                Require(highest>.12*floors && highest<.28*floors,
                        "curvature unbalanced the highest terrace");
                Require(middle>.1*floors && std::abs(double(middleY)/middle-99.5)<20,
                        "curvature moved the middle terrace away from the map center");
            }
        }
        for (int k=0; k<3; ++k) {
            const auto linear = terrain(.5*k,0.);
            for (int i=0; i<200*200; ++i) {
                const int y=i/200;
                if (linear.biomes[i]<10)
                    slope[k] += (y<40 ? 1 : (y>=160 ? -1 : 0))*(linear.biomes[i]/2);
            }
        }
        Require(terrain(0.,-1.).biomes==terrain(0.,1.).biomes,"zero bias must ignore curvature");
    }
    const double area = samples*40*200;
    Require(bend[1]<-.3*area && std::abs(bend[2])<.2*area && bend[3]>.3*area,
            "curvature must lower or raise the center relative to the sides");
    Require(bend[0]<1.3*bend[1] && bend[4]>1.3*bend[3],
            "curvature must continue strengthening beyond the circular gradient");
    Require(slope[0]+.5*area<slope[1] && slope[1]+.5*area<slope[2],
            "northHighBias must control the actual north-south elevation difference");
}

void TestMountainFoothills() {
    for (int seed=0; seed<12; ++seed) {
        auto params=BasicParams(seed);
        params.extra["northHighCurvature"]=1;
        params.extra["northHighBias"]=seed%2 ? .8 : 1.;
        params.extra["cellularFrequency"]=seed%3 ? .098 : .022;
        params.extra["cellGroupFrequency"]=seed%2 ? 2 : 1;
        params.extra["centerValleyRate"]=0;
        const int lo=seed%2+1;
        params.extra["minLevel"]=lo;
        params.extra["maxLevel"]=5;
        const auto plan=Generate(params);
        for (int y=0; y<plan.depth; ++y) for (int x=0; x<plan.width; ++x) {
            if (x>=5 && x<plan.width-5 && y<plan.depth-8) continue;
            Require(plan.biomes[y*plan.width+x]/2==lo-1,
                    "minimum level must wrap around both mountain sides up to the north edge");
        }
        Require(plan.biomes[plan.width/2]/2>lo-1,"mountain center must rise above its foothills");
        Require(EvaluateMapQuality(plan).Passed(),"invalid mountain terrain");
    }
}

void TestWrappedLevels() {
    for (int sign : {-1,1}) for (int seed=0; seed<6; ++seed) {
        auto params=BasicParams(seed);
        params.extra["northHighCurvature"]=sign;
        params.extra["northHighBias"]=seed%2 ? .8 : 1.;
        params.extra["cellularFrequency"]=seed%2 ? .022 : .065;
        params.extra["cellGroupFrequency"]=seed%3==0 ? .5 : seed%3;
        const int lo=seed==5 ? 2 : 1, hi=seed==5 ? 4 : 5;
        params.extra["minLevel"]=lo;
        params.extra["maxLevel"]=hi;
        const auto plan=Generate(params);
        const int w=plan.width, n=w*plan.depth, row=sign>0 ? 0 : n-w;
        auto grid=plan.biomes;
        for (const auto& m : plan.markers) {
            const int i=m.y*w+m.x;
            grid[i]=grid[i+1]=grid[i-1];
        }
        int left=0;
        for (int k=0; k<=hi-lo; ++k) {
            const int level=(sign>0 ? lo+k : hi-k)-1;
            const int start=left;
            while (left<w/2 && grid[row+left]/2==level) {
                Require(grid[row+w-1-left]/2==level,"asymmetric wrap at map edge");
                ++left;
            }
            Require(left>start,"missing wrapped level on the open edge");
            std::vector<int> pending{row+start};
            grid[row+start]=255;
            while (!pending.empty()) {
                const int i=pending.back();
                pending.pop_back();
                for (int j : {i-w,i+w,i-1,i+1}) {
                    if (j<0 || j>=n || std::abs(j%w-i%w)>1 || grid[j]/2!=level) continue;
                    grid[j]=255;
                    pending.push_back(j);
                }
            }
            Require(grid[row+w-1-start]==255,"wrapped terrace disconnected between sides");
        }
        Require(left==w/2,"unexpected level at the center of the open edge");
    }
}

void TestIntermediateCurvature() {
    auto params=BasicParams(1628512);
    params.width=params.depth=160;
    params.extra["cellularFrequency"]=.065;
    params.extra["cellGroupFrequency"]=1.65;
    params.extra["northHighBias"]=.9;
    params.extra["centerValleyRate"]=1;
    params.extra["minLevel"]=1;
    params.extra["maxLevel"]=5;
    for (int sign : {-1,1}) {
        auto contrast=[&](double strength,int expectedBands) {
            params.extra["northHighCurvature"]=sign*strength;
            const auto plan=Generate(params);
            const int w=plan.width, row=sign>0 ? 0 : w*(plan.depth-1);
            auto grid=plan.biomes;
            for (const auto& m : plan.markers) {
                const int i=m.y*w+m.x;
                grid[i]=grid[i+1]=grid[i-1];
            }
            int delta=0;
            for (int i=0; i<w*plan.depth; ++i) {
                const int x=i%w;
                const int weight=x>=64 && x<96 ? 1 : (x<16 || x>=144 ? -1 : 0);
                delta+=weight*(grid[i]/2);
            }
            int bands=0;
            for (int x=0; x<w/2; ++x) {
                const int start=row+x;
                if (grid[start]==255) continue;
                const int level=grid[start]/2;
                std::vector<int> pending{start};
                grid[start]=255;
                bool connected=false;
                while (!pending.empty()) {
                    const int i=pending.back();
                    pending.pop_back();
                    if (i>=row+w/2 && i<row+w) connected=true;
                    for (int j : {i-w,i+w,i-1,i+1}) {
                        if (j<0 || j>=w*plan.depth || std::abs(i%w-j%w)>1 || grid[j]/2!=level) continue;
                        grid[j]=255;
                        pending.push_back(j);
                    }
                }
                if (connected) ++bands;
            }
            Require(bands==expectedBands,"intermediate curvature lost a connected wrap");
            return sign*double(delta)/(32*plan.depth);
        };
        const double mild=contrast(.7,3), strong=contrast(.9,4);
        Require(mild>.6 && strong>mild+.15,"curvature must progressively bend both slopes");
        Require(std::abs(contrast(.81,4)-contrast(.79,4))<.35 &&
                std::abs(contrast(.91,4)-contrast(.89,4))<.35,
                "abrupt intermediate curvature change");
    }
}

void TestNarrowContourTips() {
    for (int seed : {1,2,3,4}) {
        auto params=BasicParams(seed);
        params.width=params.depth=160;
        params.extra["cellularFrequency"]=.065;
        params.extra["cellGroupFrequency"]=1.65;
        params.extra["northHighBias"]=.9;
        params.extra["cliffDetailWeight"]=.75;
        params.extra["minLevel"]=1;
        params.extra["maxLevel"]=5;
        for (double curve : {-.9,.7,.9,1.}) {
            params.extra["northHighCurvature"]=curve;
            const auto plan=Generate(params);
            auto grid=plan.biomes;
            for (const auto& m : plan.markers) {
                const int i=m.y*plan.width+m.x;
                grid[i]=grid[i+1]=grid[i-1];
            }
            for (int level=1; level<5; ++level) {
                std::vector<int> depth(plan.width);
                for (int i=0; i<plan.width*plan.depth; ++i)
                    depth[i%plan.width]+=grid[i]/2>=level;
                for (int x=1; x<plan.width-1; ++x) {
                    int low=depth[x], high=depth[x];
                    for (int j=x; j<x+4 && j+1<plan.width; ++j) {
                        low=std::min(low,depth[j]);
                        high=std::max(high,depth[j]);
                        Require(low-std::max(depth[x-1],depth[j+1])<6 &&
                                std::min(depth[x-1],depth[j+1])-high<6,
                                "long narrow finger or slot on curved terrace");
                    }
                }
            }
        }
    }
}

void TestMountainCellEdges() {
    auto params=BasicParams(1628512);
    params.width=params.depth=160;
    params.extra["cellularFrequency"]=.0625;
    params.extra["cellularJitter"]=0;
    params.extra["northHighCurvature"]=1;
    params.extra["northHighBias"]=1;
    params.extra["cliffDetailWeight"]=0;
    params.extra["minLevel"]=1;
    params.extra["maxLevel"]=5;
    const auto plan=Generate(params);
    int contacts=0;
    for (int i=plan.width; i<plan.width*plan.depth; ++i) {
        const auto a=plan.biomes[i-plan.width], b=plan.biomes[i];
        if (a>=10 || a<2 || b>=2) continue;
        // Without jitter, the 16px lattice changes owners at 8 or 9 modulo 16.
        const int y=i/plan.width;
        Require(y%16==8 || y%16==9,"mountain foothill cut through a cellular face");
        ++contacts;
    }
    Require(contacts>plan.width/2,"missing mountain foothill contacts");
}

void TestRandomDefaultsAreReproducible() {
    MapGenParams params;
    params.width = 160;
    params.depth = 160;
    params.seed = 9901;
    params.extra["generationRetries"] = 1;
    params.extra["riverChance"] = 0;
    const MapPlan first = Generate(params);
    const MapPlan second = Generate(params);
    Require(first.resolvedParams == second.resolvedParams,
        "omitted parameters must resolve reproducibly from the seed");
    Require(first.biomes == second.biomes,
        "omitted parameter resolution must preserve full output determinism");
}

}  // namespace

int main() {
    try {
        TestDeterministicAndConnected();
        TestExplicitCellularParameters();
        TestRandomDefaultsAreReproducible();
        TestCellEdgesAndTrails();
        TestTerraces();
        TestBoundariesAndLadders();
        TestWaterHeight();
        TestCliffDetail();
        TestDetailWidth();
        TestBridges();
        TestDenseCellFloorBalance();
        TestCellGroupFrequency();
        TestGroupElevationBalance();
        TestNorthGradient();
        TestMountainFoothills();
        TestWrappedLevels();
        TestIntermediateCurvature();
        TestNarrowContourTips();
        TestMountainCellEdges();
        return 0;
    } catch (const std::exception& exception) {
        std::cerr << exception.what() << '\n';
        return 1;
    }
}
