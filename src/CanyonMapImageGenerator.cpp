#include "CanyonMapImageGenerator.h"
#include "utils.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <numeric>
#include <queue>
#include <random>
#include <tuple>

namespace {
using Grid = std::vector<int>;
using Seed = std::uint32_t;
using Options = std::unordered_map<std::string, double>;

Seed Series(Seed seed, const char* name) {
    for (; *name; ++name) seed = (seed ^ static_cast<unsigned char>(*name)) * 16777619u;
    return seed;
}

struct Range {
    const char* key;
    double low, high, minimum, maximum;
    bool integer = false;
};

constexpr Range ranges[] = {
    {"cellularFrequency", .017, .026, .001, .2},
    {"cellularJitter", .22, .46, 0, 1},
    {"cellularOctaves", 2, 3, 1, 4, true},
    {"minLevel", 1, 2, 1, 3, true}, {"maxLevel", 4, 5, 2, 5, true},
    {"northHighBias", .7, .96, 0, 1},
    {"northHighCurvature", -.25, .25, -1, 1},
    {"cellGroupFrequency", .95, 1.05, .5, 2},
    {"horizontalGroupRate", .55, .82, 0, 1}, {"verticalGroupRate", .10, .28, 0, 1},
    {"centerValleyRate", .2, .5, 0, 1},
    {"roomMinArea", 48, 84, 4, 4096, true},
    {"roomCountMin", 8, 12, 2, 256, true}, {"roomCountMax", 18, 28, 2, 1024, true},
    {"roomCoverage", .34, .46, .1, .85}, {"largeRoomRate", .15, .32, 0, 1},
    {"corridorWidth", 4, 6, 2, 20, true}, {"mainCorridorWidth", 7, 10, 2, 32, true},
    {"corridorWidthVariation", .22, .44, 0, 1}, {"corridorBendiness", .32, .65, 0, 1},
    {"horizontalConnectionBias", .58, .82, 0, 1},
    {"loopRate", .12, .32, 0, 1}, {"deadEndRate", .12, .3, 0, 1},
    {"doorSpacing", 3, 6, 1, 16, true}, {"edgeMargin", 3, 7, 1, 16, true},
    {"northBoundary", 0, 3, 0, 3, true}, {"southBoundary", 0, 2, 0, 2, true},
    {"riverDropOffset", 3, 6, 1, 16, true},
    {"cliffDetailWeight", .50, .75, 0, 1},
    {"riverChance", .72, .96, 0, 1}, {"riverBranchCount", 1, 2, 0, 8, true},
    {"riverWidth", 5, 8, 1, 16, true}, {"riverWidthVariation", .20, .42, 0, 1},
    {"branchWidthMultiplier", 1.2, 1.6, 1, 3}, {"generationRetries", 6, 10, 1, 20, true}
};

struct Sets {
    Grid parent;
    explicit Sets(int n) : parent(n) { std::iota(parent.begin(), parent.end(), 0); }
    int root(int a) {
        while (a != parent[a]) a = parent[a] = parent[parent[a]];
        return a;
    }
    bool join(int a, int b) {
        a = root(a);
        b = root(b);
        if (a == b) return false;
        parent[b] = a;
        return true;
    }
};

struct Cell {
    int area = 0, x = 0, y = 0, center = -1, level = 0;
    MapPlanRegion bounds;
};

struct Canyon {
    const int w, h, n;
    const Seed seed;
    const Options& params;
    Grid owner, edge, water, rim, rowLevel;
    Grid wrappedLevels;
    bool hasWrap=false;
    std::vector<Cell> cells;
    std::map<std::pair<int,int>, Grid> borders;
    std::vector<double> path;
    bool valley;

    Canyon(int width, int height, Seed s, const Options& options)
        : w(width), h(height), n(w*h), seed(s), params(options),
          owner(n), edge(n), water(n), rim(n), rowLevel(h), path(n, -100),
          valley(random(0, 0, 99) < p("centerValleyRate")) {}

    double p(const char* key) const { return params.at(key); }
    int integer(const char* key) const { return static_cast<int>(p(key)); }
    double random(int x, int y, Seed salt) const {
        return mapgen::HashNoise2D(x, y, seed + salt * 977u);
    }
    double noise(int x, int y, float scale, Seed salt) const {
        return mapgen::ValueNoise2D(x / scale, y / scale, seed + salt * 977u) * 2 - 1;
    }
    template<class F> void neighbors(int i, F visit) const {
        if (i % w) visit(i-1);
        if (i % w != w-1) visit(i+1);
        if (i >= w) visit(i-w);
        if (i < n-w) visit(i+w);
    }

    Grid splitWrappedBands(Grid& area, const Grid& straight, double strength) {
        const double curve=p("northHighCurvature");
        const int lo=integer("minLevel"), hi=integer("maxLevel"), breaks=hi-lo;
        // Work from the open end of the nested bands. Reflect both depth
        // and elevation for a valley so the ordering remains north-high.
        auto pixel=[&](int x,int y) { return (curve>0 ? y : h-1-y)*w+x; };
        Grid band(n,curve>0 ? lo : hi), outer(w,h);
        const double spacing=std::min(1.,strength*3);
        const int gap=std::max(1,int(std::round(spacing*std::max(4,h/24))));
        const int margin=int(std::round(spacing*(h/16)));
        for (int k=0; k<breaks; ++k) {
            const double t=double(k)/breaks;
            const double radius=.46-.31*t+.42*(1-strength);
            std::vector<double> targets(w);
            double sum=0;
            for (int x=0; x<w; ++x) {
                const double dx=(x+.5)/w-.5;
                if (std::abs(dx)>=radius) {
                    hasWrap=true;
                    continue;
                }
                int start=0;
                while (start<h && !straight.empty() &&
                       (curve>0 ? straight[pixel(x,start)]>lo+k : straight[pixel(x,start)]<hi-k))
                    ++start;
                const double u=dx/radius;
                const double variation=.055+.16*(1-p("northHighBias"));
                const double dip=valley ? .12*std::max(0.,1-4*std::abs(dx)) : 0.;
                const double depth=.16+(.76-.68*t)*std::sqrt(1-u*u*u*u)
                    +variation*noise(x,k*47,24,83)+(curve>0 ? -dip : dip);
                // Move the actual break, not the integer levels on either side.
                // Pull the flanks back progressively before they reach the edge.
                const double bend=strength*(1-strength)*(1-4*u*u);
                targets[x]=(1-strength)*start+(strength*depth+.36*bend)*h;
                sum+=targets[x];
            }
            // Center intermediate contours without changing either endpoint.
            const double evenDepth=double(h)*(breaks-k)/(breaks+1);
            const double correction=(evenDepth-sum/w)*4*strength*(1-strength);
            Grid limit(w), caps(w);
            int begin=w, end=0;
            for (int x=0; x<w; ++x) {
                if (std::abs((x+.5)/w-.5)>=radius) continue;
                begin=std::min(begin,x);
                end=x+1;
                const int left=std::max(0,x-1), right=std::min(w-1,x+1);
                // Adjacent columns must overlap on the surrounding terrace.
                const int cap=std::min({outer[left],outer[x],outer[right]})-(k ? gap : margin);
                caps[x]=cap;
                const int first=(breaks-k)*gap;
                const double target=targets[x]+correction;
                int best=0;
                for (int y=first; y<=cap && y<h; ++y) {
                    if (owner[pixel(x,y)]==owner[pixel(x,y-1)]) continue;
                    if (!best || std::abs(y-target)<std::abs(best-target)) best=y;
                }
                // A sparse cell can span several bands. Subdivide only if
                // no shared edge leaves room for the remaining terraces.
                if (!best) best=std::clamp(int(std::round(target/gap))*gap,first,cap);
                limit[x]=best;
            }
            // Close then open the depth profile. Min/max retain stepped cell
            // edges while removing both fingers and slots under five columns.
            Grid scratch(w);
            for (bool minimum : {false,true,true,false}) {
                for (int x=begin; x<end; ++x) {
                    int value=limit[x];
                    for (int j=std::max(begin,x-2); j<std::min(end,x+3); ++j)
                        value=minimum ? std::min(value,limit[j]) : std::max(value,limit[j]);
                    // Cap after closing: the overlap constraint can itself
                    // leave a narrow finger, removed by the following opening.
                    scratch[x]=minimum ? std::min(value,caps[x]) : value;
                }
                limit.swap(scratch);
            }
            for (int x=begin; x<end; ++x) {
                limit[x]=std::min(limit[x],caps[x]);
                for (int y=0; y<limit[x]; ++y) band[pixel(x,y)]+=curve>0 ? 1 : -1;
            }
            outer.swap(limit);
        }
        Grid pieces(n,-1), pending, levels;
        area.clear();
        for (int i=0; i<n; ++i) if (pieces[i]<0) {
            pending.push_back(i);
            pieces[i]=static_cast<int>(area.size());
            area.push_back(0);
            levels.push_back(band[i]);
            while (!pending.empty()) {
                const int a=pending.back();
                pending.pop_back();
                ++area.back();
                neighbors(a,[&](int b) {
                    if (pieces[b]<0 && owner[b]==owner[a] && band[b]==band[a]) {
                        pieces[b]=pieces[a];
                        pending.push_back(b);
                    }
                });
            }
        }
        owner.swap(pieces);
        return levels;
    }

    void partition() {
        const double frequency = p("cellularFrequency"), jitter = p("cellularJitter");
        const int cols = int(w * frequency) + 6, rows = int(h * frequency) + 6;
        std::vector<std::pair<double,double>> sites;
        for (int y = 0; y < rows; ++y) for (int x = 0; x < cols; ++x) {
            const double angle = random(x, y, 1) * 6.283185307;
            sites.emplace_back(x + jitter * std::cos(angle), y + jitter * std::sin(angle));
        }
        Grid area(sites.size());
        for (int i = 0; i < n; ++i) {
            const double x = 2 + (i%w) * frequency, y = 2 + (i/w) * frequency;
            double best = 100;
            for (int ry = int(y)-2; ry <= int(y)+2; ++ry)
                for (int rx = int(x)-2; rx <= int(x)+2; ++rx) {
                    const int id = ry*cols+rx;
                    const auto [sx,sy] = sites[id];
                    const double distance = std::abs(x-sx) + std::abs(y-sy);
                    if (distance < best) { best = distance; owner[i] = id; }
                }
            ++area[owner[i]];
        }
        const double strength=std::abs(p("northHighCurvature"))*std::min(1.,p("northHighBias")/.25);
        Grid bands;
        if (strength>0 && integer("minLevel")!=integer("maxLevel")) {
            Grid straight;
            if (strength<1) {
                Grid raw=owner;
                buildCells(area,{});
                const Grid levels=straightLevels(contactsAbove());
                straight.reserve(n);
                for (int a : owner) straight.push_back(levels[a]);
                owner.swap(raw);
                cells.clear();
                borders.clear();
                std::fill(edge.begin(),edge.end(),0);
            }
            bands=splitWrappedBands(area,straight,strength);
        }
        buildCells(area,bands);
    }

    void buildCells(const Grid& area, const Grid& bands) {
        const double frequency=p("cellularFrequency");
        // Absorb clipped slivers into their longest larger neighbor on the same slope.
        std::vector<std::map<int,int>> shared(area.size());
        for (int i = 0; i < n; ++i) neighbors(i, [&](int j) {
            if (owner[i] != owner[j]) ++shared[owner[i]][owner[j]];
        });
        Sets groups(static_cast<int>(area.size()));
        const int minimum = std::min(integer("roomMinArea"), std::max(4, int(.32/(frequency*frequency))));
        for (int a = 0; a < int(area.size()); ++a) if (area[a] < minimum) {
            int best = 0;
            for (auto [b,len] : shared[a]) if (area[b] > area[a] && len > best &&
                    (bands.empty() || bands[a]==bands[b])) {
                groups.parent[a] = b;
                best = len;
            }
        }
        Grid ids(area.size(), -1);
        for (int i = 0; i < n; ++i) {
            const int root = groups.root(owner[i]);
            if (ids[root] < 0) {
                ids[root] = static_cast<int>(cells.size());
                if (!bands.empty()) wrappedLevels.push_back(bands[root]);
                cells.emplace_back();
                auto& r = cells.back().bounds;
                r.kind = "canyon_room";
                r.id = ids[root];
                r.x0 = w;
                r.y0 = h;
            }
            owner[i] = ids[root];
            Cell& c = cells[owner[i]];
            ++c.area;
            c.x += i%w;
            c.y += i/w;
            auto& r = c.bounds;
            r.x0 = std::min(r.x0, i%w);
            r.y0 = std::min(r.y0, i/w);
            r.x1 = std::max(r.x1, i%w);
            r.y1 = std::max(r.y1, i/w);
        }
        for (auto& c : cells) { c.x /= c.area; c.y /= c.area; }
        for (int i = 0; i < n; ++i) neighbors(i, [&](int j) {
            if (owner[i] == owner[j]) return;
            edge[i] = 1;
            if (owner[i] < owner[j]) borders[{owner[i],owner[j]}].push_back(i);
        });
    }

    int groupCount(const Grid& heights, bool checkWrap=false) const {
        int count = static_cast<int>(cells.size());
        Sets groups(count);
        for (const auto& [pair,line] : borders) {
            const auto [a,b] = pair;
            if (heights[a]==heights[b] && groups.join(a,b)) --count;
        }
        if (checkWrap) {
            const int row=p("northHighCurvature")>0 ? 0 : n-w;
            std::array<int,6> roots;
            roots.fill(-1);
            for (int x=0; x<w; ++x) {
                const int a=owner[row+x], level=wrappedLevels[a];
                if (heights[a]!=level) return 0;
                int& root=roots[level];
                if (root<0) root=groups.root(a);
                if (root!=groups.root(a)) return 0;
            }
            for (int x=0; x<w; ++x) {
                const int a=owner[n-w-row+x];
                if (heights[a]!=wrappedLevels[a]) return 0;
            }
        }
        return count;
    }

    Grid straightLevels(const std::vector<Grid>& above) {
        const int lo = integer("minLevel"), hi = integer("maxLevel");
        const double bias = p("northHighBias");
        for (auto& c : cells) {
            const double gradient = 1-(c.y+.5)/h;
            const double north = .5 + bias*(gradient-.5);
            const double relief = noise(c.x,c.y,55,31) * (1-bias) * .6;
            const double dip = valley ? .22 * std::max(0., 1-std::abs(2.*c.x/w-1)*2) : 0.;
            c.level = std::clamp(lo + int((north+relief-dip)*(hi-lo+1)), lo, hi);
        }
        for (const auto& [pair, line] : borders) {
            const auto [a,b] = pair;
            auto& u = cells[a];
            auto& v = cells[b];
            const bool across = std::abs(u.x-v.x) > std::abs(u.y-v.y);
            if (line.size() < 5 || std::abs(u.level-v.level) != 1) continue;
            const double rate = across ? p("horizontalGroupRate") : p("verticalGroupRate");
            if (random(a,b,4) < rate &&
                std::abs(u.y-v.y) < h*.6/(hi-lo+1)) {
                v.level = u.level;
            }
        }
        Grid base;
        for (const auto& c : cells) base.push_back(c.level);
        order(base,above,1);
        return base;
    }

    std::vector<Grid> contactsAbove() const {
        // Enforce the north/south partial order on actual pixel contacts, not box centers.
        std::vector<Grid> above(cells.size());
        for (int i = w; i < n; ++i) if (owner[i] != owner[i-w])
            above[owner[i]].push_back(owner[i-w]);
        return above;
    }

    void order(Grid& heights, const std::vector<Grid>& links, int direction) const {
        const int lo=integer("minLevel"), hi=integer("maxLevel");
        const int start = direction>0 ? hi : lo;
        const int end = direction>0 ? lo : hi;
        for (int lv=start; lv!=end; lv-=direction) {
            Grid pending;
            for (int a = 0; a < int(cells.size()); ++a) if (heights[a] == lv) pending.push_back(a);
            while (!pending.empty()) {
                int a=pending.back();
                pending.pop_back();
                for (int b : links[a]) if (direction*(lv-heights[b])>0) {
                    heights[b] = lv;
                    pending.push_back(b);
                }
            }
        }
    }

    int terraces() {
        const int lo=integer("minLevel"), hi=integer("maxLevel");
        const auto above=contactsAbove();
        const Grid base=wrappedLevels.empty() ? straightLevels(above) : wrappedLevels;
        std::vector<Grid> below(cells.size());
        for (int a=0; a<int(cells.size()); ++a)
            for (int b : above[a]) below[b].push_back(a);
        Grid best = base;
        const double frequency = p("cellGroupFrequency");
        const int count = groupCount(base);
        const int target = std::clamp(int(std::round(count*frequency)),std::min(2,count),int(cells.size()));
        int achieved = count;
        const int trials = target==count ? 0 : (target<count ? (1<<(hi-lo)) : 16);
        Grid contacts;
        if (target>count && !wrappedLevels.empty() && !hasWrap) {
            for (int i=w; i<n; ++i)
                if (owner[i]!=owner[i-w]) contacts.push_back(i);
        }
        auto meanBreakY = [&](const Grid& levels) {
            int sum=0, steps=0;
            for (int i : contacts) if (levels[owner[i]]!=levels[owner[i-w]]) {
                sum+=i/w;
                ++steps;
            }
            return steps ? double(sum)/steps : .5*h;
        };
        const double center=meanBreakY(base);
        int bestChange = 0;
        // Compare only ordered layouts: enforcing north-high can reconnect split groups.
        for (int trial=0; trial<trials; ++trial) {
            Grid candidate = base;
            if (target<count) {
                // Each bit retains one of the at most four elevation breaks.
                if (!trial) continue;
                Grid bands{0};
                for (int lv=lo; lv<hi; ++lv)
                    bands.push_back(bands.back()+((trial>>(lv-lo))&1));
                for (int& lv : candidate)
                    lv = lo+int(std::round(double(bands[lv-lo])*(hi-lo)/bands.back()));
            } else {
                const double amplitude = .55 + .10*trial;
                for (int i=0; i<int(cells.size()); ++i) {
                    const int offset = int(std::round(amplitude*(2*random(i,trial,32)-1)));
                    candidate[i] = std::clamp(base[i]+offset,lo,hi);
                }
                // Both envelopes are north-high. Their midpoint avoids spreading
                // every positive perturbation northward while erasing negative ones.
                Grid lower = candidate;
                order(candidate,above,1);
                order(lower,below,-1);
                const int roundUp = trial%2;
                for (int i=0; i<int(cells.size()); ++i)
                    candidate[i] = (candidate[i]+lower[i]+roundUp)/2;
            }
            const int groups = groupCount(candidate,hasWrap);
            if (groups<std::min(2,count)) continue;
            // Before bands reach the sides, keep refinement from relocating
            // the entire slope by more than a typical terrace half-width.
            if (!contacts.empty() && std::abs(meanBreakY(candidate)-center)>.5*h/(hi-lo+1)) continue;
            int change=0;
            for (int i=0; i<int(cells.size()); ++i)
                change+=cells[i].area*std::abs(candidate[i]-base[i]);
            if (std::make_pair(std::abs(groups-target),change) <
                std::make_pair(std::abs(achieved-target),bestChange)) {
                best = std::move(candidate);
                achieved = groups;
                bestChange = change;
            }
        }
        for (int i=0; i<int(cells.size()); ++i) cells[i].level=best[i];
        return achieved;
    }

    // Dijkstra runs only on the two pixels straddling a shared Voronoi edge.
    Grid channel(const Grid& sources, int side, double target) const {
        using State = std::pair<double,int>;
        std::priority_queue<State,std::vector<State>,std::greater<State>> queue;
        std::vector<double> distance(n, 1e20);
        Grid parent(n, -1);
        for (int i : sources) {
            distance[i] = side == 0 ? std::abs(i%w-target)*1.8 : 0;
            queue.emplace(distance[i],i);
        }
        int end = -1;
        double best = 1e20;
        while (!queue.empty()) {
            auto [d,i] = queue.top();
            queue.pop();
            if (d > distance[i]) continue;
            const int x = i%w, y = i/w;
            if ((side == 0 && y == h-1) || (side < 0 && x == 0) || (side > 0 && x == w-1)) {
                const double score = d + (side ? std::abs(y-target) : std::abs(x-w*.5))*1.5;
                if (score < best) { best = score; end = i; }
                continue;
            }
            neighbors(i,[&](int j) {
                if (!edge[j] || water[j]) return;
                const double lateral = std::abs(double(j%w)/w-.5);
                const double cost = d + 1 + (side ? 0 : 5*lateral*lateral) +
                    (j == i-w ? 3. : 0.) + .3*random(j%w,j/w,11);
                if (cost < distance[j]) {
                    distance[j] = cost;
                    parent[j] = i;
                    queue.emplace(cost,j);
                }
            });
        }
        Grid line;
        for (; end >= 0; end = parent[end]) line.push_back(end);
        std::reverse(line.begin(),line.end());
        return line;
    }

    void widen(const Grid& line, bool branch, int junction = -1) {
        const double width = p("riverWidth");
        for (int i : line) {
            const int x = i%w, y = i/w;
            double scale = (.84 + .46*y/h) * (1 + noise(x,y,21,21)*p("riverWidthVariation"));
            if (branch) scale *= .74;
            if (i == junction) scale *= p("branchWidthMultiplier");
            const double r = std::max(.5, width*.5*scale);
            const int radius = int(r);
            for (int dy = -radius; dy <= radius; ++dy) for (int dx = -radius; dx <= radius; ++dx) {
                if (dx*dx+dy*dy > r*r || x+dx < 0 || x+dx >= w || y+dy < 0 || y+dy >= h) continue;
                water[i+dy*w+dx] = 1;
            }
        }
    }

    bool rivers() {
        Grid starts;
        for (int x = 0; x < w; ++x) if (edge[x]) starts.push_back(x);
        Grid main = channel(starts,0,w*(.22+.56*random(1,1,5)));
        if (main.empty()) return false;
        const int count = integer("riverBranchCount");
        for (int i : main) water[i] = 1;
        std::vector<Grid> forks;
        for (int b = 0; b < count; ++b) {
            const double t = (b+1.)/(count+1);
            Grid roots;
            for (int i : main) if (std::abs(i/w-t*h) < .3*h) roots.push_back(i);
            const int sign = (b%2 == 0) == (random(1,3,9)<.5) ? 1 : -1;
            auto line = channel(roots,sign,std::min(h*.9,(t+.2)*h));
            if (line.size() < 5) continue;
            for (int i : line) water[i] = 1;
            forks.push_back(std::move(line));
        }
        widen(main,false);
        for (const auto& line : forks) {
            widen(line,true);
            widen({line.front()},false,line.front());
        }
        return true;
    }

    // Manhattan distance to a row of sites, evaluated at the map edge.
    Grid rimDistances(int row, int spacing, int depth, bool outside) const {
        Grid distance(w, w+h);
        const Seed salt = outside ? 81 : 83;
        for (int x=outside ? 0 : spacing/5; x<w; x+=spacing) {
            const int shift = int((random(x,row,salt)-.5)*spacing*1.6*p("cellularJitter"));
            const int site = std::clamp(x+shift,0,w-1);
            const int weight = int(depth*(.08+.66*random(x,row,salt+1)));
            distance[site] = std::min(distance[site],weight);
        }
        if (outside) distance.front() = distance.back() = 0;
        for (int x=1; x<w; ++x) distance[x] = std::min(distance[x],distance[x-1]+1);
        for (int x=w-2; x>=0; --x) distance[x] = std::min(distance[x],distance[x+1]+1);
        return distance;
    }

    int rimSpacing() const {
        return std::clamp(int(1./p("cellularFrequency")), 8, std::min(w/2,h/3));
    }
    int rimLimit() const { return std::min(int(h*.20), int(.8*rimSpacing())); }

    void boundary(bool north) {
        const int mode = integer(north ? "northBoundary" : "southBoundary");
        if (!mode) return;
        const int row = north ? 0 : n-w;
        const int spacing = rimSpacing(), depth = rimLimit();
        const Grid outer = rimDistances(row,spacing,depth,true);
        const Grid inner = rimDistances(row,spacing,depth,false);
        for (int x=0; x<w; ++x) {
            // Equidistant where outer[x]+d == inner[x]+depth-d.
            const int size = std::clamp((depth+inner[x]-outer[x])/2,2,depth);
            for (int d=0; d<size; ++d) {
                const int i = row+x+(north ? d : -d)*w;
                rim[i] = mode;
                water[i] = mode==2;
            }
        }
    }

    bool dry(int i) const { return !water[i] && !rim[i]; }

    void waterLevels() {
        Grid bank(h,3), contact(h);
        for (int i=0; i<n; ++i) if (water[i]) {
            int& level = bank[i/w];
            level = std::min(level,cells[owner[i]].level);
            neighbors(i,[&](int j) {
                level = std::min(level,cells[owner[j]].level);
                if (j>=w && owner[j]!=owner[j-w]) contact[j/w]=1;
            });
            if (i>=w && owner[i]!=owner[i-w]) contact[i/w]=1;
        }
        // Lower the entire cross-section upstream, never downstream of a lower bank.
        const int offset = integer("riverDropOffset");
        Grid drops(h,3);
        int level = 3;
        for (int y=0; y<h; ++y) if (bank[y]<level) {
            level = bank[y];
            int cut = std::max(0,y-offset);
            while (cut>0 && contact[cut]) --cut;
            drops[cut] = std::min(drops[cut],level);
        }
        level = 3;
        for (int y = 0; y < h; ++y) {
            level = std::min(level,drops[y]);
            rowLevel[y] = level;
            for (int x = 0; x < w; ++x) if (water[y*w+x]) water[y*w+x] = level;
        }
    }

    void stroke(int a, int b, double ra, double rb) {
        const int ax = a%w, ay = a/w, bx = b%w, by = b/w;
        const int steps = std::max(1,std::max(std::abs(ax-bx),std::abs(ay-by)));
        for (int k = 0; k <= steps; ++k) {
            const double t = double(k)/steps;
            const double x = ax+t*(bx-ax), y = ay+t*(by-ay), r = ra+t*(rb-ra);
            const int margin = int(r)+6;
            for (int j = std::max(0,int(y)-margin); j <= std::min(h-1,int(y)+margin); ++j)
                for (int i = std::max(0,int(x)-margin); i <= std::min(w-1,int(x)+margin); ++i) {
                    double& value = path[j*w+i];
                    value = std::max(value,r-std::sqrt((i-x)*(i-x)+(j-y)*(j-y)));
                }
        }
    }

    bool ladderSite(int i, int upper, int lower) const {
        if (i<w || i>=n-w || i%w<1 || i%w+2>=w) return false;
        for (int j=i-1; j<=i+2; ++j)
            if (!dry(j) || !dry(j-w) || owner[j]!=lower || owner[j-w]!=upper) return false;
        return dry(i+w) && dry(i+w+1) && owner[i+w]==lower && owner[i+w+1]==lower;
    }

    void trails(MapPlan& plan) {
        for (int i = 0; i < n; ++i) if (dry(i)) {
            auto& c = cells[owner[i]];
            auto dist = [&](int j) { return std::abs(j%w-c.x)+std::abs(j/w-c.y); };
            if (c.center < 0 || dist(i) < dist(c.center)) c.center = i;
        }
        const int margin = integer("edgeMargin");
        const double target = std::clamp(double(n)*p("cellularFrequency")*p("cellularFrequency"),
            p("roomCountMin"),p("roomCountMax"));
        const double roomScale = std::clamp(std::sqrt(cells.size()/target),.85,1.12);
        for (auto& c : cells) if (c.center >= 0) {
            const bool large = random(c.x,c.y,7)<p("largeRoomRate");
            c.bounds.role = large ? "large" : "room";
            plan.regions.push_back(c.bounds);
            const double radius = std::min(42., std::sqrt(c.area)*p("roomCoverage")*(large ? .76 : .50)*roomScale);
            const int reach = int(radius*.7);
            const int end = c.y*w+std::min(w-1,c.x+reach);
            stroke(c.center,owner[end]==c.bounds.id ? end : c.center,radius,radius*.82);
        }
        using Link = std::tuple<double,int,int,int,bool>;
        std::vector<Link> links;
        for (auto& [pair,line] : borders) {
            const auto [a,b] = pair;
            const auto& u = cells[a];
            const auto& v = cells[b];
            if (u.center < 0 || v.center < 0) continue;
            const bool horizontal = std::abs(u.x-v.x)>std::abs(u.y-v.y);
            double best = 1e20;
            int gate = -1;
            const int lower = u.level<v.level ? a : b;
            const int upper = lower==a ? b : a;
            bool ladder = false;
            for (int i : line) {
                if (rim[i]) continue;
                const int bottom = a==lower ? i : i+w;
                const bool valid = u.level!=v.level && ladderSite(bottom,upper,lower);
                if (ladder && !valid) continue;
                const int x = i%w, y = i/w;
                double score = std::abs(x-(u.x+v.x)*.5)+std::abs(y-(u.y+v.y)*.5);
                if (std::min({x,y,w-1-x,h-1-y}) < margin) score += 50;
                if (water[i]) score += w+h;
                if ((valid && !ladder) || score < best) {
                    gate = valid ? bottom : i;
                    best = score;
                    ladder = valid;
                }
            }
            if (gate<0) continue;
            const double cost = (horizontal ? 1.35-p("horizontalConnectionBias") : 1.) +
                .5*random(a,b,23) + .3*std::abs(u.level-v.level) +
                8./line.size() + (water[gate] ? 10 : 0) + (u.level!=v.level && !ladder ? 5 : 0);
            links.emplace_back(cost,a,b,gate,ladder);
        }
        std::sort(links.begin(),links.end());
        Sets tree(static_cast<int>(cells.size()));
        Grid degree(cells.size());
        Grid lastGate(cells.size(),-1);
        const int spacing = integer("doorSpacing");
        Grid reserved(n);
        for (const auto& [cost,a,b,gate,ladder] : links) {
            const bool main = tree.join(a,b);
            const auto close = [&](int j) {
                return j>=0 && std::abs(j%w-gate%w)+std::abs(j/w-gate/w)<spacing;
            };
            if (!main && (close(lastGate[a]) || close(lastGate[b]))) continue;
            if (!main && (water[gate] || (!ladder && cells[a].level!=cells[b].level) || random(a,b,25) > p("loopRate") ||
                (std::min(degree[a],degree[b]) == 1 && random(a,b,26)<p("deadEndRate")))) continue;
            ++degree[a]; ++degree[b];
            lastGate[a] = lastGate[b] = gate;
            const double radius = .5*p(main ? "mainCorridorWidth" : "corridorWidth");
            for (int id : {a,b}) {
                const int center = cells[id].center;
                const int cx = center%w, cy = center/w;
                const double offset = (random(a,id,62)-.5)*p("corridorBendiness")*.52;
                const int x = std::clamp(int((cx+gate%w)*.5+offset*(cy-gate/w)),0,w-1);
                const int y = std::clamp(int((cy+gate/w)*.5+offset*(gate%w-cx)),0,h-1);
                const int mid = owner[y*w+x]==id ? y*w+x : center;
                stroke(center,mid,radius*1.25,radius);
                stroke(mid,gate,radius,radius);
            }
            if (ladder && !reserved[gate] && !reserved[gate+1]) {
                for (int dy=-1; dy<=1; ++dy) for (int dx=-1; dx<=2; ++dx)
                    reserved[gate+dy*w+dx]=1;
                MapPlanMarker stair;
                stair.kind = "stair";
                stair.x = gate%w; stair.y = gate/w;
                stair.regionId = owner[gate];
                stair.id = static_cast<int>(plan.markers.size());
                plan.markers.push_back(stair);
            }
        }
    }

    void paint(MapPlan& plan) {
        auto& tiles = plan.biomes;
        tiles.resize(n);
        const int octaves = integer("cellularOctaves");
        const double bend = p("corridorBendiness")*8, variation = p("corridorWidthVariation")*8;
        // Fixed-width paths overlap as cells shrink. Keep a central strip on main routes.
        const double density = std::clamp((p("cellularFrequency")-.026)/(.081-.026),0.,1.);
        const double sideThreshold = density*std::min(2., .5*p("mainCorridorWidth")-1.);
        const double coreThreshold = 1.+sideThreshold;
        for (int i = 0; i < n; ++i) {
            if (water[i]) { tiles[i] = static_cast<std::uint8_t>(11+water[i]); continue; }
            if (rim[i]) {
                tiles[i] = CanyonBiomeId(rim[i]==3 ? CanyonBiome::Cliff : CanyonBiome::Hole);
                continue;
            }
            const int x = i%w, y = i/w;
            const int u = std::clamp(x+int(std::round(bend*noise(x,y,18,47))),0,w-1);
            const int v = std::clamp(y+int(std::round(bend*noise(x,y,18,48))),0,h-1);
            const double detail = 2*mapgen::Fbm2D(x/12.f,y/12.f,octaves,2,.5f,seed)-1;
            const bool side = path[i] < coreThreshold && path[v*w+u]+variation*detail < sideThreshold;
            tiles[i] = static_cast<std::uint8_t>(2*(cells[owner[i]].level-1)+side);
        }
        // Smooth only the route mask, never the cell identity or river bank.
        auto raw = tiles;
        for (int y=1; y<h-1; ++y) for (int x=1; x<w-1; ++x) {
            const int i=y*w+x;
            if (!dry(i) || path[i]>=coreThreshold) continue;
            int votes=0;
            for (int dy=-1; dy<=1; ++dy) for (int dx=-1; dx<=1; ++dx) {
                const int j=i+dy*w+dx;
                if (dry(j)) votes += raw[j]%2 ? 1 : -1;
            }
            if (votes) tiles[i]=static_cast<std::uint8_t>((raw[i]&~1)+(votes>0));
        }
        for (const auto& stair : plan.markers) {
            const int i = stair.y*w+stair.x;
            tiles[i] = tiles[i+1] = CanyonBiomeId(CanyonBiome::Stair);
        }
    }

    // Fit the whole deck between two four-pixel landing strips before joining banks.
    void crossings(MapPlan& plan) {
        constexpr int width = 4;
        const auto bridge = CanyonBiomeId(CanyonBiome::Bridge);
        const auto floorMax = CanyonBiomeId(CanyonBiome::FloorLv5Side);
        Sets land(n);
        for (int i = 0; i < n; ++i) if (dry(i)) neighbors(i,[&](int j) {
            if (dry(j) && i<j) land.join(i,j);
        });
        std::vector<std::tuple<double,int,int,int>> spans;
        for (int i = 0; i < n; ++i) if (dry(i)) for (int step : {1,w}) {
            int j = i+step;
            while (j<n && !rim[j] && water[j] && (step==w || j/w==i/w)) j+=step;
            if (j>=n || !dry(j) || (step==1 && j/w!=i/w) || j==i+step || land.root(i)==land.root(j)) continue;
            const int across = step==1 ? w : 1;
            const int position = step==1 ? i/w : i%w;
            if (position+width>(step==1 ? h : w)) continue;
            const int length = (j-i)/step - 1;
            int overhang = 0;
            bool fits = true;
            for (int k=0; k<width && fits; ++k) {
                const int a=i+k*across, b=j+k*across;
                if (plan.biomes[a]>floorMax || plan.biomes[b]>floorMax) { fits=false; break; }
                int wet=0;
                for (int t=a+step; t<b; t+=step) {
                    if (rim[t] || plan.biomes[t]==CanyonBiomeId(CanyonBiome::Stair)) { fits=false; break; }
                    if (water[t]) ++wet;
                }
                if (!wet) fits=false;
                overhang+=length-wet;
            }
            if (!fits) continue;
            const double cost = length + 2*overhang + 3*std::abs(cells[owner[i]].level-cells[owner[j]].level)
                - .35*std::min(path[i],path[j]) + (std::min({i%w,i/w,w-1-i%w,h-1-i/w})<6 ? 50 : 0);
            spans.emplace_back(cost,i,j,step);
        }
        std::sort(spans.begin(),spans.end());
        Grid reserved(n);
        for (auto [cost,a,b,step] : spans) {
            if (land.root(a)==land.root(b)) continue;
            const int across = step==1 ? w : 1;
            bool free = true;
            for (int i=a+step; i<b; i+=step) for (int k=0; k<width; ++k)
                if (reserved[i+k*across]) free=false;
            if (!free) continue;
            land.join(a,b);
            for (int i=a+step; i<b; i+=step) for (int k=0; k<width; ++k) {
                const int j=i+k*across;
                plan.biomes[j]=bridge;
                reserved[j]=1;
                neighbors(j,[&](int t) { reserved[t]=1; });
            }
        }
    }

    void detailBanks(MapPlan& plan, double weight, const Grid& blocked) const {
        auto& tiles = plan.biomes;
        const auto original = tiles;
        const int cliff = CanyonBiomeId(CanyonBiome::Cliff);
        const int river = CanyonBiomeId(CanyonBiome::RiverLv1);
        const int stair = CanyonBiomeId(CanyonBiome::Stair);
        const int ring[] = {-w,1-w,1,w+1,w,w-1,-1,-w-1};
        // Propose from the snapshot, but check connectivity against already accepted edits.
        for (int y=1; y<h-1; ++y) for (int x=1; x<w-1; ++x) {
            const int i=y*w+x;
            const bool land = original[i]<cliff;
            if (blocked[i] || original[i]>=stair) continue;
            int other=-1, direction=0;
            for (int d : {-w,w,-1,1}) {
                const int b=original[i+d];
                if (b<stair && (b<cliff)!=land) {
                    other=b;
                    direction=d;
                    break;
                }
            }
            if (other<0) continue;
            const int bank=land ? other : original[i];
            const bool wet=bank>=river;
            const double relief = 1.65*noise(x,y,4.5f,93)+.95*noise(x,y,2.1f,94);
            if ((land ? relief : -relief)*weight<.5) continue;
            if (!wet) {
                // Only move the end of a rim column, never cut a hole inside it.
                const bool north=y<h/2;
                const int depth=north ? y : h-1-y;
                if (direction!=(north==land ? -w : w) || (land ? depth>=rimLimit() : depth<2)) continue;
            } else {
                if (y<2 || y>=h-2 || x<2 || x>=w-2) continue;
                if (rowLevel[y]!=rowLevel[y-1] || rowLevel[y]!=rowLevel[y+1]) continue;
                if (land && (y==rimLimit() || y==h-1-rimLimit()) && rim[i+direction]) continue;
                // Leave the center of narrow channels and the outermost water intact.
                if (!land && (edge[i] || tiles[i-direction]!=bank || tiles[i-2*direction]!=bank)) continue;
                if (land && cells[owner[i]].level<bank-river+1) continue;
            }
            bool safe=true;
            int changes=0;
            bool previous=tiles[i+ring[7]]<cliff;
            for (int d : ring) {
                const int j=i+d, b=tiles[j];
                if ((b>=cliff && b!=bank) ||
                    (wet && b<cliff && b/2<bank-river)) {
                    safe=false;
                    break;
                }
                changes+=(b<cliff)!=previous;
                previous=b<cliff;
            }
            // One connected arc of each material, both touching the pixel by a side.
            if (!safe || changes!=2 || (tiles[i+direction]<cliff)==land ||
                (tiles[i-direction]<cliff)!=land) continue;
            tiles[i]=static_cast<std::uint8_t>(land ? bank : 2*(cells[owner[i]].level-1)+(other&1));
        }
    }

    void detailTerraces(MapPlan& plan, const std::vector<std::uint8_t>& original,
                        double weight, const Grid& blocked) const {
        const auto floorMax = CanyonBiomeId(CanyonBiome::FloorLv5Side);
        const auto protectedAt = [&](int i) {
            return water[i] || original[i] >= CanyonBiomeId(CanyonBiome::Stair);
        };
        for (int i = w; i < n; ++i) {
            const int high = original[i - w], low = original[i];
            if (low > floorMax || high > floorMax || high / 2 <= low / 2) continue;
            const int x = i % w, y = i / w;
            const double relief = 2.6 * noise(x, y, 5.5f, 91) + 1.4 * noise(x, y, 2.3f, 92);
            const int shift = int(std::round(weight * relief));
            const int step = shift > 0 ? w : -w;
            const int from = shift > 0 ? i : i - w;
            const int source = shift > 0 ? high : low;
            // Only consume the nearer half of a terrace, even if both edges move inward.
            for (int k = 0; k < std::abs(shift); ++k) {
                const int j = from + k * step, far = from + (2 * k + 2) * step;
                if (far < 0 || far >= n || original[far] / 2 != original[from] / 2 ||
                    original[far - step] / 2 != original[from] / 2)
                    break;
                bool locked = false;
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx)
                        if (x + dx >= 0 && x + dx < w && protectedAt(j + dy * w + dx)) locked = true;
                if (locked || blocked[j]) break;
                // Only move the height break, not the painted trail or SIDE mask.
                plan.biomes[j] = static_cast<std::uint8_t>((source & ~1) + (original[j] & 1));
            }
        }
    }

    void detailCliffs(MapPlan& plan) const {
        const double weight = p("cliffDetailWeight");
        if (weight == 0) return;
        const auto original = plan.biomes;
        Grid blocked(n);
        const auto extremum = [](const auto& tiles, int i, int step) {
            const int a = tiles[i-step], b = tiles[i], c = tiles[i+step];
            const int cliff = CanyonBiomeId(CanyonBiome::Cliff);
            const int stair = CanyonBiomeId(CanyonBiome::Stair);
            if (a>=stair || b>=stair || c>=stair) return 0;
            if (a>=cliff || b>=cliff || c>=cliff) {
                if ((a<cliff)!=(c<cliff) || (a<cliff)==(b<cliff)) return 0;
                return b<cliff ? 2 : -2;
            }
            // SIDE changes the surface, not the height of the silhouette.
            if (b/2 < std::min(a/2,c/2)) return -1;
            return b/2 > std::max(a/2,c/2) ? 1 : 0;
        };
        bool retry;
        do {
            plan.biomes = original;
            detailTerraces(plan,original,weight,blocked);
            detailBanks(plan,weight,blocked);
            retry = false;
            // Reapply the bank connectivity checks rather than undoing a pixel in isolation.
            for (int i=0; i<n; ++i) {
                for (int step : {1,w}) {
                    if (step==1 ? (i%w==0 || i%w==w-1) : (i<w || i>=n-w)) continue;
                    const int spike = extremum(plan.biomes,i,step);
                    if (!spike || spike==extremum(original,i,step)) continue;
                    if (plan.biomes[i]!=original[i]) {
                        blocked[i]=1;
                    } else {
                        for (int j : {i-step,i+step})
                            if (plan.biomes[j]!=original[j]) blocked[j]=1;
                    }
                    retry = true;
                }
            }
        } while (retry);
    }
};
} // namespace

CanyonMapImageGenerator::CanyonMapImageGenerator(MapGenParams params) : MapImageGenerator(std::move(params)) {}

MapGenColor CanyonMapImageGenerator::BiomeToColor(std::uint8_t biome) const {
    static constexpr MapGenColor colors[] = {
        {188,121,68},{100,61,63}, {212,147,78},{133,77,65}, {232,174,94},{164,98,73},
        {246,203,125},{191,125,84}, {255,232,171},{214,154,102},
        {89,53,48},{43,35,42}, {32,100,151},{32,151,177},{78,200,202},{255,249,213},
        {218,176,74}
    };
    return biome < std::size(colors) ? colors[biome] : MapGenColor{};
}

bool CanyonMapImageGenerator::Generate(MapPlan& plan, std::string& error) {
    error.clear();
    const int w = params_.width, h = params_.depth;
    if (w<128 || h<128 || w>1024 || h>1024) {
        error = "Canyon map dimensions must be between 128 and 1024 pixels.";
        return false;
    }
    Options options;
    for (auto r : ranges) {
        std::mt19937 rng(Series(params_.seed,r.key));
        double value = GetParam(r.key, r.integer ?
            std::uniform_int_distribution<int>(int(r.low),int(r.high))(rng) :
            std::uniform_real_distribution<double>(r.low,r.high)(rng));
        if (!std::isfinite(value)) { error = std::string(r.key)+" must be finite"; return false; }
        if ((std::string(r.key)=="northBoundary" || std::string(r.key)=="southBoundary") &&
            (value<r.minimum || value>r.maximum || value!=std::round(value))) {
            error = std::string(r.key)+" is not a supported canyon boundary mode";
            return false;
        }
        options[r.key] = std::clamp(r.integer ? std::round(value) : value,r.minimum,r.maximum);
    }
    for (auto [low,high] : {std::pair{"minLevel","maxLevel"}, {"corridorWidth","mainCorridorWidth"},
                            {"roomCountMin","roomCountMax"}}) {
        if (options[low]<=options[high]) continue;
        if (!params_.extra.count(high)) options[high]=options[low];
        else if (!params_.extra.count(low)) options[low]=options[high];
        else { error = std::string(low)+" exceeds "+high; return false; }
    }
    const bool wet = options.at("riverChance")==1 ||
        mapgen::HashNoise2D(0,0,Series(params_.seed,"river")) < options.at("riverChance");
    for (int trial=0; trial<options.at("generationRetries"); ++trial) {
        Canyon map(w,h,params_.seed+trial*0x9e3779b9u,options);
        map.partition();
        const int groups = map.terraces();
        if (wet && !map.rivers()) continue;
        map.boundary(true);
        map.boundary(false);
        map.waterLevels();
        plan.Reset(w,h,params_.seed,"canyon");
        plan.resolvedParams=options;
        plan.resolvedParams["w"]=w;
        plan.resolvedParams["d"]=h;
        plan.environment="canyon";
        plan.archetype=map.valley ? "central_valley" : "stepped_plateaus";
        plan.terrainModel="canyon_cell_edges_v2";
        map.trails(plan);
        map.paint(plan);
        if (wet) map.crossings(plan);
        map.detailCliffs(plan);
        plan.selectionReason="cells="+std::to_string(plan.regions.size())+", groups="+std::to_string(groups)+
            ", attempt="+std::to_string(trial);
        return true;
    }
    error="No north-south shared cell edge route; increase cellularFrequency or disable rivers.";
    return false;
}
