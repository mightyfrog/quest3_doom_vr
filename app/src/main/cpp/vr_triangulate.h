#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <utility>
#include <vector>

namespace vr {

struct Point2D {
    float x;
    float y; // Doom Y coordinate (not yet negated to GL Z)
};

struct Tri2D {
    Point2D a, b, c;
};

namespace detail {

inline float Cross2D(const Point2D& o, const Point2D& a, const Point2D& b) {
    return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x);
}

inline float SignedArea(const std::vector<Point2D>& poly) {
    double area = 0.0;
    size_t n = poly.size();
    for (size_t i = 0; i < n; ++i) {
        const auto& p0 = poly[i];
        const auto& p1 = poly[(i + 1) % n];
        area += (double)p0.x * (double)p1.y - (double)p1.x * (double)p0.y;
    }
    return static_cast<float>(area * 0.5);
}

inline bool PointInTriangle(const Point2D& p, const Point2D& a, const Point2D& b, const Point2D& c) {
    float c1 = Cross2D(a, b, p);
    float c2 = Cross2D(b, c, p);
    float c3 = Cross2D(c, a, p);
    return (c1 >= -1e-4f && c2 >= -1e-4f && c3 >= -1e-4f);
}

inline bool PointInPolygon(const Point2D& pt, const std::vector<Point2D>& poly) {
    bool inside = false;
    size_t n = poly.size();
    for (size_t i = 0, j = n - 1; i < n; j = i++) {
        float xi = poly[i].x, yi = poly[i].y;
        float xj = poly[j].x, yj = poly[j].y;
        bool intersect = ((yi > pt.y) != (yj > pt.y)) &&
                         (pt.x < (xj - xi) * (pt.y - yi) / ((yj - yi) + 1e-12f) + xi);
        if (intersect) inside = !inside;
    }
    return inside;
}

inline std::vector<Point2D> MergeHoleIntoOuter(std::vector<Point2D> outer, const std::vector<Point2D>& hole) {
    if (outer.size() < 3 || hole.size() < 3) return outer;

    // Find rightmost vertex in hole (maximum X)
    size_t holeIdx = 0;
    for (size_t i = 1; i < hole.size(); ++i) {
        if (hole[i].x > hole[holeIdx].x ||
            (hole[i].x == hole[holeIdx].x && hole[i].y > hole[holeIdx].y)) {
            holeIdx = i;
        }
    }
    Point2D M = hole[holeIdx];

    // Ray cast +X from M against outer edges to find closest visible vertex
    float bestX = std::numeric_limits<float>::infinity();
    int hitEdge = -1;
    size_t n = outer.size();
    for (size_t i = 0; i < n; ++i) {
        const auto& p0 = outer[i];
        const auto& p1 = outer[(i + 1) % n];
        if ((p0.y <= M.y && p1.y > M.y) || (p1.y <= M.y && p0.y > M.y)) {
            float t = (M.y - p0.y) / (p1.y - p0.y);
            float ix = p0.x + t * (p1.x - p0.x);
            if (ix >= M.x - 1e-3f && ix < bestX) {
                bestX = ix;
                hitEdge = static_cast<int>(i);
            }
        }
    }

    size_t bridgeIdx = 0;
    if (hitEdge >= 0) {
        size_t i0 = static_cast<size_t>(hitEdge);
        size_t i1 = (i0 + 1) % n;
        bridgeIdx = (outer[i0].x > outer[i1].x) ? i0 : i1;
        Point2D I{bestX, M.y};
        Point2D P = outer[bridgeIdx];

        // Check if any reflex vertex of outer lies inside triangle (M, I, P)
        float bestAngle = std::numeric_limits<float>::infinity();
        float bestDist2 = std::numeric_limits<float>::infinity();
        for (size_t i = 0; i < n; ++i) {
            if (i == bridgeIdx) continue;
            const auto& v = outer[i];
            if (v.x < M.x - 1e-3f) continue;
            Point2D a = M, b = I, c = P;
            if (Cross2D(a, b, c) < 0.0f) std::swap(b, c);
            if (PointInTriangle(v, a, b, c)) {
                float dx = v.x - M.x;
                float dy = v.y - M.y;
                float ang = std::fabs(std::atan2(dy, dx));
                float d2 = dx * dx + dy * dy;
                if (ang < bestAngle - 1e-4f || (std::fabs(ang - bestAngle) <= 1e-4f && d2 < bestDist2)) {
                    bestAngle = ang;
                    bestDist2 = d2;
                    bridgeIdx = i;
                }
            }
        }
    } else {
        // Fallback: nearest outer vertex
        float bestD2 = std::numeric_limits<float>::infinity();
        for (size_t i = 0; i < n; ++i) {
            float dx = outer[i].x - M.x;
            float dy = outer[i].y - M.y;
            float d2 = dx * dx + dy * dy;
            if (d2 < bestD2) {
                bestD2 = d2;
                bridgeIdx = i;
            }
        }
    }

    // Splice hole into outer at bridgeIdx
    std::vector<Point2D> merged;
    merged.reserve(outer.size() + hole.size() + 2);
    for (size_t i = 0; i <= bridgeIdx; ++i) {
        merged.push_back(outer[i]);
    }
    for (size_t i = 0; i < hole.size(); ++i) {
        merged.push_back(hole[(holeIdx + i) % hole.size()]);
    }
    merged.push_back(hole[holeIdx]);
    for (size_t i = bridgeIdx; i < outer.size(); ++i) {
        merged.push_back(outer[i]);
    }
    return merged;
}

inline void EarClipSimpleCCW(std::vector<Point2D> poly, std::vector<Tri2D>& out) {
    // Clean consecutive duplicate vertices
    auto clean = [&]() {
        std::vector<Point2D> tmp;
        tmp.reserve(poly.size());
        for (size_t i = 0; i < poly.size(); ++i) {
            const auto& prev = poly[(i + poly.size() - 1) % poly.size()];
            const auto& curr = poly[i];
            if (std::fabs(curr.x - prev.x) > 1e-3f || std::fabs(curr.y - prev.y) > 1e-3f) {
                tmp.push_back(curr);
            }
        }
        poly.swap(tmp);
    };
    clean();
    if (poly.size() < 3) return;
    if (SignedArea(poly) < 0.0f) {
        std::reverse(poly.begin(), poly.end());
    }

    int maxIters = static_cast<int>(poly.size() * poly.size()) + 16;
    while (poly.size() > 3 && maxIters-- > 0) {
        size_t n = poly.size();
        bool earFound = false;

        for (size_t i = 0; i < n; ++i) {
            const auto& a = poly[(i + n - 1) % n];
            const auto& b = poly[i];
            const auto& c = poly[(i + 1) % n];

            float cr = Cross2D(a, b, c);
            if (cr <= 1e-4f) continue; // reflex or collinear

            bool containsOther = false;
            for (size_t j = 0; j < n; ++j) {
                if (j == i || j == (i + n - 1) % n || j == (i + 1) % n) continue;
                const auto& p = poly[j];
                // Skip vertices that coincide with triangle corners (from hole bridges)
                if ((std::fabs(p.x - a.x) < 1e-3f && std::fabs(p.y - a.y) < 1e-3f) ||
                    (std::fabs(p.x - b.x) < 1e-3f && std::fabs(p.y - b.y) < 1e-3f) ||
                    (std::fabs(p.x - c.x) < 1e-3f && std::fabs(p.y - c.y) < 1e-3f)) {
                    continue;
                }
                if (PointInTriangle(p, a, b, c)) {
                    containsOther = true;
                    break;
                }
            }
            if (!containsOther) {
                out.push_back({a, b, c});
                poly.erase(poly.begin() + static_cast<ptrdiff_t>(i));
                earFound = true;
                break;
            }
        }

        if (!earFound) {
            // Relaxed pass: clip sharpest convex vertex to avoid stalling on degenerate Doom geometry
            size_t bestIdx = 0;
            float bestCross = -1.0f;
            for (size_t i = 0; i < n; ++i) {
                const auto& a = poly[(i + n - 1) % n];
                const auto& b = poly[i];
                const auto& c = poly[(i + 1) % n];
                float cr = Cross2D(a, b, c);
                if (cr > bestCross) {
                    bestCross = cr;
                    bestIdx = i;
                }
            }
            if (bestCross > 0.0f) {
                out.push_back({
                    poly[(bestIdx + n - 1) % n],
                    poly[bestIdx],
                    poly[(bestIdx + 1) % n]
                });
            }
            poly.erase(poly.begin() + static_cast<ptrdiff_t>(bestIdx));
        }
    }

    if (poly.size() == 3) {
        if (std::fabs(Cross2D(poly[0], poly[1], poly[2])) > 1e-3f) {
            out.push_back({poly[0], poly[1], poly[2]});
        }
    }
}

} // namespace detail

struct DirectedEdge {
    int32_t x0, y0;
    int32_t x1, y1;
};

// Triangulate a Doom sector given its directed boundary edges.
// In Doom, frontsector is on the right side of a linedef (v1->v2), so tracing
// with interior on the LEFT requires reversing frontsector edges (v2->v1) and
// keeping backsector edges (v1->v2).
inline std::vector<Tri2D> TriangulateSectorEdges(const std::vector<DirectedEdge>& edges) {
    std::vector<Tri2D> result;
    if (edges.size() < 3) return result;

    using Key = std::pair<int32_t, int32_t>;
    std::map<Key, std::vector<size_t>> outgoing;
    for (size_t i = 0; i < edges.size(); ++i) {
        if (edges[i].x0 == edges[i].x1 && edges[i].y0 == edges[i].y1) continue;
        outgoing[{edges[i].x0, edges[i].y0}].push_back(i);
    }

    std::vector<bool> used(edges.size(), false);
    std::vector<std::vector<Point2D>> loops;

    for (size_t start = 0; start < edges.size(); ++start) {
        if (used[start]) continue;
        if (edges[start].x0 == edges[start].x1 && edges[start].y0 == edges[start].y1) {
            used[start] = true;
            continue;
        }

        std::vector<Point2D> loop;
        size_t curr = start;
        int guard = 0;
        Key startKey{edges[start].x0, edges[start].y0};

        while (guard++ < static_cast<int>(edges.size()) + 2) {
            used[curr] = true;
            loop.push_back({static_cast<float>(edges[curr].x0), static_cast<float>(edges[curr].y0)});
            Key nextKey{edges[curr].x1, edges[curr].y1};
            if (nextKey == startKey) break;

            auto it = outgoing.find(nextKey);
            if (it == outgoing.end()) break;

            // Pick best unused outgoing edge (sharpest left turn to properly split figure-8 loops)
            double inAngle = std::atan2(
                static_cast<double>(edges[curr].y1 - edges[curr].y0),
                static_cast<double>(edges[curr].x1 - edges[curr].x0));
            int bestEdge = -1;
            double bestTurn = 1e9;
            for (size_t cand : it->second) {
                if (used[cand]) continue;
                double outAngle = std::atan2(
                    static_cast<double>(edges[cand].y1 - edges[cand].y0),
                    static_cast<double>(edges[cand].x1 - edges[cand].x0));
                double turn = outAngle - inAngle;
                while (turn <= -kPi) turn += 2.0 * kPi;
                while (turn > kPi) turn -= 2.0 * kPi;
                // Prefer sharpest right/smallest angle so nested rooms separate cleanly
                if (turn < bestTurn) {
                    bestTurn = turn;
                    bestEdge = static_cast<int>(cand);
                }
            }
            if (bestEdge < 0) break;
            curr = static_cast<size_t>(bestEdge);
        }

        if (loop.size() >= 3 && std::fabs(detail::SignedArea(loop)) > 1.0f) {
            loops.push_back(std::move(loop));
        }
    }

    // Separate into CCW outer loops (area > 0) and CW holes (area < 0)
    struct OuterGroup {
        std::vector<Point2D> outer;
        std::vector<std::vector<Point2D>> holes;
        float area;
    };
    std::vector<OuterGroup> outers;
    std::vector<std::vector<Point2D>> holes;

    for (auto& lp : loops) {
        float a = detail::SignedArea(lp);
        if (a > 0.0f) {
            outers.push_back({std::move(lp), {}, a});
        } else {
            holes.push_back(std::move(lp));
        }
    }

    // Assign each hole to the smallest enclosing outer polygon
    for (auto& hole : holes) {
        int bestOuter = -1;
        float bestArea = std::numeric_limits<float>::infinity();
        for (size_t i = 0; i < outers.size(); ++i) {
            if (outers[i].area < bestArea && detail::PointInPolygon(hole[0], outers[i].outer)) {
                bestArea = outers[i].area;
                bestOuter = static_cast<int>(i);
            }
        }
        if (bestOuter >= 0) {
            outers[bestOuter].holes.push_back(std::move(hole));
        }
    }

    // Merge holes (ordered rightmost-first) and ear-clip each outer group
    for (auto& grp : outers) {
        std::sort(grp.holes.begin(), grp.holes.end(),
                  [](const std::vector<Point2D>& a, const std::vector<Point2D>& b) {
                      float maxA = -1e30f, maxB = -1e30f;
                      for (const auto& p : a) maxA = std::max(maxA, p.x);
                      for (const auto& p : b) maxB = std::max(maxB, p.x);
                      return maxA > maxB;
                  });

        std::vector<Point2D> combined = std::move(grp.outer);
        for (const auto& h : grp.holes) {
            combined = detail::MergeHoleIntoOuter(std::move(combined), h);
        }
        detail::EarClipSimpleCCW(std::move(combined), result);
    }

    return result;
}

} // namespace vr
