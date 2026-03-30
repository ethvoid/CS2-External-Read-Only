#pragma once

#include "../memory/memory.h"
#include "../sdk/structs.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include <tlhelp32.h>
#include <windows.h>

namespace MapVisibility::runtime {
    struct SurfaceInfo {
        float penetration{ 1.0f };
        std::uint32_t surface_type{ 0 };
        std::uint8_t global_index{ 0xFF };
    };

    struct RuntimeTriangle {
        Vector3 v0{};
        Vector3 v1{};
        Vector3 v2{};
        SurfaceInfo surface{};
    };

    struct GlobalSurfaceEntry {
        float unk_00;
        char name[8];
        std::uint32_t surface_type;
        float penetration_mod;
        float unk_01;
        std::uint32_t unk_02;
        std::uint32_t unk_03;
    };

    namespace detail {
        constexpr std::size_t k_inner_node_size = 32;
        constexpr std::size_t k_outer_node_size = 48;

        struct InnerNode {
            float min[3]{};
            std::uint32_t packed0{};
            float max[3]{};
            std::uint32_t packed1{};

            std::uint32_t Type() const {
                return packed0 >> 30;
            }

            std::uint32_t Payload() const {
                return packed0 & 0x3FFFFFFFu;
            }
        };

        struct Hedge {
            std::uint8_t next{};
            std::uint8_t twin{};
            std::uint8_t vert{};
            std::uint8_t face{};
        };

        struct Quat {
            float x{};
            float y{};
            float z{};
            float w{};
        };

        struct Mat3 {
            float m[3][3]{};
        };

        struct SectionInfo {
            std::uintptr_t base{};
            std::size_t size{};
            std::uint32_t characteristics{};
            char name[9]{};
        };

        static bool ReadRaw(const Memory& mem, std::uintptr_t address, void* out, std::size_t size) {
            if (!mem.process_handle || !address || !out || size == 0) {
                return false;
            }

            SIZE_T bytes_read = 0;
            return ReadProcessMemory(
                mem.process_handle,
                reinterpret_cast<LPCVOID>(address),
                out,
                size,
                &bytes_read
            ) != 0 && bytes_read == size;
        }

        static std::size_t GetModuleSizeByBase(const Memory& mem, std::uintptr_t module_base) {
            if (!mem.process_id || !module_base) {
                return 0;
            }

            MODULEENTRY32W entry{};
            entry.dwSize = sizeof(entry);
            const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, mem.process_id);
            if (snapshot == INVALID_HANDLE_VALUE) {
                return 0;
            }

            std::size_t size = 0;
            if (Module32FirstW(snapshot, &entry)) {
                do {
                    if (reinterpret_cast<std::uintptr_t>(entry.modBaseAddr) == module_base) {
                        size = static_cast<std::size_t>(entry.modBaseSize);
                        break;
                    }
                } while (Module32NextW(snapshot, &entry));
            }
            CloseHandle(snapshot);
            return size;
        }

        static std::vector<SectionInfo> GetSections(const Memory& mem, std::uintptr_t module_base) {
            std::vector<SectionInfo> sections{};
            if (!module_base) {
                return sections;
            }

            IMAGE_DOS_HEADER dos{};
            if (!ReadRaw(mem, module_base, &dos, sizeof(dos)) || dos.e_magic != IMAGE_DOS_SIGNATURE) {
                return sections;
            }

            IMAGE_NT_HEADERS nt{};
            const std::uintptr_t nt_addr = module_base + static_cast<std::uintptr_t>(dos.e_lfanew);
            if (!ReadRaw(mem, nt_addr, &nt, sizeof(nt)) || nt.Signature != IMAGE_NT_SIGNATURE) {
                return sections;
            }

            const std::uintptr_t first_section =
                nt_addr + offsetof(IMAGE_NT_HEADERS, OptionalHeader) + nt.FileHeader.SizeOfOptionalHeader;

            sections.reserve(nt.FileHeader.NumberOfSections);
            for (std::uint16_t i = 0; i < nt.FileHeader.NumberOfSections; ++i) {
                IMAGE_SECTION_HEADER hdr{};
                if (!ReadRaw(mem, first_section + static_cast<std::uintptr_t>(i) * sizeof(hdr), &hdr, sizeof(hdr))) {
                    continue;
                }

                SectionInfo sec{};
                sec.base = module_base + static_cast<std::uintptr_t>(hdr.VirtualAddress);
                sec.size = static_cast<std::size_t>(hdr.Misc.VirtualSize);
                sec.characteristics = hdr.Characteristics;
                std::memcpy(sec.name, hdr.Name, 8);
                sec.name[8] = '\0';
                sections.push_back(sec);
            }
            return sections;
        }

        static std::uintptr_t FindBytesInRegion(
            const Memory& mem,
            std::uintptr_t base,
            std::size_t size,
            const std::uint8_t* needle,
            std::size_t needle_size
        ) {
            if (!base || size == 0 || !needle || needle_size == 0 || needle_size > size) {
                return 0;
            }

            std::vector<std::uint8_t> data{};
            data.resize(size);
            if (!ReadRaw(mem, base, data.data(), data.size())) {
                return 0;
            }

            for (std::size_t i = 0; i + needle_size <= data.size(); ++i) {
                if (std::memcmp(data.data() + i, needle, needle_size) == 0) {
                    return base + i;
                }
            }
            return 0;
        }

        static std::uintptr_t FindQwordInSections(
            const Memory& mem,
            std::uintptr_t module_base,
            std::uintptr_t value,
            std::uint32_t section_filter
        ) {
            for (const auto& sec : GetSections(mem, module_base)) {
                if ((sec.characteristics & section_filter) == 0 || sec.size < sizeof(std::uintptr_t)) {
                    continue;
                }

                std::vector<std::uint8_t> data{};
                data.resize(sec.size);
                if (!ReadRaw(mem, sec.base, data.data(), data.size())) {
                    continue;
                }

                for (std::size_t i = 0; i + sizeof(std::uintptr_t) <= data.size(); i += sizeof(std::uintptr_t)) {
                    std::uintptr_t q = 0;
                    std::memcpy(&q, data.data() + i, sizeof(q));
                    if (q == value) {
                        return sec.base + i;
                    }
                }
            }
            return 0;
        }

        static std::uintptr_t FindVtable(const Memory& mem, std::uintptr_t module_base, std::string_view class_name) {
            if (!module_base || class_name.empty()) {
                return 0;
            }

            const std::string descriptor = ".?AV" + std::string(class_name) + "@@";
            const std::vector<std::uint8_t> descriptor_bytes(descriptor.begin(), descriptor.end());

            std::uintptr_t type_descriptor = 0;
            for (const auto& sec : GetSections(mem, module_base)) {
                constexpr std::uint32_t required = IMAGE_SCN_CNT_INITIALIZED_DATA | IMAGE_SCN_MEM_READ;
                if ((sec.characteristics & required) != required || sec.size <= descriptor_bytes.size()) {
                    continue;
                }

                std::vector<std::uint8_t> data{};
                data.resize(sec.size);
                if (!ReadRaw(mem, sec.base, data.data(), data.size())) {
                    continue;
                }

                for (std::size_t i = 0; i + descriptor_bytes.size() + 1 <= data.size(); ++i) {
                    if (std::memcmp(data.data() + i, descriptor_bytes.data(), descriptor_bytes.size()) == 0
                        && data[i + descriptor_bytes.size()] == 0) {
                        type_descriptor = (sec.base + i) - 0x10;
                        break;
                    }
                }

                if (type_descriptor) {
                    break;
                }
            }

            if (!type_descriptor) {
                return 0;
            }

            const std::uint32_t descriptor_rva = static_cast<std::uint32_t>(type_descriptor - module_base);
            std::uintptr_t col_addr = 0;

            for (const auto& sec : GetSections(mem, module_base)) {
                const std::string sec_name(sec.name);
                if (sec_name.find(".rdata") == std::string::npos || sec.size < 0x30) {
                    continue;
                }

                std::vector<std::uint8_t> data{};
                data.resize(sec.size);
                if (!ReadRaw(mem, sec.base, data.data(), data.size())) {
                    continue;
                }

                for (std::size_t i = 0; i + 0x30 <= data.size(); i += 8) {
                    const auto* u32 = reinterpret_cast<const std::uint32_t*>(data.data() + i);
                    if (u32[3] == descriptor_rva) {
                        col_addr = sec.base + i;
                        break;
                    }
                }

                if (col_addr) {
                    break;
                }
            }

            if (!col_addr) {
                return 0;
            }

            const std::uintptr_t col_ref = FindQwordInSections(mem, module_base, col_addr, IMAGE_SCN_MEM_READ);
            return col_ref ? (col_ref + 8) : 0;
        }

        static std::uintptr_t ResolveRip(const Memory& mem, std::uintptr_t address, std::int32_t offset = 3, std::int32_t length = 7) {
            const std::int32_t rva = mem.Read<std::int32_t>(address + static_cast<std::uintptr_t>(offset));
            return address + static_cast<std::uintptr_t>(length) + static_cast<std::intptr_t>(rva);
        }

        static Mat3 QuatToMatrix(const Quat& q) {
            const float xx = q.x * q.x;
            const float yy = q.y * q.y;
            const float zz = q.z * q.z;
            const float xy = q.x * q.y;
            const float xz = q.x * q.z;
            const float yz = q.y * q.z;
            const float wx = q.w * q.x;
            const float wy = q.w * q.y;
            const float wz = q.w * q.z;

            Mat3 m{};
            m.m[0][0] = 1.0f - 2.0f * (yy + zz);
            m.m[0][1] = 2.0f * (xy + wz);
            m.m[0][2] = 2.0f * (xz - wy);
            m.m[1][0] = 2.0f * (xy - wz);
            m.m[1][1] = 1.0f - 2.0f * (xx + zz);
            m.m[1][2] = 2.0f * (yz + wx);
            m.m[2][0] = 2.0f * (xz + wy);
            m.m[2][1] = 2.0f * (yz - wx);
            m.m[2][2] = 1.0f - 2.0f * (xx + yy);
            return m;
        }

        static Vector3 RotatePoint(const Mat3& m, const Vector3& v) {
            return {
                m.m[0][0] * v.x + m.m[1][0] * v.y + m.m[2][0] * v.z,
                m.m[0][1] * v.x + m.m[1][1] * v.y + m.m[2][1] * v.z,
                m.m[0][2] * v.x + m.m[1][2] * v.y + m.m[2][2] * v.z
            };
        }

        static Vector3 TransformPoint(const Mat3& rot, const float scale[3], const float pos[3], const Vector3& local) {
            const Vector3 scaled{ local.x * scale[0], local.y * scale[1], local.z * scale[2] };
            const Vector3 rotated = RotatePoint(rot, scaled);
            return { rotated.x + pos[0], rotated.y + pos[1], rotated.z + pos[2] };
        }

        static bool Finite(const Vector3& p) {
            return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
        }

        static bool PushTriangle(std::vector<RuntimeTriangle>& out, const Vector3& a, const Vector3& b, const Vector3& c, const SurfaceInfo& surface) {
            if (!Finite(a) || !Finite(b) || !Finite(c)) {
                return false;
            }

            const Vector3 e1{ b.x - a.x, b.y - a.y, b.z - a.z };
            const Vector3 e2{ c.x - a.x, c.y - a.y, c.z - a.z };
            const Vector3 cross{
                e1.y * e2.z - e1.z * e2.y,
                e1.z * e2.x - e1.x * e2.z,
                e1.x * e2.y - e1.y * e2.x
            };
            const float area2 = cross.x * cross.x + cross.y * cross.y + cross.z * cross.z;
            if (!std::isfinite(area2) || area2 < 1e-8f) {
                return false;
            }

            RuntimeTriangle t{};
            t.v0 = a;
            t.v1 = b;
            t.v2 = c;
            t.surface = surface;
            out.push_back(t);
            return true;
        }

        static bool ExtractMesh(
            const Memory& mem,
            std::uintptr_t bvh_ptr,
            std::uintptr_t vert_ptr,
            std::uintptr_t tri_ptr,
            std::uint32_t node_count,
            const Mat3& rot,
            const float scale[3],
            const float pos[3],
            std::uintptr_t mat_arr_ptr,
            std::int32_t mat_count,
            const std::vector<GlobalSurfaceEntry>& global_table,
            const SurfaceInfo& default_surface,
            std::vector<RuntimeTriangle>& out
        ) {
            if (!bvh_ptr || !vert_ptr || !tri_ptr || node_count == 0 || node_count > 0x1000000u) {
                return false;
            }

            std::vector<std::uint8_t> bvh_buf{};
            bvh_buf.resize(static_cast<std::size_t>(node_count) * k_inner_node_size);
            if (!ReadRaw(mem, bvh_ptr, bvh_buf.data(), bvh_buf.size())) {
                return false;
            }

            std::uint32_t min_tri = UINT32_MAX;
            std::uint32_t max_tri = 0;
            std::vector<std::pair<std::uint32_t, std::uint32_t>> ranges{};
            std::vector<std::uint32_t> stack{};
            stack.reserve(256);

            std::uint32_t cursor = 0;
            while (true) {
                if (cursor >= node_count) {
                    if (stack.empty()) {
                        break;
                    }
                    cursor = stack.back();
                    stack.pop_back();
                    continue;
                }

                const auto* node = reinterpret_cast<const InnerNode*>(
                    bvh_buf.data() + static_cast<std::size_t>(cursor) * k_inner_node_size
                );
                const std::uint32_t type = node->Type();
                const std::uint32_t payload = node->Payload();

                if (type == 3u) {
                    if (payload > 0 && payload < 0x1000000u) {
                        ranges.push_back({ node->packed1, payload });
                        min_tri = (std::min)(min_tri, node->packed1);
                        max_tri = (std::max)(max_tri, node->packed1 + payload);
                    }

                    if (stack.empty()) {
                        break;
                    }
                    cursor = stack.back();
                    stack.pop_back();
                } else {
                    if (payload == 0u) {
                        if (stack.empty()) {
                            break;
                        }
                        cursor = stack.back();
                        stack.pop_back();
                        continue;
                    }

                    if (cursor + payload < node_count) {
                        stack.push_back(cursor + payload);
                    }
                    ++cursor;
                }
            }

            if (ranges.empty() || max_tri <= min_tri) {
                return false;
            }

            const std::uint32_t total_tris = max_tri - min_tri;
            if (total_tris == 0 || total_tris > 0x1000000u) {
                return false;
            }

            std::vector<std::int32_t> indices{};
            indices.resize(static_cast<std::size_t>(total_tris) * 3u);
            if (!ReadRaw(
                mem,
                tri_ptr + static_cast<std::uintptr_t>(min_tri) * 12u,
                indices.data(),
                indices.size() * sizeof(std::int32_t)
            )) {
                return false;
            }

            std::int32_t max_vert = -1;
            for (const std::int32_t idx : indices) {
                max_vert = (std::max)(max_vert, idx);
            }
            if (max_vert < 0 || max_vert > 0x1000000) {
                return false;
            }

            const std::uint32_t vert_count = static_cast<std::uint32_t>(max_vert + 1);
            std::vector<float> vertices{};
            vertices.resize(static_cast<std::size_t>(vert_count) * 3u);
            if (!ReadRaw(mem, vert_ptr, vertices.data(), vertices.size() * sizeof(float))) {
                return false;
            }

            const bool has_materials = mat_arr_ptr > 0x10000 && mat_count > 0;
            std::vector<std::uint8_t> materials;

            if (has_materials) {
                materials.resize(total_tris);
                if (!ReadRaw(mem, mat_arr_ptr + static_cast<std::uintptr_t>(min_tri), materials.data(), total_tris)) {
                    materials.clear();
                }
            }

            const auto global_count = static_cast<int>(global_table.size());
            const std::size_t before = out.size();
            for (const auto& r : ranges) {
                const std::uint32_t start = r.first;
                const std::uint32_t count = r.second;
                for (std::uint32_t i = 0; i < count; ++i) {
                    const std::uint32_t local_idx = start - min_tri + i;
                    if (local_idx >= total_tris) {
                        continue;
                    }

                    SurfaceInfo surf = default_surface;
                    if (!materials.empty() && local_idx < materials.size()) {
                        const auto gi = materials[local_idx];
                        if (gi < global_count) {
                            const auto& gs = global_table[gi];
                            surf.penetration = gs.penetration_mod;
                            surf.surface_type = gs.surface_type;
                            surf.global_index = gi;
                        }
                    }

                    const std::size_t base = static_cast<std::size_t>(local_idx) * 3u;
                    const std::int32_t i0 = indices[base + 0];
                    const std::int32_t i1 = indices[base + 1];
                    const std::int32_t i2 = indices[base + 2];
                    if (i0 < 0 || i1 < 0 || i2 < 0) {
                        continue;
                    }
                    if (static_cast<std::uint32_t>(i0) >= vert_count
                        || static_cast<std::uint32_t>(i1) >= vert_count
                        || static_cast<std::uint32_t>(i2) >= vert_count) {
                        continue;
                    }

                    auto xf = [&](std::int32_t vi) -> Vector3 {
                        const std::size_t vbase = static_cast<std::size_t>(vi) * 3u;
                        Vector3 local{};
                        local.x = vertices[vbase + 0];
                        local.y = vertices[vbase + 1];
                        local.z = vertices[vbase + 2];
                        return TransformPoint(rot, scale, pos, local);
                    };

                    const Vector3 a = xf(i0);
                    const Vector3 b = xf(i1);
                    const Vector3 c = xf(i2);
                    (void)PushTriangle(out, a, b, c, surf);
                }
            }

            return out.size() > before;
        }

        static bool ExtractHull(
            const Memory& mem,
            std::uintptr_t hull_data,
            float uniform_scale,
            const SurfaceInfo& surface,
            std::vector<RuntimeTriangle>& out
        ) {
            if (!hull_data) {
                return false;
            }

            std::array<std::uint8_t, 0x100> hd{};
            if (!ReadRaw(mem, hull_data, hd.data(), hd.size())) {
                return false;
            }

            const auto vert_count = *reinterpret_cast<const std::int32_t*>(hd.data() + 0x88);
            const auto vert_ptr = *reinterpret_cast<const std::uintptr_t*>(hd.data() + 0x90);
            const auto hedge_count = *reinterpret_cast<const std::int32_t*>(hd.data() + 0xA0);
            const auto hedge_ptr = *reinterpret_cast<const std::uintptr_t*>(hd.data() + 0xA8);
            const auto face_count = *reinterpret_cast<const std::int32_t*>(hd.data() + 0xB8);
            const auto face_ptr = *reinterpret_cast<const std::uintptr_t*>(hd.data() + 0xC0);

            if (vert_count <= 0 || vert_count > 0xFFFF
                || hedge_count <= 0 || hedge_count > 0xFFFF
                || face_count <= 0 || face_count > 0xFFFF
                || !vert_ptr || !hedge_ptr || !face_ptr) {
                return false;
            }

            std::vector<float> verts{};
            verts.resize(static_cast<std::size_t>(vert_count) * 3u);
            if (!ReadRaw(mem, vert_ptr, verts.data(), verts.size() * sizeof(float))) {
                return false;
            }

            std::vector<Hedge> hedges{};
            hedges.resize(static_cast<std::size_t>(hedge_count));
            if (!ReadRaw(mem, hedge_ptr, hedges.data(), hedges.size() * sizeof(Hedge))) {
                return false;
            }

            std::vector<std::uint8_t> faces{};
            faces.resize(static_cast<std::size_t>(face_count));
            if (!ReadRaw(mem, face_ptr, faces.data(), faces.size())) {
                return false;
            }

            const std::size_t before = out.size();
            for (int fi = 0; fi < face_count; ++fi) {
                const std::uint8_t start_he = faces[static_cast<std::size_t>(fi)];
                if (start_he >= static_cast<std::uint8_t>(hedge_count)) {
                    continue;
                }

                std::vector<int> face_verts{};
                face_verts.reserve(8);

                std::uint8_t he = start_he;
                int safety = 0;
                do {
                    if (he >= static_cast<std::uint8_t>(hedge_count)) {
                        break;
                    }
                    face_verts.push_back(static_cast<int>(hedges[he].vert));
                    he = hedges[he].next;
                } while (he != start_he && ++safety < 64);

                if (face_verts.size() < 3) {
                    continue;
                }

                auto vert = [&](int vi) -> Vector3 {
                    if (vi < 0 || vi >= vert_count) {
                        return {};
                    }
                    const std::size_t base = static_cast<std::size_t>(vi) * 3u;
                    return {
                        verts[base + 0] * uniform_scale,
                        verts[base + 1] * uniform_scale,
                        verts[base + 2] * uniform_scale
                    };
                };

                const Vector3 v0 = vert(face_verts[0]);
                for (std::size_t i = 1; i + 1 < face_verts.size(); ++i) {
                    const Vector3 v1 = vert(face_verts[i]);
                    const Vector3 v2 = vert(face_verts[i + 1]);
                    (void)PushTriangle(out, v0, v1, v2, surface);
                }
            }

            return out.size() > before;
        }

        static void ProcessShape(
            const Memory& mem,
            std::uintptr_t shape_body,
            std::uintptr_t hull_vtable,
            std::uintptr_t mesh_vtable,
            const std::vector<GlobalSurfaceEntry>& global_table,
            std::vector<RuntimeTriangle>& out
        ) {
            if (!shape_body) {
                return;
            }

            const std::uintptr_t vtable = mem.Read<std::uintptr_t>(shape_body);
            if (vtable == hull_vtable) {
                const std::uintptr_t hull_data = mem.Read<std::uintptr_t>(shape_body + 0xB8);
                if (hull_data > 0x10000 && hull_data < 0x7FFFFFFFFFFFULL) {
                    float scale = mem.Read<float>(shape_body + 0xB0);
                    if (!std::isfinite(scale) || scale <= 0.0f) {
                        scale = 1.0f;
                    }

                    SurfaceInfo hull_surface{};
                    hull_surface.penetration = mem.Read<float>(shape_body + 0x28);

                    (void)ExtractHull(mem, hull_data, scale, hull_surface, out);
                }
                return;
            }

            if (vtable != mesh_vtable) {
                return;
            }

            const std::uintptr_t mesh_data = mem.Read<std::uintptr_t>(shape_body + 0xC0);
            if (!mesh_data) {
                return;
            }

            SurfaceInfo default_surface{};
            default_surface.penetration = mem.Read<float>(shape_body + 0x28);

            const float default_damage = mem.Read<float>(shape_body + 0x2C);
            if (default_damage < 0.0f) {
                return;
            }

            std::array<std::uint8_t, 0xA0> md{};
            if (!ReadRaw(mem, mesh_data, md.data(), md.size())) {
                return;
            }

            const std::int32_t mat_count = *reinterpret_cast<const std::int32_t*>(md.data() + 0x90);
            const std::uintptr_t mat_arr_ptr = *reinterpret_cast<const std::uintptr_t*>(md.data() + 0x98);

            float scale[3]{};
            if (!ReadRaw(mem, shape_body + 0xB0, scale, sizeof(scale))) {
                return;
            }
            if ((scale[0] == 0.0f && scale[1] == 0.0f && scale[2] == 0.0f)
                || !std::isfinite(scale[0]) || !std::isfinite(scale[1]) || !std::isfinite(scale[2])) {
                return;
            }

            float world_pos[3]{};
            if (!ReadRaw(mem, shape_body + 0x100, world_pos, sizeof(world_pos))) {
                return;
            }

            Quat q{};
            if (!ReadRaw(mem, shape_body + 0x130, &q, sizeof(q))) {
                return;
            }
            const float q_len_sq = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
            if (!std::isfinite(q_len_sq) || q_len_sq < 0.5f || q_len_sq > 1.5f) {
                q = { 0.0f, 0.0f, 0.0f, 1.0f };
            }

            const Mat3 rot = QuatToMatrix(q);
            const std::uintptr_t bvh_ptr = *reinterpret_cast<const std::uintptr_t*>(md.data() + 0x20);
            const std::uintptr_t vert_ptr = *reinterpret_cast<const std::uintptr_t*>(md.data() + 0x38);
            const std::uintptr_t tri_ptr = *reinterpret_cast<const std::uintptr_t*>(md.data() + 0x50);

            std::uint32_t node_count = 0;
            const std::int32_t cands[] = {
                *reinterpret_cast<const std::int32_t*>(md.data() + 0x28),
                *reinterpret_cast<const std::int32_t*>(md.data() + 0x30),
                *reinterpret_cast<const std::int32_t*>(md.data() + 0x48),
                *reinterpret_cast<const std::int32_t*>(md.data() + 0x58)
            };
            for (const int c : cands) {
                if (c > 0 && c < 0x1000000) {
                    node_count = static_cast<std::uint32_t>(c);
                    break;
                }
            }

            if (node_count > 0) {
                (void)ExtractMesh(mem, bvh_ptr, vert_ptr, tri_ptr, node_count, rot, scale, world_pos, mat_arr_ptr, mat_count, global_table, default_surface, out);
            }
        }
    } // namespace detail

    inline bool ParseFromCatalystLikeVphys(Memory& mem, std::uintptr_t client_module, std::vector<RuntimeTriangle>& out) {
        out.clear();

        if (!client_module) {
            client_module = mem.GetModuleAddress("client.dll");
        }
        if (!client_module) {
            return false;
        }

        const std::uintptr_t trace_call = mem.Scan(
            "client.dll",
            "E8 ? ? ? ? C7 87 ? ? ? ? ? ? ? ? 48 8D 54 24 ? 48 8B CF"
        );
        if (!trace_call) {
            return false;
        }

        const std::uintptr_t vphys2_world_global = mem.Read<std::uintptr_t>(detail::ResolveRip(mem, trace_call - 0x1A));
        const std::uintptr_t vphys2_world = mem.Read<std::uintptr_t>(vphys2_world_global);
        if (!vphys2_world) {
            return false;
        }

        const std::uintptr_t get_surface_fn = mem.Scan("client.dll", "48 63 41 ? 48 8B 0D");
        const std::uintptr_t surface_manager = get_surface_fn ? mem.Read<std::uintptr_t>(detail::ResolveRip(mem, get_surface_fn + 4)) : 0;

        std::vector<GlobalSurfaceEntry> global_table;
        if (surface_manager) {
            const std::uintptr_t array_base = mem.Read<std::uintptr_t>(surface_manager + 40);
            if (array_base) {
                std::int32_t surface_count = 0;
                for (const auto off : { 32, 36, 24, 28, 48 }) {
                    const auto candidate = mem.Read<std::int32_t>(surface_manager + off);
                    if (candidate > 0 && candidate < 100000) {
                        surface_count = candidate;
                        break;
                    }
                }

                if (surface_count <= 0) {
                    for (int i = 0; i < 1024; ++i) {
                        GlobalSurfaceEntry sd{};
                        if (!detail::ReadRaw(mem, array_base + static_cast<std::size_t>(i) * 32, &sd, sizeof(sd))) break;
                        if (sd.penetration_mod == 0.0f && sd.surface_type == 0 && sd.unk_00 == 0.0f) {
                            if (surface_count > 0 && i - surface_count > 8) break;
                            continue;
                        }
                        surface_count = i + 1;
                    }
                }

                if (surface_count > 0) {
                    global_table.resize(surface_count);
                    detail::ReadRaw(mem, array_base, global_table.data(), global_table.size() * sizeof(GlobalSurfaceEntry));
                }
            }
        }

        const std::uintptr_t inner_world = mem.Read<std::uintptr_t>(vphys2_world + 0x30);
        if (!inner_world) {
            return false;
        }

        const std::uintptr_t body_array = mem.Read<std::uintptr_t>(inner_world + 0x110);
        if (!body_array) {
            return false;
        }

        const std::int32_t body_count = mem.Read<std::int32_t>(body_array + 0x268);
        if (body_count <= 0 || body_count > 16384) { // Safety: reasonable limit for bodies
            return false;
        }

        const std::uintptr_t vphysics_module = mem.GetModuleAddress("vphysics2.dll");
        if (!vphysics_module) {
            return false;
        }

        const std::uintptr_t hull_vtable = detail::FindVtable(mem, vphysics_module, "CRnHullShape");
        const std::uintptr_t mesh_vtable = detail::FindVtable(mem, vphysics_module, "CRnMeshShape");
        if (!hull_vtable || !mesh_vtable) {
            return false;
        }

        out.reserve(131072); // Reasonable starting reserve

        for (std::int32_t body_idx = 0; body_idx < body_count; ++body_idx) {
            const std::uintptr_t body = body_array + static_cast<std::uintptr_t>(body_idx) * 88u;
            const std::int32_t bvh_root = mem.Read<std::int32_t>(body);
            const std::uintptr_t bvh_nodes_ptr = mem.Read<std::uintptr_t>(body + 0x18);
            if (!bvh_nodes_ptr) {
                continue;
            }

            const std::uint32_t body_type = mem.Read<std::uint32_t>(body + 0x40);
            if (body_type != 2u) {
                continue;
            }

            if (bvh_root >= 0) {
                const std::uint32_t count_a = static_cast<std::uint32_t>(bvh_root + 1);
                const std::uint32_t count_b = static_cast<std::uint32_t>(mem.Read<std::int32_t>(body + 0x08));
                const std::uint32_t count_c = static_cast<std::uint32_t>(mem.Read<std::int32_t>(body + 0x10));
                const std::uint32_t outer_count = (std::max)(count_a, (std::max)(count_b, count_c));
                
                if (outer_count == 0 || outer_count > 0x40000u) { // Safety: limit nodes per body
                    continue;
                }

                std::vector<std::uint8_t> outer_buf{};
                outer_buf.resize(static_cast<std::size_t>(outer_count) * detail::k_outer_node_size);
                if (!detail::ReadRaw(mem, bvh_nodes_ptr, outer_buf.data(), outer_buf.size())) {
                    continue;
                }

                std::vector<std::uintptr_t> leaves{};
                leaves.reserve(256);
                std::vector<std::int32_t> stack{};
                stack.reserve(128);
                stack.push_back(bvh_root);

                while (!stack.empty()) {
                    const std::int32_t idx = stack.back();
                    stack.pop_back();
                    if (idx < 0 || static_cast<std::uint32_t>(idx) >= outer_count) {
                        continue;
                    }

                    const std::uint8_t* node = outer_buf.data() + static_cast<std::size_t>(idx) * detail::k_outer_node_size;
                    const std::int32_t left = *reinterpret_cast<const std::int32_t*>(node + 12);

                    if (left == -1) {
                        const std::uintptr_t shape_ptr = *reinterpret_cast<const std::uintptr_t*>(node + 0x28);
                        if (shape_ptr) {
                            leaves.push_back(shape_ptr);
                        }
                    } else {
                        const std::int32_t right = *reinterpret_cast<const std::int32_t*>(node + 28);
                        if (left >= 0) {
                            stack.push_back(left);
                        }
                        if (right >= 0) {
                            stack.push_back(right);
                        }
                    }
                }

                std::unordered_set<std::uintptr_t> seen{};
                seen.reserve(leaves.size() * 2u);
                for (const std::uintptr_t shape : leaves) {
                    if (!shape || seen.find(shape) != seen.end()) {
                        continue;
                    }
                    seen.insert(shape);
                    detail::ProcessShape(mem, shape, hull_vtable, mesh_vtable, global_table, out);
                }
            } else {
                const std::uintptr_t shape = mem.Read<uintptr_t>(body + 0x28);
                if (shape) {
                    detail::ProcessShape(mem, shape, hull_vtable, mesh_vtable, global_table, out);
                }
            }
        }

        return !out.empty();
    }
}
