#pragma once

#include "../sdk/config.h"
#include "../sdk/offsets.h"
#include "../sdk/structs.h"
#include "../memory/memory.h"
#include "map_visibility_runtime.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cctype>
#include <chrono>
#include <cmath>
#include <concepts>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <mutex>
#include <numeric>
#include <ranges>
#include <shared_mutex>
#include <span>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include <windows.h>

namespace MapVisibility {
    struct TraceResult {
        bool hit{ false };
        float fraction{ 1.0f };
        float distance{ 0.0f };
        Vector3 end_pos{};
        Vector3 normal{};
        runtime::SurfaceInfo surface{};
        std::uint32_t triangle_index{ 0xFFFFFFFF };
    };

    struct HitEntry {
        float distance;
        float fraction;
        Vector3 position;
        Vector3 normal;
        runtime::SurfaceInfo surface;
        std::uint32_t triangle_index;
        bool is_enter;
    };

    struct PenetrationSegment {
        float enter_fraction;
        float exit_fraction;
        float enter_distance;
        float exit_distance;
        Vector3 enter_pos;
        Vector3 exit_pos;
        runtime::SurfaceInfo enter_surface;
        runtime::SurfaceInfo exit_surface;
        float thickness;
        float min_pen_mod;
    };

    struct DebugInfo {
        bool enabled{ false };
        bool load_attempted{ false };
        bool loaded{ false };
        bool loaded_from_tri{ false };
        bool loaded_from_runtime{ false };
        bool runtime_attempted{ false };
        std::size_t indexed_map_count{ 0 };
        std::string active_map{};
        std::size_t triangle_count{ 0 };
        std::size_t bvh_node_count{ 0 };
        std::string status_message{};
    };

    struct DebugTriangle {
        Vector3 v0{};
        Vector3 v1{};
        Vector3 v2{};
    };

    enum class VisibilityTier : std::uint8_t {
        None = 0,
        Frame = 1,
        EntityTemporal = 2,
        Spatial = 3,
        Global = 4,
        Trace = 5,
        Fallback = 6
    };

    struct VisibilityQueryOptions {
        std::uint64_t entity_id{ 0 };
        std::uint8_t hitbox_mode{ 0xFFu };
        std::uint64_t frame_id{ 0 };
        std::uint32_t process_id{ 0 };
        float threat{ 0.0f }; // [0..1]
        bool high_importance{ false };
        bool allow_probabilistic{ true };
    };

    struct VisibilityQueryStats {
        bool cache_hit{ false };
        bool used_probabilistic{ false };
        std::uint32_t trace_calls{ 0 };
        float confidence{ 1.0f };
        VisibilityTier tier{ VisibilityTier::None };
    };

    struct VisibilityRayRequest {
        Vector3 from{};
        Vector3 to{};
        VisibilityQueryOptions options{};
    };

    template <typename T>
    concept VisibilityRayRange = std::ranges::input_range<T>
        && requires(const std::ranges::range_value_t<T>& r) {
            { r.from } -> std::convertible_to<Vector3>;
            { r.to } -> std::convertible_to<Vector3>;
            { r.options } -> std::convertible_to<VisibilityQueryOptions>;
        };

    namespace detail {
        constexpr int k_leaf_tri_threshold = 16;
        constexpr int k_max_bvh_depth = 40;

        struct Aabb {
            Vector3 min{
                std::numeric_limits<float>::infinity(),
                std::numeric_limits<float>::infinity(),
                std::numeric_limits<float>::infinity()
            };
            Vector3 max{
                -std::numeric_limits<float>::infinity(),
                -std::numeric_limits<float>::infinity(),
                -std::numeric_limits<float>::infinity()
            };

            void Expand(const Vector3& p) {
                min.x = (std::min)(min.x, p.x);
                min.y = (std::min)(min.y, p.y);
                min.z = (std::min)(min.z, p.z);
                max.x = (std::max)(max.x, p.x);
                max.y = (std::max)(max.y, p.y);
                max.z = (std::max)(max.z, p.z);
            }

            void Expand(const Aabb& b) {
                Expand(b.min);
                Expand(b.max);
            }

            Vector3 Center() const {
                return {
                    (min.x + max.x) * 0.5f,
                    (min.y + max.y) * 0.5f,
                    (min.z + max.z) * 0.5f
                };
            }

            bool Valid() const {
                return min.x <= max.x && min.y <= max.y && min.z <= max.z;
            }
        };

        struct Tri {
            Vector3 v0{};
            Vector3 v1{};
            Vector3 v2{};
            runtime::SurfaceInfo surface{};
            Aabb bounds{};
            Vector3 centroid{};
        };

        struct BvhNode {
            Aabb bounds{};
            int left{-1};
            int right{-1};
            std::uint32_t tri_start{0};
            std::uint32_t tri_count{0};
            bool IsLeaf() const { return left < 0 && right < 0; }
        };

        struct TriMap {
            bool loaded{false};
            Aabb world_bounds{};
            std::vector<Tri> triangles{};
            std::vector<std::uint32_t> tri_indices{};
            std::vector<BvhNode> nodes{};

            static bool Finite(const Vector3& p) {
                return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
            }

            static Vector3 Sub(const Vector3& a, const Vector3& b) {
                return { a.x - b.x, a.y - b.y, a.z - b.z };
            }

            static Vector3 Cross(const Vector3& a, const Vector3& b) {
                return {
                    a.y * b.z - a.z * b.y,
                    a.z * b.x - a.x * b.z,
                    a.x * b.y - a.y * b.x
                };
            }

            static float Dot(const Vector3& a, const Vector3& b) {
                return a.x * b.x + a.y * b.y + a.z * b.z;
            }

            static bool RayIntersectsAabb(const Aabb& b, const Vector3& origin, const Vector3& inv_dir, const std::array<int, 3>& sign, float max_dist) {
                const float bounds_x[2] = { b.min.x, b.max.x };
                const float bounds_y[2] = { b.min.y, b.max.y };
                const float bounds_z[2] = { b.min.z, b.max.z };

                float tmin = (bounds_x[sign[0]] - origin.x) * inv_dir.x;
                float tmax = (bounds_x[1 - sign[0]] - origin.x) * inv_dir.x;
                const float tymin = (bounds_y[sign[1]] - origin.y) * inv_dir.y;
                const float tymax = (bounds_y[1 - sign[1]] - origin.y) * inv_dir.y;

                if ((tmin > tymax) || (tymin > tmax)) {
                    return false;
                }
                if (tymin > tmin) tmin = tymin;
                if (tymax < tmax) tmax = tymax;

                const float tzmin = (bounds_z[sign[2]] - origin.z) * inv_dir.z;
                const float tzmax = (bounds_z[1 - sign[2]] - origin.z) * inv_dir.z;
                if ((tmin > tzmax) || (tzmin > tmax)) {
                    return false;
                }
                if (tzmin > tmin) tmin = tzmin;
                if (tzmax < tmax) tmax = tzmax;

                return tmax >= 0.0f && tmin <= max_dist;
            }

            static bool SphereIntersectsAabb(const Aabb& b, const Vector3& center, float radius_sq) {
                float d = 0.0f;
                auto axis_dist_sq = [&](float c, float min_v, float max_v) {
                    if (c < min_v) {
                        const float t = min_v - c;
                        return t * t;
                    }
                    if (c > max_v) {
                        const float t = c - max_v;
                        return t * t;
                    }
                    return 0.0f;
                };
                d += axis_dist_sq(center.x, b.min.x, b.max.x);
                d += axis_dist_sq(center.y, b.min.y, b.max.y);
                d += axis_dist_sq(center.z, b.min.z, b.max.z);
                return d <= radius_sq;
            }

            static bool RayIntersectsTriangle(const Vector3& ray_origin, const Vector3& ray_dir, const Tri& tri, float& out_t) {
                constexpr float epsilon = 1e-7f;
                const Vector3 e1 = Sub(tri.v1, tri.v0);
                const Vector3 e2 = Sub(tri.v2, tri.v0);
                const Vector3 p = Cross(ray_dir, e2);
                const float det = Dot(e1, p);
                if (det > -epsilon && det < epsilon) {
                    return false;
                }
                const float inv_det = 1.0f / det;
                const Vector3 tvec = Sub(ray_origin, tri.v0);
                const float u = Dot(tvec, p) * inv_det;
                if (u < 0.0f || u > 1.0f) {
                    return false;
                }
                const Vector3 q = Cross(tvec, e1);
                const float v = Dot(ray_dir, q) * inv_det;
                if (v < 0.0f || (u + v) > 1.0f) {
                    return false;
                }
                out_t = Dot(e2, q) * inv_det;
                return out_t > epsilon;
            }

            int BuildNode(std::uint32_t start, std::uint32_t count, int depth) {
                BvhNode node{};
                for (std::uint32_t i = 0; i < count; ++i) {
                    node.bounds.Expand(triangles[tri_indices[start + i]].bounds);
                }

                const int node_index = static_cast<int>(nodes.size());
                nodes.push_back(node);

                if (count <= k_leaf_tri_threshold || depth >= k_max_bvh_depth) {
                    nodes[node_index].tri_start = start;
                    nodes[node_index].tri_count = count;
                    return node_index;
                }

                Aabb centroid_bounds{};
                for (std::uint32_t i = 0; i < count; ++i) {
                    centroid_bounds.Expand(triangles[tri_indices[start + i]].centroid);
                }
                const Vector3 ext{
                    centroid_bounds.max.x - centroid_bounds.min.x,
                    centroid_bounds.max.y - centroid_bounds.min.y,
                    centroid_bounds.max.z - centroid_bounds.min.z
                };
                int axis = 0;
                if (ext.y > ext.x && ext.y >= ext.z) axis = 1;
                else if (ext.z > ext.x && ext.z > ext.y) axis = 2;

                const std::uint32_t mid = start + count / 2;
                auto axis_center = [&](std::uint32_t tri_idx) -> float {
                    const Vector3 c = triangles[tri_idx].centroid;
                    if (axis == 0) return c.x;
                    if (axis == 1) return c.y;
                    return c.z;
                };

                std::nth_element(
                    tri_indices.begin() + start,
                    tri_indices.begin() + mid,
                    tri_indices.begin() + start + count,
                    [&](std::uint32_t a, std::uint32_t b) {
                        return axis_center(a) < axis_center(b);
                    }
                );

                const std::uint32_t left_count = mid - start;
                const std::uint32_t right_count = count - left_count;
                if (left_count == 0 || right_count == 0) {
                    nodes[node_index].tri_start = start;
                    nodes[node_index].tri_count = count;
                    return node_index;
                }

                nodes[node_index].left = BuildNode(start, left_count, depth + 1);
                nodes[node_index].right = BuildNode(mid, right_count, depth + 1);
                return node_index;
            }

            bool FinalizeAfterLoad() {
                try {
                    if (triangles.empty() || !world_bounds.Valid()) {
                        triangles.clear();
                        tri_indices.clear();
                        nodes.clear();
                        loaded = false;
                        return false;
                    }

                    tri_indices.resize(triangles.size());
                    std::iota(tri_indices.begin(), tri_indices.end(), static_cast<std::uint32_t>(0));
                    nodes.reserve(triangles.size() / 2 + 1);
                    (void)BuildNode(0, static_cast<std::uint32_t>(tri_indices.size()), 0);
                    loaded = !nodes.empty();
                    return loaded;
                } catch (...) {
                    triangles.clear();
                    tri_indices.clear();
                    nodes.clear();
                    loaded = false;
                    return false;
                }
            }

            bool LoadFromRuntimeTriangles(const std::vector<MapVisibility::runtime::RuntimeTriangle>& src) {
                loaded = false;
                triangles.clear();
                tri_indices.clear();
                nodes.clear();
                world_bounds = {};

                if (src.empty()) {
                    return false;
                }

                triangles.reserve(src.size());
                for (const auto& rt : src) {
                    Tri tri{};
                    tri.v0 = rt.v0;
                    tri.v1 = rt.v1;
                    tri.v2 = rt.v2;
                    tri.surface = rt.surface;
                    if (!Finite(tri.v0) || !Finite(tri.v1) || !Finite(tri.v2)) {
                        continue;
                    }

                    tri.bounds = {};
                    tri.bounds.Expand(tri.v0);
                    tri.bounds.Expand(tri.v1);
                    tri.bounds.Expand(tri.v2);
                    tri.centroid = {
                        (tri.v0.x + tri.v1.x + tri.v2.x) / 3.0f,
                        (tri.v0.y + tri.v1.y + tri.v2.y) / 3.0f,
                        (tri.v0.z + tri.v1.z + tri.v2.z) / 3.0f
                    };

                    triangles.push_back(tri);
                    world_bounds.Expand(tri.bounds);
                }

                return FinalizeAfterLoad();
            }

            bool LoadFromTriFile(const std::filesystem::path& file_path) {
                loaded = false;
                triangles.clear();
                tri_indices.clear();
                nodes.clear();
                world_bounds = {};

                std::error_code ec{};
                const std::uintmax_t bytes = std::filesystem::file_size(file_path, ec);
                constexpr std::uintmax_t k_stride = static_cast<std::uintmax_t>(sizeof(float) * 9);
                if (ec || bytes < k_stride || (bytes % k_stride) != 0) {
                    return false;
                }

                std::ifstream in(file_path, std::ios::binary);
                if (!in) {
                    return false;
                }

                try {
                    const std::size_t tri_count = static_cast<std::size_t>(bytes / k_stride);
                    triangles.reserve(tri_count);

                    runtime::SurfaceInfo default_surface{};
                    default_surface.penetration = 1.0f;

                    std::array<float, 9> tri_data{};
                    while (in.read(reinterpret_cast<char*>(tri_data.data()), sizeof(tri_data))) {
                        Tri tri{};
                        tri.v0 = { tri_data[0], tri_data[1], tri_data[2] };
                        tri.v1 = { tri_data[3], tri_data[4], tri_data[5] };
                        tri.v2 = { tri_data[6], tri_data[7], tri_data[8] };
                        tri.surface = default_surface;
                        if (!Finite(tri.v0) || !Finite(tri.v1) || !Finite(tri.v2)) {
                            continue;
                        }

                        tri.bounds = {};
                        tri.bounds.Expand(tri.v0);
                        tri.bounds.Expand(tri.v1);
                        tri.bounds.Expand(tri.v2);
                        tri.centroid = {
                            (tri.v0.x + tri.v1.x + tri.v2.x) / 3.0f,
                            (tri.v0.y + tri.v1.y + tri.v2.y) / 3.0f,
                            (tri.v0.z + tri.v1.z + tri.v2.z) / 3.0f
                        };

                        triangles.push_back(tri);
                        world_bounds.Expand(tri.bounds);
                    }

                    if (!in.eof()) {
                        triangles.clear();
                        tri_indices.clear();
                        nodes.clear();
                        world_bounds = {};
                        return false;
                    }

                    return FinalizeAfterLoad();
                } catch (...) {
                    triangles.clear();
                    tri_indices.clear();
                    nodes.clear();
                    world_bounds = {};
                    loaded = false;
                    return false;
                }
            }

            bool IsBlocked(const Vector3& from, const Vector3& to) const {
                if (!loaded || nodes.empty()) {
                    return false;
                }
                if (!Finite(from) || !Finite(to)) {
                    return false;
                }

                const Vector3 delta{ to.x - from.x, to.y - from.y, to.z - from.z };
                const float length_sq = Dot(delta, delta);
                if (length_sq <= 1e-6f) {
                    return false;
                }
                const float length = std::sqrt(length_sq);
                const Vector3 dir{ delta.x / length, delta.y / length, delta.z / length };

                const Vector3 inv_dir{
                    (std::fabs(dir.x) > 1e-9f) ? (1.0f / dir.x) : std::numeric_limits<float>::infinity(),
                    (std::fabs(dir.y) > 1e-9f) ? (1.0f / dir.y) : std::numeric_limits<float>::infinity(),
                    (std::fabs(dir.z) > 1e-9f) ? (1.0f / dir.z) : std::numeric_limits<float>::infinity()
                };
                const std::array<int, 3> sign{
                    inv_dir.x < 0.0f ? 1 : 0,
                    inv_dir.y < 0.0f ? 1 : 0,
                    inv_dir.z < 0.0f ? 1 : 0
                };

                float nearest_hit = length;
                std::array<int, 256> stack{};
                std::size_t stack_size = 0;
                stack[stack_size++] = 0;

                while (stack_size > 0) {
                    const int node_idx = stack[--stack_size];
                    if (node_idx < 0 || node_idx >= static_cast<int>(nodes.size())) {
                        continue;
                    }
                    const BvhNode& node = nodes[node_idx];
                    if (!RayIntersectsAabb(node.bounds, from, inv_dir, sign, nearest_hit)) {
                        continue;
                    }

                    if (node.IsLeaf()) {
                        for (std::uint32_t i = 0; i < node.tri_count; ++i) {
                            const std::uint32_t tri_idx = tri_indices[node.tri_start + i];
                            float t = nearest_hit;
                            if (RayIntersectsTriangle(from, dir, triangles[tri_idx], t) && t < nearest_hit) {
                                nearest_hit = t;
                            }
                        }
                        continue;
                    }

                    if (node.left >= 0 && stack_size < stack.size()) stack[stack_size++] = node.left;
                    if (node.right >= 0 && stack_size < stack.size()) stack[stack_size++] = node.right;
                }

                return nearest_hit < length;
            }

            TraceResult TraceRay(const Vector3& from, const Vector3& to) const {
                TraceResult res{};
                res.end_pos = to;

                if (!loaded || nodes.empty() || !Finite(from) || !Finite(to)) {
                    return res;
                }

                const Vector3 delta{ to.x - from.x, to.y - from.y, to.z - from.z };
                const float length_sq = Dot(delta, delta);
                if (length_sq <= 1e-6f) {
                    return res;
                }
                const float length = std::sqrt(length_sq);
                const Vector3 dir{ delta.x / length, delta.y / length, delta.z / length };

                const Vector3 inv_dir{
                    (std::fabs(dir.x) > 1e-9f) ? (1.0f / dir.x) : std::numeric_limits<float>::infinity(),
                    (std::fabs(dir.y) > 1e-9f) ? (1.0f / dir.y) : std::numeric_limits<float>::infinity(),
                    (std::fabs(dir.z) > 1e-9f) ? (1.0f / dir.z) : std::numeric_limits<float>::infinity()
                };
                const std::array<int, 3> sign{
                    inv_dir.x < 0.0f ? 1 : 0,
                    inv_dir.y < 0.0f ? 1 : 0,
                    inv_dir.z < 0.0f ? 1 : 0
                };

                float nearest_hit = length;
                int hit_idx = -1;

                std::array<int, 256> stack{};
                std::size_t stack_size = 0;
                stack[stack_size++] = 0;

                while (stack_size > 0) {
                    const int node_idx = stack[--stack_size];
                    if (node_idx < 0 || node_idx >= static_cast<int>(nodes.size())) {
                        continue;
                    }
                    const BvhNode& node = nodes[node_idx];
                    if (!RayIntersectsAabb(node.bounds, from, inv_dir, sign, nearest_hit)) {
                        continue;
                    }

                    if (node.IsLeaf()) {
                        for (std::uint32_t i = 0; i < node.tri_count; ++i) {
                            const std::uint32_t tri_idx = tri_indices[node.tri_start + i];
                            float t = nearest_hit;
                            if (RayIntersectsTriangle(from, dir, triangles[tri_idx], t) && t < nearest_hit) {
                                nearest_hit = t;
                                hit_idx = static_cast<int>(tri_idx);
                            }
                        }
                        continue;
                    }

                    if (node.left >= 0 && stack_size < stack.size()) stack[stack_size++] = node.left;
                    if (node.right >= 0 && stack_size < stack.size()) stack[stack_size++] = node.right;
                }

                if (hit_idx != -1) {
                    res.hit = true;
                    res.distance = nearest_hit;
                    res.fraction = nearest_hit / length;
                    res.end_pos = { from.x + dir.x * nearest_hit, from.y + dir.y * nearest_hit, from.z + dir.z * nearest_hit };
                    res.triangle_index = static_cast<std::uint32_t>(hit_idx);
                    res.surface = triangles[hit_idx].surface;

                    const auto& tri = triangles[hit_idx];
                    const Vector3 e1 = Sub(tri.v1, tri.v0);
                    const Vector3 e2 = Sub(tri.v2, tri.v0);
                    Vector3 n = Cross(e1, e2);
                    const float nl_sq = Dot(n, n);
                    if (nl_sq > 1e-9f) {
                        const float inv_nl = 1.0f / std::sqrt(nl_sq);
                        res.normal = { n.x * inv_nl, n.y * inv_nl, n.z * inv_nl };
                    }
                }

                return res;
            }

            std::vector<HitEntry> TraceRayAll(const Vector3& from, const Vector3& to) const {
                std::vector<HitEntry> hits;
                if (!loaded || nodes.empty() || !Finite(from) || !Finite(to)) {
                    return hits;
                }

                const Vector3 delta{ to.x - from.x, to.y - from.y, to.z - from.z };
                const float length_sq = Dot(delta, delta);
                if (length_sq <= 1e-6f) {
                    return hits;
                }
                const float length = std::sqrt(length_sq);
                const Vector3 dir{ delta.x / length, delta.y / length, delta.z / length };

                const Vector3 inv_dir{
                    (std::fabs(dir.x) > 1e-9f) ? (1.0f / dir.x) : std::numeric_limits<float>::infinity(),
                    (std::fabs(dir.y) > 1e-9f) ? (1.0f / dir.y) : std::numeric_limits<float>::infinity(),
                    (std::fabs(dir.z) > 1e-9f) ? (1.0f / dir.z) : std::numeric_limits<float>::infinity()
                };
                const std::array<int, 3> sign{
                    inv_dir.x < 0.0f ? 1 : 0,
                    inv_dir.y < 0.0f ? 1 : 0,
                    inv_dir.z < 0.0f ? 1 : 0
                };

                std::vector<int> stack{};
                stack.reserve(128);
                stack.push_back(0);

                while (!stack.empty()) {
                    const int node_idx = stack.back();
                    stack.pop_back();
                    if (node_idx < 0 || node_idx >= static_cast<int>(nodes.size())) {
                        continue;
                    }
                    const BvhNode& node = nodes[node_idx];
                    if (!RayIntersectsAabb(node.bounds, from, inv_dir, sign, length)) {
                        continue;
                    }

                    if (node.IsLeaf()) {
                        for (std::uint32_t i = 0; i < node.tri_count; ++i) {
                            const std::uint32_t tri_idx = tri_indices[node.tri_start + i];
                            float t = length;
                            if (RayIntersectsTriangle(from, dir, triangles[tri_idx], t) && t < length) {
                                const auto& tri = triangles[tri_idx];
                                const Vector3 e1 = Sub(tri.v1, tri.v0);
                                const Vector3 e2 = Sub(tri.v2, tri.v0);
                                Vector3 n = Cross(e1, e2);
                                const float nl_sq = Dot(n, n);
                                if (nl_sq > 1e-9f) {
                                    const float inv_nl = 1.0f / std::sqrt(nl_sq);
                                    n = { n.x * inv_nl, n.y * inv_nl, n.z * inv_nl };
                                }
                                const float ndot = Dot(n, dir);

                                HitEntry hit{};
                                hit.distance = t;
                                hit.fraction = t / length;
                                hit.position = { from.x + dir.x * t, from.y + dir.y * t, from.z + dir.z * t };
                                hit.normal = n;
                                hit.surface = tri.surface;
                                hit.triangle_index = tri_idx;
                                hit.is_enter = (ndot < 0.0f);
                                hits.push_back(hit);
                            }
                        }
                        continue;
                    }

                    if (node.left >= 0) stack.push_back(node.left);
                    if (node.right >= 0) stack.push_back(node.right);
                }

                std::sort(hits.begin(), hits.end(), [](const HitEntry& a, const HitEntry& b) {
                    return a.distance < b.distance;
                });

                return hits;
            }

            std::vector<PenetrationSegment> BuildSegments(const std::vector<HitEntry>& hits, float ray_length) const {
                std::vector<PenetrationSegment> segments;
                if (hits.empty()) return segments;

                auto sorted = hits;
                for (std::size_t i = 1; i < sorted.size(); ++i) {
                    auto& prev = sorted[i - 1];
                    auto& curr = sorted[i];
                    if (!curr.is_enter && prev.is_enter && (curr.fraction - prev.fraction) * ray_length <= (1.0f / 512.0f)) {
                        std::swap(prev, curr);
                    }
                }

                auto was_exit = true;
                auto seg_enter_idx = -1;

                for (std::size_t i = 0; i < sorted.size(); ++i) {
                    const auto& hit = sorted[i];
                    const bool is_exit = !hit.is_enter;

                    if (is_exit != was_exit) {
                        was_exit = is_exit;
                        if (!is_exit) {
                            if (seg_enter_idx >= 0 && i > 0) {
                                const auto& exit_hit = sorted[i - 1];
                                PenetrationSegment seg{};
                                seg.enter_fraction = sorted[seg_enter_idx].fraction;
                                seg.exit_fraction = exit_hit.fraction;
                                seg.enter_distance = sorted[seg_enter_idx].distance;
                                seg.exit_distance = exit_hit.distance;
                                seg.enter_pos = sorted[seg_enter_idx].position;
                                seg.exit_pos = exit_hit.position;
                                seg.enter_surface = sorted[seg_enter_idx].surface;
                                seg.exit_surface = exit_hit.surface;
                                seg.thickness = exit_hit.distance - sorted[seg_enter_idx].distance;
                                seg.min_pen_mod = sorted[seg_enter_idx].surface.penetration;

                                if (seg.thickness > 0.0f) {
                                    segments.push_back(seg);
                                }
                            }
                            seg_enter_idx = static_cast<int>(i);
                        }
                    }
                }

                if (seg_enter_idx >= 0) {
                    const auto& enter_hit = sorted[seg_enter_idx];
                    const auto& last_hit = sorted.back();
                    PenetrationSegment seg{};
                    seg.enter_fraction = enter_hit.fraction;
                    seg.exit_fraction = last_hit.fraction;
                    seg.enter_distance = enter_hit.distance;
                    seg.exit_distance = last_hit.distance;
                    seg.enter_pos = enter_hit.position;
                    seg.exit_pos = last_hit.position;
                    seg.enter_surface = enter_hit.surface;
                    seg.exit_surface = last_hit.surface;
                    seg.thickness = (std::max)(1.0f, last_hit.distance - enter_hit.distance);
                    seg.min_pen_mod = enter_hit.surface.penetration;
                    segments.push_back(seg);
                }

                if (segments.empty() && !sorted.empty()) {
                    for (std::size_t i = 0; i + 1 < sorted.size(); i += 2) {
                        PenetrationSegment seg{};
                        seg.enter_fraction = sorted[i].fraction;
                        seg.exit_fraction = sorted[i + 1].fraction;
                        seg.enter_distance = sorted[i].distance;
                        seg.exit_distance = sorted[i + 1].distance;
                        seg.enter_pos = sorted[i].position;
                        seg.exit_pos = sorted[i + 1].position;
                        seg.enter_surface = sorted[i].surface;
                        seg.exit_surface = sorted[i + 1].surface;
                        seg.thickness = (std::max)(1.0f, sorted[i + 1].distance - sorted[i].distance);
                        seg.min_pen_mod = sorted[i].surface.penetration;
                        segments.push_back(seg);
                    }
                }

                return segments;
            }

            std::size_t CollectDebugTriangles(const Vector3& center, float radius, std::size_t max_triangles, std::vector<MapVisibility::DebugTriangle>& out) const {
                out.clear();
                if (!loaded || nodes.empty() || !Finite(center) || !std::isfinite(radius) || radius <= 0.0f || max_triangles == 0) {
                    return 0;
                }

                const float radius_sq = radius * radius;
                const std::size_t scan_cap = (std::max)(max_triangles * 8u, max_triangles);

                struct Candidate {
                    std::uint32_t tri_idx{ 0 };
                    float dist_sq{ 0.0f };
                };
                const auto farther_first = [](const Candidate& a, const Candidate& b) {
                    return a.dist_sq < b.dist_sq;
                };

                std::vector<Candidate> candidates{};
                candidates.reserve((std::min)(scan_cap, triangles.size()));

                // Breadth-first traversal gives much better spatial coverage than depth-first
                // when we are rendering with a triangle budget.
                std::vector<int> queue{};
                queue.reserve(512);
                queue.push_back(0);
                std::size_t head = 0;

                while (head < queue.size()) {
                    const int node_idx = queue[head++];
                    if (node_idx < 0 || node_idx >= static_cast<int>(nodes.size())) {
                        continue;
                    }

                    const BvhNode& node = nodes[node_idx];
                    if (!SphereIntersectsAabb(node.bounds, center, radius_sq)) {
                        continue;
                    }

                    if (node.IsLeaf()) {
                        for (std::uint32_t i = 0; i < node.tri_count; ++i) {
                            const std::uint32_t tri_idx = tri_indices[node.tri_start + i];
                            const Tri& tri = triangles[tri_idx];
                            if (!SphereIntersectsAabb(tri.bounds, center, radius_sq)) {
                                continue;
                            }

                            const float dx = tri.centroid.x - center.x;
                            const float dy = tri.centroid.y - center.y;
                            const float dz = tri.centroid.z - center.z;
                            const float dist_sq = dx * dx + dy * dy + dz * dz;

                            if (candidates.size() < scan_cap) {
                                candidates.push_back(Candidate{ tri_idx, dist_sq });
                                std::push_heap(candidates.begin(), candidates.end(), farther_first);
                            } else if (dist_sq < candidates.front().dist_sq) {
                                std::pop_heap(candidates.begin(), candidates.end(), farther_first);
                                candidates.back() = Candidate{ tri_idx, dist_sq };
                                std::push_heap(candidates.begin(), candidates.end(), farther_first);
                            }
                        }
                        continue;
                    }

                    if (node.left >= 0) {
                        queue.push_back(node.left);
                    }
                    if (node.right >= 0) {
                        queue.push_back(node.right);
                    }
                }

                if (candidates.empty()) {
                    return 0;
                }

                std::sort_heap(candidates.begin(), candidates.end(), farther_first);

                const std::size_t take = (std::min)(max_triangles, candidates.size());
                out.reserve(take);
                for (std::size_t i = 0; i < take; ++i) {
                    const Tri& tri = triangles[candidates[i].tri_idx];
                    out.push_back(MapVisibility::DebugTriangle{ tri.v0, tri.v1, tri.v2 });
                }
                return take;
            }
        };

        struct TriFileEntry {
            std::filesystem::path file_path{};
            std::uintmax_t file_size{ 0 };
            std::size_t triangle_count_hint{ 0 };
        };

        struct CacheState {
            TriMap map{};
            bool load_attempted{ false };
            bool loaded_from_tri{ false };
            bool loaded_from_runtime{ false };
            bool runtime_attempted{ false };
            std::uintptr_t runtime_client_module{ 0 };
            std::string runtime_map_token{};
            std::string active_map_token{};
            std::string last_status{};
            ULONGLONG last_runtime_attempt_tick{ 0 };
            ULONGLONG next_runtime_retry_tick{ 0 };
            std::uint32_t runtime_failure_streak{ 0 };
            std::unordered_map<std::string, TriFileEntry> tri_file_index{};
            std::size_t indexed_map_count{ 0 };
            std::filesystem::path tri_root{};
            bool tri_index_built{ false };
            bool tri_files_warmed{ false };
            ULONGLONG last_map_poll_tick{ 0 };
            std::string cached_map_token{};
        };

        inline CacheState g_cache{};
        inline std::shared_mutex g_map_mutex{};

        static std::uint32_t MapHashToken(const std::string& token) {
            if (token.empty()) {
                return 0u;
            }
            std::uint32_t h = 2166136261u;
            for (const char c : token) {
                h ^= static_cast<std::uint8_t>(c);
                h *= 16777619u;
            }
            return h;
        }

        static std::int32_t QuantizeCoord(float v, float step) {
            if (!std::isfinite(v) || step <= 1e-6f) {
                return 0;
            }
            const float q = v / step;
            if (q > static_cast<float>((std::numeric_limits<std::int32_t>::max)())) {
                return (std::numeric_limits<std::int32_t>::max)();
            }
            if (q < static_cast<float>((std::numeric_limits<std::int32_t>::min)())) {
                return (std::numeric_limits<std::int32_t>::min)();
            }
            return static_cast<std::int32_t>(std::lrint(q));
        }

        struct VisibilityLodProfile {
            float quant_step{ 10.0f };
            float spatial_step{ 320.0f };
            std::uint32_t ttl_ms{ 140u };
            std::uint8_t packet_width{ 3u };
            std::uint8_t confidence_q{ 255u };
            std::uint8_t profile_id{ 1u };
        };

        static VisibilityLodProfile ChooseLodProfile(float distance_units, bool high_importance, float threat) {
            const float t = (std::clamp)(threat, 0.0f, 1.0f);
            VisibilityLodProfile lod{};
            if (distance_units > 6400.0f) {
                lod.quant_step = 22.0f;
                lod.spatial_step = 768.0f;
                lod.ttl_ms = 340u;
                lod.packet_width = 1u;
                lod.confidence_q = static_cast<std::uint8_t>((std::clamp)(190.0f + 35.0f * t, 140.0f, 255.0f));
                lod.profile_id = 4u;
            } else if (distance_units > 3800.0f) {
                lod.quant_step = 14.0f;
                lod.spatial_step = 512.0f;
                lod.ttl_ms = 230u;
                lod.packet_width = 2u;
                lod.confidence_q = static_cast<std::uint8_t>((std::clamp)(215.0f + 30.0f * t, 170.0f, 255.0f));
                lod.profile_id = 3u;
            } else if (distance_units > 1800.0f) {
                lod.quant_step = 9.0f;
                lod.spatial_step = 384.0f;
                lod.ttl_ms = 130u;
                lod.packet_width = 3u;
                lod.confidence_q = static_cast<std::uint8_t>((std::clamp)(228.0f + 22.0f * t, 180.0f, 255.0f));
                lod.profile_id = 2u;
            } else {
                lod.quant_step = 5.0f;
                lod.spatial_step = 256.0f;
                lod.ttl_ms = 72u;
                lod.packet_width = 4u;
                lod.confidence_q = 255u;
                lod.profile_id = 1u;
            }

            if (high_importance) {
                lod.quant_step *= 0.72f;
                lod.spatial_step *= 0.85f;
                lod.ttl_ms = (std::max)(16u, lod.ttl_ms / 2u);
                lod.packet_width = 4u;
                lod.confidence_q = 255u;
                lod.profile_id = 0u;
            }

            return lod;
        }

        static std::uint64_t HashCombine64(std::uint64_t seed, std::uint64_t v) {
            seed ^= v + 0x9e3779b97f4a7c15ull + (seed << 6) + (seed >> 2);
            return seed;
        }

        static std::uint32_t TickNow32() {
            return static_cast<std::uint32_t>(GetTickCount64());
        }

        static bool TickExpired(std::uint32_t now, std::uint32_t deadline) {
            return static_cast<std::int32_t>(now - deadline) > 0;
        }

        struct alignas(64) AtomicCacheSlot {
            std::atomic<std::uint64_t> key{ 0ull };
            std::atomic<std::uint64_t> packed{ 0ull };
            std::atomic<std::uint64_t> frame{ 0ull };
        };

        inline constexpr std::size_t k_global_los_slot_count = 1u << 17;   // 131072
        inline constexpr std::size_t k_entity_los_slot_count = 1u << 14;   // 16384
        inline constexpr std::size_t k_spatial_los_slot_count = 1u << 14;  // 16384
        inline constexpr std::size_t k_cache_probe_count = 8u;

        inline std::array<AtomicCacheSlot, k_global_los_slot_count> g_global_los_cache{};
        inline std::array<AtomicCacheSlot, k_entity_los_slot_count> g_entity_los_cache{};
        inline std::array<AtomicCacheSlot, k_spatial_los_slot_count> g_spatial_los_cache{};

        struct alignas(64) VisibilityAtomicCounters {
            std::atomic<std::uint64_t> queries{ 0 };
            std::atomic<std::uint64_t> trace_calls{ 0 };
            std::atomic<std::uint64_t> frame_hits{ 0 };
            std::atomic<std::uint64_t> entity_hits{ 0 };
            std::atomic<std::uint64_t> spatial_hits{ 0 };
            std::atomic<std::uint64_t> global_hits{ 0 };
            std::atomic<std::uint64_t> trace_hits{ 0 };
            std::atomic<std::uint64_t> fallback_hits{ 0 };
        };

        inline std::array<VisibilityAtomicCounters, 2> g_vis_counters_buffers{};
        inline std::atomic<std::uint32_t> g_vis_counters_read_idx{ 0u };
        inline std::atomic<std::uint32_t> g_vis_counters_write_idx{ 1u };

        static VisibilityAtomicCounters& CounterWriteBuffer() {
            return g_vis_counters_buffers[g_vis_counters_write_idx.load(std::memory_order_acquire) & 1u];
        }

        static void BumpCounter(std::atomic<std::uint64_t>& c) {
            c.fetch_add(1ull, std::memory_order_relaxed);
        }

        inline std::atomic<bool> g_visibility_worker_started{ false };
        inline std::atomic<bool> g_visibility_worker_run{ false };
        inline std::thread g_visibility_worker{};

        static std::uint64_t PackCacheValue(bool visible, std::uint32_t expiry_tick, const VisibilityLodProfile& lod, bool probabilistic) {
            std::uint64_t packed = 0ull;
            packed |= (visible ? 1ull : 0ull);                                  // bit 0
            packed |= (probabilistic ? 1ull : 0ull) << 1;                       // bit 1
            packed |= (static_cast<std::uint64_t>(lod.profile_id) & 0xFFull) << 2;      // bits 2..9
            packed |= (static_cast<std::uint64_t>(lod.confidence_q) & 0xFFull) << 10;    // bits 10..17
            packed |= (static_cast<std::uint64_t>(expiry_tick) & 0xFFFFFFFFull) << 18;   // bits 18..49
            return packed;
        }

        static bool UnpackCacheValue(
            std::uint64_t packed,
            std::uint32_t now_tick,
            bool& out_visible,
            bool& out_probabilistic,
            std::uint8_t& out_confidence_q
        ) {
            out_visible = (packed & 1ull) != 0ull;
            out_probabilistic = ((packed >> 1) & 1ull) != 0ull;
            out_confidence_q = static_cast<std::uint8_t>((packed >> 10) & 0xFFull);
            const std::uint32_t expiry = static_cast<std::uint32_t>((packed >> 18) & 0xFFFFFFFFull);
            return !TickExpired(now_tick, expiry);
        }

        template <std::size_t N>
        static bool AtomicCacheTryGet(
            std::array<AtomicCacheSlot, N>& cache,
            std::uint64_t key,
            std::uint32_t now_tick,
            bool& out_visible,
            bool& out_probabilistic,
            std::uint8_t& out_confidence_q,
            std::uint64_t* out_frame = nullptr
        ) {
            if (key == 0ull) {
                return false;
            }

            static_assert((N & (N - 1u)) == 0u, "cache size must be power of two");
            const std::size_t mask = N - 1u;
            std::size_t idx = static_cast<std::size_t>(key) & mask;

            for (std::size_t probe = 0; probe < k_cache_probe_count; ++probe) {
                auto& slot = cache[idx];
                const std::uint64_t seen_key = slot.key.load(std::memory_order_acquire);
                if (seen_key == 0ull) {
                    return false;
                }
                if (seen_key == key) {
                    const std::uint64_t packed = slot.packed.load(std::memory_order_acquire);
                    if (!UnpackCacheValue(packed, now_tick, out_visible, out_probabilistic, out_confidence_q)) {
                        return false;
                    }
                    if (out_frame) {
                        *out_frame = slot.frame.load(std::memory_order_relaxed);
                    }
                    return true;
                }
                idx = (idx + 1u) & mask;
            }
            return false;
        }

        template <std::size_t N>
        static void AtomicCachePut(
            std::array<AtomicCacheSlot, N>& cache,
            std::uint64_t key,
            std::uint64_t packed_value,
            std::uint64_t frame_id
        ) {
            if (key == 0ull) {
                return;
            }

            static_assert((N & (N - 1u)) == 0u, "cache size must be power of two");
            const std::size_t mask = N - 1u;
            std::size_t idx = static_cast<std::size_t>(key) & mask;

            for (std::size_t probe = 0; probe < k_cache_probe_count; ++probe) {
                auto& slot = cache[idx];
                std::uint64_t expected = 0ull;
                if (slot.key.compare_exchange_strong(expected, key, std::memory_order_acq_rel, std::memory_order_acquire)
                    || expected == key) {
                    slot.packed.store(packed_value, std::memory_order_release);
                    slot.frame.store(frame_id, std::memory_order_relaxed);
                    return;
                }
                idx = (idx + 1u) & mask;
            }

            // Deterministic replacement on clustered collisions.
            cache[idx].key.store(key, std::memory_order_release);
            cache[idx].packed.store(packed_value, std::memory_order_release);
            cache[idx].frame.store(frame_id, std::memory_order_relaxed);
        }

        static std::uint64_t BuildLosRayKey(
            std::uint32_t map_hash,
            std::uint8_t mode,
            const Vector3& from,
            const Vector3& to,
            float quant_step
        ) {
            const std::int32_t fx = QuantizeCoord(from.x, quant_step);
            const std::int32_t fy = QuantizeCoord(from.y, quant_step);
            const std::int32_t fz = QuantizeCoord(from.z, quant_step);
            const std::int32_t tx = QuantizeCoord(to.x, quant_step);
            const std::int32_t ty = QuantizeCoord(to.y, quant_step);
            const std::int32_t tz = QuantizeCoord(to.z, quant_step);

            std::uint64_t h = 1469598103934665603ull;
            h = HashCombine64(h, static_cast<std::uint64_t>(map_hash));
            h = HashCombine64(h, static_cast<std::uint64_t>(mode));
            h = HashCombine64(h, static_cast<std::uint32_t>(fx));
            h = HashCombine64(h, static_cast<std::uint32_t>(fy));
            h = HashCombine64(h, static_cast<std::uint32_t>(fz));
            h = HashCombine64(h, static_cast<std::uint32_t>(tx));
            h = HashCombine64(h, static_cast<std::uint32_t>(ty));
            h = HashCombine64(h, static_cast<std::uint32_t>(tz));
            return (h == 0ull) ? 1ull : h;
        }

        static std::uint64_t BuildEntityTemporalKey(
            std::uint32_t map_hash,
            std::uint64_t entity_id,
            std::uint8_t mode,
            const Vector3& from,
            const Vector3& to
        ) {
            std::uint64_t h = 1099511628211ull;
            h = HashCombine64(h, static_cast<std::uint64_t>(map_hash));
            h = HashCombine64(h, entity_id);
            h = HashCombine64(h, static_cast<std::uint64_t>(mode));
            h = HashCombine64(h, static_cast<std::uint32_t>(QuantizeCoord(from.x, 48.0f)));
            h = HashCombine64(h, static_cast<std::uint32_t>(QuantizeCoord(from.y, 48.0f)));
            h = HashCombine64(h, static_cast<std::uint32_t>(QuantizeCoord(from.z, 48.0f)));
            h = HashCombine64(h, static_cast<std::uint32_t>(QuantizeCoord(to.x, 64.0f)));
            h = HashCombine64(h, static_cast<std::uint32_t>(QuantizeCoord(to.y, 64.0f)));
            h = HashCombine64(h, static_cast<std::uint32_t>(QuantizeCoord(to.z, 64.0f)));
            return (h == 0ull) ? 1ull : h;
        }

        static std::uint64_t BuildSpatialKey(
            std::uint32_t map_hash,
            std::uint8_t mode,
            const Vector3& from,
            const Vector3& to,
            float spatial_step
        ) {
            const Vector3 mid{
                (from.x + to.x) * 0.5f,
                (from.y + to.y) * 0.5f,
                (from.z + to.z) * 0.5f
            };
            std::uint64_t h = 1469598103934665603ull;
            h = HashCombine64(h, static_cast<std::uint64_t>(map_hash));
            h = HashCombine64(h, static_cast<std::uint64_t>(mode));
            h = HashCombine64(h, static_cast<std::uint32_t>(QuantizeCoord(mid.x, spatial_step)));
            h = HashCombine64(h, static_cast<std::uint32_t>(QuantizeCoord(mid.y, spatial_step)));
            h = HashCombine64(h, static_cast<std::uint32_t>(QuantizeCoord(mid.z, spatial_step)));
            return (h == 0ull) ? 1ull : h;
        }

        template <std::size_t N>
        static void ClearAtomicCacheSlots(std::array<AtomicCacheSlot, N>& slots) {
            for (auto& slot : slots) {
                slot.packed.store(0ull, std::memory_order_relaxed);
                slot.frame.store(0ull, std::memory_order_relaxed);
                slot.key.store(0ull, std::memory_order_relaxed);
            }
        }

        static void VisibilityWorkerMain() {
            while (g_visibility_worker_run.load(std::memory_order_acquire)) {
                const std::uint32_t write_idx = g_vis_counters_write_idx.load(std::memory_order_acquire) & 1u;
                const std::uint32_t read_idx = write_idx ^ 1u;
                g_vis_counters_read_idx.store(write_idx, std::memory_order_release);
                g_vis_counters_write_idx.store(read_idx, std::memory_order_release);

                auto& target = g_vis_counters_buffers[read_idx];
                target.queries.store(0ull, std::memory_order_relaxed);
                target.trace_calls.store(0ull, std::memory_order_relaxed);
                target.frame_hits.store(0ull, std::memory_order_relaxed);
                target.entity_hits.store(0ull, std::memory_order_relaxed);
                target.spatial_hits.store(0ull, std::memory_order_relaxed);
                target.global_hits.store(0ull, std::memory_order_relaxed);
                target.trace_hits.store(0ull, std::memory_order_relaxed);
                target.fallback_hits.store(0ull, std::memory_order_relaxed);

                std::this_thread::sleep_for(std::chrono::milliseconds(33));
            }
        }

        static void EnsureVisibilityWorker() {
            bool expected = false;
            if (g_visibility_worker_started.compare_exchange_strong(expected, true, std::memory_order_acq_rel, std::memory_order_acquire)) {
                g_visibility_worker_run.store(true, std::memory_order_release);
                g_visibility_worker = std::thread([]() { VisibilityWorkerMain(); });
                g_visibility_worker.detach();
            }
        }

        static bool PathExistsNoThrow(const std::filesystem::path& p) {
            std::error_code ec{};
            return !p.empty() && std::filesystem::exists(p, ec);
        }

        static bool IsDirectoryNoThrow(const std::filesystem::path& p) {
            std::error_code ec{};
            return !p.empty() && std::filesystem::is_directory(p, ec);
        }

        static std::filesystem::path GetExecutableDirectory() {
            char module_path[MAX_PATH]{};
            const DWORD len = GetModuleFileNameA(nullptr, module_path, static_cast<DWORD>(std::size(module_path)));
            if (len == 0 || len >= static_cast<DWORD>(std::size(module_path))) {
                return {};
            }
            std::error_code ec{};
            return std::filesystem::path(module_path).parent_path();
        }

        static std::string ToLowerAscii(std::string s) {
            for (char& c : s) {
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            }
            return s;
        }

        static std::string TrimAscii(std::string s) {
            std::size_t b = 0;
            while (b < s.size() && (s[b] == ' ' || s[b] == '\t' || s[b] == '"' || s[b] == '\'')) {
                ++b;
            }
            std::size_t e = s.size();
            while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '"' || s[e - 1] == '\'')) {
                --e;
            }
            return s.substr(b, e - b);
        }

        static bool IsLikelyMapToken(std::string_view token) {
            if (token.size() < 2 || token.size() > 128) {
                return false;
            }
            for (const char c : token) {
                const bool ok = (c >= '0' && c <= '9')
                    || (c >= 'a' && c <= 'z')
                    || (c >= 'A' && c <= 'Z')
                    || c == '_' || c == '/' || c == '-';
                if (!ok) {
                    return false;
                }
            }
            return true;
        }

        static std::string NormalizeMapToken(std::string token) {
            token = TrimAscii(token);
            if (token.empty()) {
                return {};
            }

            for (char& c : token) {
                if (c == '\\') {
                    c = '/';
                }
            }

            std::string low = ToLowerAscii(token);
            const std::size_t maps_pos = low.find("/maps/");
            if (maps_pos != std::string::npos) {
                token = token.substr(maps_pos + 6);
            }

            if (token.rfind("maps/", 0) == 0) {
                token = token.substr(5);
            }

            const std::size_t slash = token.find_last_of('/');
            if (slash != std::string::npos && slash + 1 < token.size()) {
                token = token.substr(slash + 1);
            }

            low = ToLowerAscii(token);
            for (const char* ext : { ".vpk", ".bsp", ".vmap_c", ".vphys_c", ".tri" }) {
                const std::size_t ext_len = std::char_traits<char>::length(ext);
                if (low.size() > ext_len && low.compare(low.size() - ext_len, ext_len, ext) == 0) {
                    token.resize(token.size() - ext_len);
                    break;
                }
            }

            token = ToLowerAscii(TrimAscii(token));
            if (!IsLikelyMapToken(token)) {
                return {};
            }
            return token;
        }

        static std::string ReadRemoteCString(Memory& mem, std::uintptr_t address) {
            if (address < 0x10000ull || address > 0x7FFFFFFFFFFFull) {
                return {};
            }
            const std::array<char, 128> raw = mem.Read<std::array<char, 128>>(address);
            std::size_t len = 0;
            while (len < raw.size() && raw[len] != '\0') {
                const unsigned char c = static_cast<unsigned char>(raw[len]);
                if (c < 0x20 || c > 0x7E) {
                    return {};
                }
                ++len;
            }
            if (len == 0 || len >= raw.size()) {
                return {};
            }
            return std::string(raw.data(), len);
        }

        struct FindWindowByPidCtx {
            DWORD pid{ 0 };
            HWND hwnd{ nullptr };
        };

        static BOOL CALLBACK EnumTopLevelWindowsByPid(HWND hwnd, LPARAM lParam) {
            if (!IsWindowVisible(hwnd)) {
                return TRUE;
            }

            auto* ctx = reinterpret_cast<FindWindowByPidCtx*>(lParam);
            if (!ctx || ctx->pid == 0) {
                return TRUE;
            }

            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            if (pid != ctx->pid) {
                return TRUE;
            }

            if (GetWindow(hwnd, GW_OWNER) != nullptr) {
                return TRUE;
            }

            ctx->hwnd = hwnd;
            return FALSE;
        }

        static HWND FindTopLevelWindowForPid(DWORD pid) {
            if (pid == 0) {
                return nullptr;
            }

            FindWindowByPidCtx ctx{};
            ctx.pid = pid;
            EnumWindows(EnumTopLevelWindowsByPid, reinterpret_cast<LPARAM>(&ctx));
            return ctx.hwnd;
        }

        static std::string TryResolveMapTokenFromWindowTitle(DWORD pid) {
            const HWND hwnd = FindTopLevelWindowForPid(pid);
            if (!hwnd) {
                return {};
            }

            char title[256]{};
            const int n = GetWindowTextA(hwnd, title, static_cast<int>(std::size(title)));
            if (n <= 0) {
                return {};
            }

            const std::string raw = title;
            if (raw.empty()) {
                return {};
            }

            const std::string delimiters = " |-:";
            std::size_t start = 0;
            while (start < raw.size()) {
                while (start < raw.size() && delimiters.find(raw[start]) != std::string::npos) {
                    ++start;
                }
                std::size_t end = start;
                while (end < raw.size() && delimiters.find(raw[end]) == std::string::npos) {
                    ++end;
                }
                if (end > start) {
                    if (std::string s = NormalizeMapToken(raw.substr(start, end - start)); !s.empty()) {
                        return s;
                    }
                }
                start = end + 1;
            }
            return {};
        }

        static std::string ResolveCurrentMapToken(Memory& mem, std::uintptr_t client_module) {
            if (!client_module) {
                return {};
            }

            const std::uintptr_t global_vars = mem.Read<std::uintptr_t>(client_module + offsets::dwGlobalVars);
            if (!global_vars) {
                return {};
            }

            static constexpr std::array<std::ptrdiff_t, 11> k_candidate_offsets = {
                0x178, 0x180, 0x188, 0x190, 0x198, 0x1A0, 0x1A8, 0x1B0, 0x248, 0x250, 0x258
            };

            auto try_ptr = [&](std::ptrdiff_t off) -> std::string {
                const std::uintptr_t p = mem.Read<std::uintptr_t>(global_vars + off);
                const std::string raw = ReadRemoteCString(mem, p);
                if (raw.empty()) {
                    return {};
                }
                return NormalizeMapToken(raw);
            };

            for (const std::ptrdiff_t off : k_candidate_offsets) {
                if (std::string s = try_ptr(off); !s.empty()) {
                    return s;
                }
            }

            for (std::ptrdiff_t off = 0x80; off <= 0x600; off += 8) {
                if (std::string s = try_ptr(off); !s.empty()) {
                    return s;
                }
            }

            if (std::string s = TryResolveMapTokenFromWindowTitle(mem.process_id); !s.empty()) {
                return s;
            }

            return {};
        }

        static std::filesystem::path ResolveTriDirectory() {
            const std::string cfg_hint = TrimAscii(std::string(g_Config.settings.map_vis_reserved));
            if (!cfg_hint.empty()) {
                std::filesystem::path configured = std::filesystem::path(cfg_hint);
                configured.make_preferred();
                if (PathExistsNoThrow(configured) && IsDirectoryNoThrow(configured)) {
                    return configured;
                }
            }

            if (const char* env = std::getenv("PROJECT69_TRI_DIR"); env && env[0] != '\0') {
                std::filesystem::path env_path = std::filesystem::path(env);
                env_path.make_preferred();
                if (PathExistsNoThrow(env_path) && IsDirectoryNoThrow(env_path)) {
                    return env_path;
                }
            }

            std::error_code ec{};
            const std::filesystem::path cwd = std::filesystem::current_path(ec);
            const std::filesystem::path exe_dir = GetExecutableDirectory();
            const std::array<std::filesystem::path, 5> candidates{
                cwd / "testing" / "tri",
                cwd / "tri",
                exe_dir / "testing" / "tri",
                exe_dir.parent_path() / "testing" / "tri",
                exe_dir / "tri"
            };

            for (const auto& candidate : candidates) {
                if (PathExistsNoThrow(candidate) && IsDirectoryNoThrow(candidate)) {
                    return candidate;
                }
            }
            return {};
        }

        static bool BuildTriFileIndex() {
            if (g_cache.tri_index_built) {
                return g_cache.indexed_map_count > 0;
            }

            g_cache.tri_index_built = true;
            g_cache.tri_file_index.clear();
            g_cache.indexed_map_count = 0;
            g_cache.tri_root.clear();

            const std::filesystem::path tri_dir = ResolveTriDirectory();
            if (tri_dir.empty()) {
                g_cache.last_status = "tri preload skipped: map directory not found";
                return false;
            }

            std::error_code ec{};
            for (const auto& entry : std::filesystem::directory_iterator(tri_dir, ec)) {
                if (ec) {
                    break;
                }
                std::error_code entry_ec{};
                if (!entry.is_regular_file(entry_ec) || entry_ec) {
                    continue;
                }
                const auto ext = ToLowerAscii(entry.path().extension().string());
                if (ext != ".tri") {
                    continue;
                }

                const std::string stem = ToLowerAscii(entry.path().stem().string());
                if (stem.empty()) {
                    continue;
                }

                const std::uintmax_t bytes = entry.file_size(entry_ec);
                if (entry_ec) {
                    continue;
                }
                if (bytes < sizeof(float) * 9 || (bytes % (sizeof(float) * 9)) != 0) {
                    continue;
                }

                TriFileEntry index_entry{};
                index_entry.file_path = entry.path();
                index_entry.file_size = bytes;
                index_entry.triangle_count_hint = static_cast<std::size_t>(bytes / (sizeof(float) * 9));

                if (g_cache.tri_file_index.find(stem) == g_cache.tri_file_index.end()) {
                    g_cache.tri_file_index.emplace(stem, index_entry);
                }

                if (const std::string normalized = NormalizeMapToken(stem); !normalized.empty()) {
                    if (g_cache.tri_file_index.find(normalized) == g_cache.tri_file_index.end()) {
                        g_cache.tri_file_index.emplace(normalized, index_entry);
                    }
                }
            }

            std::unordered_map<std::string, bool> unique_files{};
            for (const auto& it : g_cache.tri_file_index) {
                unique_files.emplace(it.second.file_path.string(), true);
            }
            g_cache.indexed_map_count = unique_files.size();
            g_cache.tri_root = tri_dir;

            if (g_cache.indexed_map_count > 0) {
                g_cache.last_status = "indexed " + std::to_string(static_cast<unsigned long long>(g_cache.indexed_map_count)) + " map tri files";
                return true;
            }

            g_cache.last_status = "tri preload skipped: no valid .tri files found";
            return false;
        }

        static void WarmTriFiles() {
            if (g_cache.tri_files_warmed) {
                return;
            }
            g_cache.tri_files_warmed = true;

            if (!BuildTriFileIndex()) {
                return;
            }

            std::unordered_map<std::string, bool> seen{};
            std::array<char, 1024 * 1024> chunk{};
            for (const auto& it : g_cache.tri_file_index) {
                const std::string key = it.second.file_path.string();
                if (seen.find(key) != seen.end()) {
                    continue;
                }
                seen.emplace(key, true);

                std::ifstream in(it.second.file_path, std::ios::binary);
                if (!in) {
                    continue;
                }
                while (in.read(chunk.data(), static_cast<std::streamsize>(chunk.size())) || in.gcount() > 0) {
                }
            }
        }

        static bool TryLoadIndexedTriMap(const std::string& map_token) {
            if (map_token.empty()) {
                return false;
            }
            if (!BuildTriFileIndex()) {
                return false;
            }

            const std::string key = ToLowerAscii(map_token);
            const auto it = g_cache.tri_file_index.find(key);
            if (it == g_cache.tri_file_index.end()) {
                return false;
            }

            if (g_cache.loaded_from_tri && g_cache.map.loaded && g_cache.active_map_token == key) {
                g_cache.load_attempted = true;
                g_cache.last_status = "using cached tri map data (" + key + ")";
                return true;
            }

            TriMap parsed{};
            if (!parsed.LoadFromTriFile(it->second.file_path)) {
                g_cache.last_status = "failed to load tri map file for " + key;
                return false;
            }

            {
                std::unique_lock<std::shared_mutex> map_lock(g_map_mutex);
                g_cache.map = std::move(parsed);
            }
            g_cache.loaded_from_tri = true;
            g_cache.loaded_from_runtime = false;
            g_cache.active_map_token = key;
            g_cache.load_attempted = true;
            g_cache.last_status = "loaded tri map \"" + key + "\" (" + std::to_string(static_cast<unsigned long long>(it->second.triangle_count_hint)) + " tris)";
            return true;
        }

        static bool TryActivateIndexedMap(Memory& mem, std::uintptr_t client_module) {
            if (!BuildTriFileIndex()) {
                return false;
            }

            const ULONGLONG now = GetTickCount64();
            std::string map_token = g_cache.cached_map_token;
            if (g_cache.last_map_poll_tick == 0 || (now - g_cache.last_map_poll_tick) > 750) {
                map_token = ResolveCurrentMapToken(mem, client_module);
                g_cache.cached_map_token = map_token;
                g_cache.last_map_poll_tick = now;
            }
            if (map_token.empty()) {
                return false;
            }
            return TryLoadIndexedTriMap(map_token);
        }

        static bool TryLoadRuntimeMap(Memory& mem, std::uintptr_t client_module) {
            if (!client_module) {
                g_cache.last_status = "runtime parse skipped: missing client module";
                return false;
            }

            const ULONGLONG now = GetTickCount64();
            std::string map_token = g_cache.cached_map_token;
            if (g_cache.last_map_poll_tick == 0 || (now - g_cache.last_map_poll_tick) > 750) {
                map_token = ResolveCurrentMapToken(mem, client_module);
                g_cache.cached_map_token = map_token;
                g_cache.last_map_poll_tick = now;
            }

            if (map_token.empty() && g_cache.indexed_map_count > 0) {
                g_cache.last_status = "waiting for map detection (indexed tri maps ready)";
                return false;
            }

            if (g_cache.next_runtime_retry_tick > now && g_cache.last_runtime_attempt_tick != 0) {
                const ULONGLONG wait_ms = g_cache.next_runtime_retry_tick - now;
                g_cache.load_attempted = true;
                g_cache.last_status =
                    "runtime parse cooldown active (" + std::to_string(static_cast<unsigned long long>(wait_ms))
                    + " ms until retry)";
                return false;
            }

            if (g_cache.runtime_attempted
                && g_cache.runtime_client_module == client_module
                && g_cache.loaded_from_runtime
                && g_cache.map.loaded
                && map_token == g_cache.runtime_map_token) {
                g_cache.last_status = "runtime map already loaded from process memory";
                return true;
            }

            g_cache.runtime_attempted = true;
            g_cache.runtime_client_module = client_module;
            g_cache.runtime_map_token = map_token;
            g_cache.last_runtime_attempt_tick = now;

            std::vector<MapVisibility::runtime::RuntimeTriangle> runtime_tris{};
            if (!MapVisibility::runtime::ParseFromCatalystLikeVphys(mem, client_module, runtime_tris)) {
                g_cache.loaded_from_runtime = false;
                g_cache.load_attempted = true;
                g_cache.runtime_failure_streak = (std::min)(g_cache.runtime_failure_streak + 1u, 12u);
                const unsigned shift = (std::min)(g_cache.runtime_failure_streak, 4u);
                const ULONGLONG retry_ms = (std::min)(3000ULL, 300ULL << shift);
                g_cache.next_runtime_retry_tick = now + retry_ms;
                g_cache.last_status =
                    "runtime parse failed (vphys/catalyst extraction), retry in "
                    + std::to_string(static_cast<unsigned long long>(retry_ms)) + " ms";
                return false;
            }

            TriMap parsed{};
            if (!parsed.LoadFromRuntimeTriangles(runtime_tris)) {
                g_cache.loaded_from_runtime = false;
                g_cache.load_attempted = true;
                g_cache.runtime_failure_streak = (std::min)(g_cache.runtime_failure_streak + 1u, 12u);
                const unsigned shift = (std::min)(g_cache.runtime_failure_streak, 4u);
                const ULONGLONG retry_ms = (std::min)(3000ULL, 300ULL << shift);
                g_cache.next_runtime_retry_tick = now + retry_ms;
                g_cache.last_status =
                    "runtime parse produced invalid or empty triangle set, retry in "
                    + std::to_string(static_cast<unsigned long long>(retry_ms)) + " ms";
                return false;
            }

            {
                std::unique_lock<std::shared_mutex> map_lock(g_map_mutex);
                g_cache.map = std::move(parsed);
            }
            g_cache.loaded_from_tri = false;
            g_cache.loaded_from_runtime = true;
            g_cache.active_map_token = map_token;
            g_cache.load_attempted = true;
            g_cache.runtime_failure_streak = 0;
            g_cache.next_runtime_retry_tick = 0;
            g_cache.last_status = "loaded runtime map triangles from process memory";
            return true;
        }

        static bool RefreshMapTokenAndInvalidateIfChanged(Memory& mem, std::uintptr_t client_module) {
            if (!client_module) {
                return false;
            }

            const ULONGLONG now = GetTickCount64();
            std::string map_token = g_cache.cached_map_token;
            if (g_cache.last_map_poll_tick == 0 || (now - g_cache.last_map_poll_tick) > 350ULL) {
                map_token = ResolveCurrentMapToken(mem, client_module);
                g_cache.cached_map_token = map_token;
                g_cache.last_map_poll_tick = now;
            }

            if (map_token.empty() || g_cache.active_map_token.empty() || map_token == g_cache.active_map_token) {
                return false;
            }

            const std::string previous_map = g_cache.active_map_token;
            {
                std::unique_lock<std::shared_mutex> map_lock(g_map_mutex);
                g_cache.map = TriMap{};
            }
            g_cache.loaded_from_runtime = false;
            g_cache.loaded_from_tri = false;
            g_cache.runtime_attempted = false;
            g_cache.runtime_client_module = 0;
            g_cache.runtime_map_token.clear();
            g_cache.active_map_token.clear();
            g_cache.load_attempted = false;
            g_cache.last_runtime_attempt_tick = 0;
            g_cache.next_runtime_retry_tick = 0;
            g_cache.runtime_failure_streak = 0;
            ClearAtomicCacheSlots(g_global_los_cache);
            ClearAtomicCacheSlots(g_entity_los_cache);
            ClearAtomicCacheSlots(g_spatial_los_cache);
            g_cache.last_status =
                "map changed from \"" + previous_map + "\" to \"" + map_token + "\"; reloading runtime physics";
            return true;
        }

        static bool EnsureLoaded(Memory* mem = nullptr, std::uintptr_t client_module = 0) {
            EnsureVisibilityWorker();
            if (mem && client_module) {
                (void)RefreshMapTokenAndInvalidateIfChanged(*mem, client_module);
            }

            {
                std::shared_lock<std::shared_mutex> map_lock(g_map_mutex);
                if (g_cache.map.loaded && (g_cache.loaded_from_runtime || g_cache.loaded_from_tri)) {
                    g_cache.load_attempted = true;
                    g_cache.last_status = g_cache.loaded_from_runtime
                        ? "using cached runtime map data"
                        : "using cached tri map data";
                    return true;
                }
            }

            if (mem && client_module) {
                if (TryLoadRuntimeMap(*mem, client_module)) {
                    return true;
                }
                if (TryActivateIndexedMap(*mem, client_module)) {
                    g_cache.load_attempted = true;
                    if (g_cache.last_status.empty()) {
                        g_cache.last_status = "runtime parse unavailable, switched to tri cache";
                    }
                    return true;
                }
                return false;
            }

            g_cache.load_attempted = true;
            g_cache.last_status = "map data not loaded yet (missing process/module context)";
            return false;
        }

        static bool IsFinitePoint(const Vector3& p) {
            return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
        }

        static bool RunOptimizedLosQuery(
            const Vector3& from,
            const Vector3& to,
            const VisibilityQueryOptions& options,
            VisibilityQueryStats* out_stats
        ) {
            VisibilityQueryStats stats{};
            BumpCounter(CounterWriteBuffer().queries);

            {
                std::shared_lock<std::shared_mutex> map_lock(g_map_mutex);
                if (!g_cache.map.loaded) {
                    stats.tier = VisibilityTier::Fallback;
                    stats.cache_hit = false;
                    stats.confidence = 0.0f;
                    if (out_stats) {
                        *out_stats = stats;
                    }
                    return false;
                }
            }

            if (!IsFinitePoint(from) || !IsFinitePoint(to)) {
                stats.tier = VisibilityTier::Fallback;
                stats.cache_hit = false;
                stats.confidence = 0.0f;
                if (out_stats) {
                    *out_stats = stats;
                }
                return false;
            }

            const Vector3 d{ to.x - from.x, to.y - from.y, to.z - from.z };
            const float dist_sq = d.x * d.x + d.y * d.y + d.z * d.z;
            if (!std::isfinite(dist_sq) || dist_sq <= 1e-5f) {
                stats.cache_hit = true;
                stats.tier = VisibilityTier::Fallback;
                stats.confidence = 1.0f;
                if (out_stats) {
                    *out_stats = stats;
                }
                return true;
            }
            const float distance_units = std::sqrt(dist_sq);
            const VisibilityLodProfile lod = ChooseLodProfile(distance_units, options.high_importance, options.threat);
            const std::uint32_t now_tick = TickNow32();
            const std::uint32_t map_hash = MapHashToken(g_cache.active_map_token);
            const std::uint8_t mode = options.hitbox_mode;

            const std::uint32_t entity_ttl = (std::max)(lod.ttl_ms * 2u, 48u);
            const std::uint32_t spatial_ttl = (std::max)(lod.ttl_ms * 3u, 96u);

            if (options.entity_id != 0ull) {
                const std::uint64_t entity_key = BuildEntityTemporalKey(map_hash, options.entity_id, mode, from, to);
                bool cached_visible = false;
                bool cached_prob = false;
                std::uint8_t cached_conf = 0u;
                std::uint64_t cached_frame = 0ull;
                if (AtomicCacheTryGet(g_entity_los_cache, entity_key, now_tick, cached_visible, cached_prob, cached_conf, &cached_frame)) {
                    const bool frame_ok = (options.frame_id == 0ull)
                        || (cached_frame == 0ull)
                        || (options.frame_id >= cached_frame && (options.frame_id - cached_frame) <= 4ull);
                    if (frame_ok) {
                        stats.cache_hit = true;
                        stats.tier = VisibilityTier::EntityTemporal;
                        stats.used_probabilistic = cached_prob;
                        stats.confidence = static_cast<float>(cached_conf) / 255.0f;
                        BumpCounter(CounterWriteBuffer().entity_hits);
                        if (out_stats) {
                            *out_stats = stats;
                        }
                        return cached_visible;
                    }
                }
            }

            const std::uint64_t spatial_key = BuildSpatialKey(map_hash, mode, from, to, lod.spatial_step);
            bool spatial_cached_visible = false;
            bool spatial_cached_prob = false;
            std::uint8_t spatial_cached_conf = 0u;
            bool have_spatial_cache = AtomicCacheTryGet(
                g_spatial_los_cache,
                spatial_key,
                now_tick,
                spatial_cached_visible,
                spatial_cached_prob,
                spatial_cached_conf
            );
            if (have_spatial_cache && !options.high_importance && distance_units > 2500.0f && spatial_cached_conf >= 175u) {
                stats.cache_hit = true;
                stats.tier = VisibilityTier::Spatial;
                stats.used_probabilistic = spatial_cached_prob;
                stats.confidence = static_cast<float>(spatial_cached_conf) / 255.0f;
                BumpCounter(CounterWriteBuffer().spatial_hits);
                if (out_stats) {
                    *out_stats = stats;
                }
                return spatial_cached_visible;
            }

            const std::uint64_t ray_key = BuildLosRayKey(map_hash, mode, from, to, lod.quant_step);
            bool global_cached_visible = false;
            bool global_cached_prob = false;
            std::uint8_t global_cached_conf = 0u;
            if (AtomicCacheTryGet(g_global_los_cache, ray_key, now_tick, global_cached_visible, global_cached_prob, global_cached_conf)) {
                stats.cache_hit = true;
                stats.tier = VisibilityTier::Global;
                stats.used_probabilistic = global_cached_prob;
                stats.confidence = static_cast<float>(global_cached_conf) / 255.0f;
                BumpCounter(CounterWriteBuffer().global_hits);
                if (out_stats) {
                    *out_stats = stats;
                }
                return global_cached_visible;
            }

            if (!options.high_importance && options.allow_probabilistic && have_spatial_cache && distance_units > 4200.0f) {
                const std::uint32_t sample_period = (distance_units > 6200.0f) ? 5u : 3u;
                const std::uint64_t hash_seed =
                    static_cast<std::uint64_t>(now_tick / 16u)
                    ^ ray_key
                    ^ (options.entity_id * 0x9e3779b97f4a7c15ull);
                const bool take_spatial_answer = (static_cast<std::uint32_t>(hash_seed % sample_period) != 0u);
                if (take_spatial_answer && spatial_cached_conf >= 145u) {
                    const std::uint64_t packed = PackCacheValue(spatial_cached_visible, now_tick + lod.ttl_ms, lod, true);
                    AtomicCachePut(g_global_los_cache, ray_key, packed, options.frame_id);
                    stats.cache_hit = true;
                    stats.used_probabilistic = true;
                    stats.tier = VisibilityTier::Spatial;
                    stats.confidence = static_cast<float>(spatial_cached_conf) / 255.0f;
                    BumpCounter(CounterWriteBuffer().spatial_hits);
                    if (out_stats) {
                        *out_stats = stats;
                    }
                    return spatial_cached_visible;
                }
            }

            BumpCounter(CounterWriteBuffer().trace_calls);
            bool visible = false;
            {
                std::shared_lock<std::shared_mutex> map_lock(g_map_mutex);
                visible = !g_cache.map.IsBlocked(from, to);
            }
            stats.trace_calls = 1u;
            stats.tier = VisibilityTier::Trace;
            stats.cache_hit = false;
            stats.confidence = 1.0f;
            BumpCounter(CounterWriteBuffer().trace_hits);

            const std::uint64_t global_packed = PackCacheValue(visible, now_tick + lod.ttl_ms, lod, false);
            AtomicCachePut(g_global_los_cache, ray_key, global_packed, options.frame_id);

            const VisibilityLodProfile spatial_lod{
                lod.quant_step,
                lod.spatial_step,
                spatial_ttl,
                lod.packet_width,
                static_cast<std::uint8_t>((std::max)(lod.confidence_q, static_cast<std::uint8_t>(170u))),
                lod.profile_id
            };
            const std::uint64_t spatial_packed = PackCacheValue(visible, now_tick + spatial_ttl, spatial_lod, false);
            AtomicCachePut(g_spatial_los_cache, spatial_key, spatial_packed, options.frame_id);

            if (options.entity_id != 0ull) {
                const VisibilityLodProfile entity_lod{
                    lod.quant_step,
                    lod.spatial_step,
                    entity_ttl,
                    lod.packet_width,
                    255u,
                    lod.profile_id
                };
                const std::uint64_t entity_key = BuildEntityTemporalKey(map_hash, options.entity_id, mode, from, to);
                const std::uint64_t entity_packed = PackCacheValue(visible, now_tick + entity_ttl, entity_lod, false);
                AtomicCachePut(g_entity_los_cache, entity_key, entity_packed, options.frame_id);
            }

            if (out_stats) {
                *out_stats = stats;
            }
            return visible;
        }
    } // namespace detail

    inline bool QueryLineOfSight(
        Memory& mem,
        std::uintptr_t client_module,
        const Vector3& from,
        const Vector3& to,
        const VisibilityQueryOptions& options = {},
        VisibilityQueryStats* out_stats = nullptr
    ) {
        if (!g_Config.settings.map_vis_check) {
            if (out_stats) {
                out_stats->cache_hit = true;
                out_stats->tier = VisibilityTier::Fallback;
                out_stats->confidence = 1.0f;
            }
            return true;
        }
        if (!detail::EnsureLoaded(&mem, client_module)) {
            if (out_stats) {
                out_stats->cache_hit = false;
                out_stats->tier = VisibilityTier::Fallback;
                out_stats->confidence = 0.0f;
            }
            return false;
        }
        return detail::RunOptimizedLosQuery(from, to, options, out_stats);
    }

    inline bool QueryLineOfSight(
        const Vector3& from,
        const Vector3& to,
        const VisibilityQueryOptions& options = {},
        VisibilityQueryStats* out_stats = nullptr
    ) {
        if (!g_Config.settings.map_vis_check) {
            if (out_stats) {
                out_stats->cache_hit = true;
                out_stats->tier = VisibilityTier::Fallback;
                out_stats->confidence = 1.0f;
            }
            return true;
        }
        if (!detail::EnsureLoaded(nullptr, 0)) {
            if (out_stats) {
                out_stats->cache_hit = false;
                out_stats->tier = VisibilityTier::Fallback;
                out_stats->confidence = 0.0f;
            }
            return false;
        }
        return detail::RunOptimizedLosQuery(from, to, options, out_stats);
    }

    template <VisibilityRayRange TRays>
    inline std::size_t QueryLineOfSightBatch(
        Memory& mem,
        std::uintptr_t client_module,
        const TRays& rays,
        std::span<bool> out_visible
    ) {
        if (!detail::EnsureLoaded(&mem, client_module)) {
            return 0u;
        }

        std::size_t count = 0u;
        for (const auto& ray : rays) {
            if (count >= out_visible.size()) {
                break;
            }
            out_visible[count] = detail::RunOptimizedLosQuery(ray.from, ray.to, ray.options, nullptr);
            ++count;
        }
        return count;
    }

    inline std::size_t QueryLineOfSightBatch(
        Memory& mem,
        std::uintptr_t client_module,
        std::span<const VisibilityRayRequest> rays,
        std::span<bool> out_visible
    ) {
        if (!detail::EnsureLoaded(&mem, client_module)) {
            return 0u;
        }
        const std::size_t count = (std::min)(rays.size(), out_visible.size());
        for (std::size_t i = 0; i < count; ++i) {
            out_visible[i] = detail::RunOptimizedLosQuery(rays[i].from, rays[i].to, rays[i].options, nullptr);
        }
        return count;
    }

    inline bool HasLineOfSight(Memory& mem, std::uintptr_t client_module, const Vector3& from, const Vector3& to) {
        return QueryLineOfSight(mem, client_module, from, to, VisibilityQueryOptions{}, nullptr);
    }

    inline bool HasLineOfSight(const Vector3& from, const Vector3& to) {
        return QueryLineOfSight(from, to, VisibilityQueryOptions{}, nullptr);
    }

    inline TraceResult TraceRay(const Vector3& from, const Vector3& to) {
        if (!detail::EnsureLoaded(nullptr, 0)) {
            return {};
        }
        std::shared_lock<std::shared_mutex> map_lock(detail::g_map_mutex);
        return detail::g_cache.map.TraceRay(from, to);
    }

    inline TraceResult TraceRay(Memory& mem, std::uintptr_t client_module, const Vector3& from, const Vector3& to) {
        if (!detail::EnsureLoaded(&mem, client_module)) {
            return {};
        }
        std::shared_lock<std::shared_mutex> map_lock(detail::g_map_mutex);
        return detail::g_cache.map.TraceRay(from, to);
    }

    inline std::vector<HitEntry> TraceRayAll(Memory& mem, std::uintptr_t client_module, const Vector3& from, const Vector3& to) {
        if (!detail::EnsureLoaded(&mem, client_module)) {
            return {};
        }
        std::shared_lock<std::shared_mutex> map_lock(detail::g_map_mutex);
        return detail::g_cache.map.TraceRayAll(from, to);
    }

    inline std::vector<HitEntry> TraceRayAll(const Vector3& from, const Vector3& to) {
        if (!detail::EnsureLoaded(nullptr, 0)) {
            return {};
        }
        std::shared_lock<std::shared_mutex> map_lock(detail::g_map_mutex);
        return detail::g_cache.map.TraceRayAll(from, to);
    }

    inline std::vector<PenetrationSegment> BuildSegments(const std::vector<HitEntry>& hits, float ray_length) {
        {
            std::shared_lock<std::shared_mutex> map_lock(detail::g_map_mutex);
            if (!detail::g_cache.map.loaded) {
                return {};
            }
            return detail::g_cache.map.BuildSegments(hits, ray_length);
        }
    }

    inline bool IsMapTraceActive() {
        std::shared_lock<std::shared_mutex> map_lock(detail::g_map_mutex);
        return g_Config.settings.map_vis_check && detail::g_cache.map.loaded;
    }

    inline std::size_t CollectDebugTriangles(
        Memory& mem,
        std::uintptr_t client_module,
        const Vector3& center,
        float radius,
        std::size_t max_triangles,
        std::vector<DebugTriangle>& out
    ) {
        if (!g_Config.settings.map_vis_check) {
            out.clear();
            return 0;
        }
        if (!detail::EnsureLoaded(&mem, client_module)) {
            out.clear();
            return 0;
        }
        std::shared_lock<std::shared_mutex> map_lock(detail::g_map_mutex);
        return detail::g_cache.map.CollectDebugTriangles(center, radius, max_triangles, out);
    }

    inline void PreloadAllMapsOnStartup(Memory* mem = nullptr, std::uintptr_t client_module = 0) {
        if (g_Config.settings.map_vis_check && mem && client_module) {
            (void)detail::EnsureLoaded(mem, client_module);
        }
    }

    inline DebugInfo GetDebugInfo(Memory* mem = nullptr, std::uintptr_t client_module = 0, bool ensure_loaded = true) {
        if (ensure_loaded && g_Config.settings.map_vis_check) {
            (void)detail::EnsureLoaded(mem, client_module);
        }

        DebugInfo info{};
        info.enabled = g_Config.settings.map_vis_check;

        const auto& cache = detail::g_cache;
        info.load_attempted = cache.load_attempted;
        {
            std::shared_lock<std::shared_mutex> map_lock(detail::g_map_mutex);
            info.loaded = cache.map.loaded;
            info.triangle_count = cache.map.triangles.size();
            info.bvh_node_count = cache.map.nodes.size();
        }
        info.loaded_from_tri = cache.loaded_from_tri;
        info.loaded_from_runtime = cache.loaded_from_runtime;
        info.runtime_attempted = cache.runtime_attempted;
        info.indexed_map_count = cache.indexed_map_count;
        info.active_map = cache.active_map_token;

        if (!cache.last_status.empty()) {
            info.status_message = cache.last_status;
        } else if (!info.enabled) {
            info.status_message = "map visibility disabled";
        } else if (info.loaded_from_tri) {
            info.status_message = "tri map visibility data loaded";
        } else if (info.loaded) {
            info.status_message = "runtime map visibility data loaded";
        } else {
            info.status_message = "runtime map visibility data not loaded";
        }

        return info;
    }
}
