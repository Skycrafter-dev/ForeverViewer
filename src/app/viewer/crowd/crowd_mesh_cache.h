#pragma once

#include "app/viewer/crowd/crowd_mesh.h"

#include <cstddef>
#include <cstring>
#include <utility>

namespace foreverviewer::crowd {

inline constexpr std::uint32_t CrowdMeshCacheVersion = 2u;

// Identical vertices are not enough: grouping, coverage and culling all
// affect the baked geometry and its ray classes.
inline std::uint64_t CrowdMeshShape(const std::vector<CrowdPartSource> &parts) {
    std::uint64_t shape = 1469598103934665603ull;
    const auto mix = [&](const void *data, std::size_t bytes) {
        const auto *b = static_cast<const unsigned char *>(data);
        for (std::size_t i = 0u; i < bytes; ++i) shape = (shape ^ b[i]) * 1099511628211ull;
    };
    for (const CrowdPartSource &part : parts) {
        const auto vertices = static_cast<std::uint64_t>(part.vertices.size());
        const auto indices = static_cast<std::uint64_t>(part.indices.size());
        const auto cull = static_cast<std::uint8_t>(part.cullBack);
        mix(&vertices, sizeof vertices);
        mix(part.vertices.data(), part.vertices.size() * sizeof(part.vertices[0]));
        mix(&indices, sizeof indices);
        mix(part.indices.data(), part.indices.size() * sizeof(part.indices[0]));
        mix(&cull, sizeof cull);
        mix(&part.environment, sizeof part.environment);
        mix(&part.group, sizeof part.group);
    }
    return shape;
}

namespace mesh_cache_detail {
// A made car as bytes (the program cache keeps it between launches).
struct Bytes {
    std::vector<std::uint8_t> out;
    template <class T> void Plain(const T &v) {
        out.insert(out.end(), reinterpret_cast<const std::uint8_t *>(&v), reinterpret_cast<const std::uint8_t *>(&v) + sizeof v);
    }
    template <class T> void Vector(const std::vector<T> &v) {
        Plain(static_cast<std::uint64_t>(v.size()));
        if (v.empty()) return;
        out.insert(out.end(), reinterpret_cast<const std::uint8_t *>(v.data()), reinterpret_cast<const std::uint8_t *>(v.data() + v.size()));
    }
};
struct Reader {
    const std::vector<std::uint8_t> &in;
    std::size_t at = 0;
    bool ok = true;
    template <class T> void Plain(T &v) {
        if (!ok || sizeof v > in.size() - at) { ok = false; return; }
        std::memcpy(&v, in.data() + at, sizeof v);
        at += sizeof v;
    }
    template <class T> void Vector(std::vector<T> &v) {
        std::uint64_t n = 0;
        Plain(n);
        if (!ok || n > (in.size() - at) / sizeof(T)) { ok = false; return; }
        v.resize(n);
        if (n != 0u) std::memcpy(v.data(), in.data() + at, n * sizeof(T));
        at += n * sizeof(T);
    }
};
template <class IO, class M> void CrowdMeshFields(IO &io, M &m) {
    io.Plain(m.levels);
    io.Plain(m.levelError);
    io.Plain(m.levelTriangles);
    io.Vector(m.words);
    io.Plain(m.clusterWord);
    io.Plain(m.levelWord);
    io.Plain(m.partWord);
    io.Plain(m.clusterCount);
    io.Plain(m.levelSpan);
    io.Vector(m.drawIndices);
    for (int i = 0; i < 3; ++i) {
        io.Plain(m.boxCenter[i]);
        io.Plain(m.boxHalf[i]);
    }
    io.Vector(m.positions);
    io.Vector(m.rayTriangles);
    io.Vector(m.rayTriangleClusters);
}
}  // namespace mesh_cache_detail

// Only the raw made mesh: the caster sample blocks are appended later
// per crowd, after either a fresh build or a cache hit.
inline std::vector<std::uint8_t> SaveCrowdMesh(const CrowdMesh &m) {
    mesh_cache_detail::Bytes b;
    b.Plain(CrowdMeshCacheVersion);
    mesh_cache_detail::CrowdMeshFields(b, m);
    b.Plain(static_cast<std::uint64_t>(m.parts.size()));
    for (const auto &p : m.parts) {
        b.Plain(p.firstVertex); b.Plain(p.vertexCount); b.Plain(p.firstCommand); b.Plain(p.commands);
        b.Plain(static_cast<std::uint8_t>(p.cullBack)); b.Plain(p.environment); b.Plain(p.group);
    }
    b.Plain(static_cast<std::uint64_t>(m.rayClasses.size()));
    for (const auto &c : m.rayClasses) {
        b.Plain(static_cast<std::uint8_t>(c.cullBack)); b.Plain(c.environment); b.Plain(c.first); b.Plain(c.count);
        b.Plain(static_cast<std::uint8_t>(c.boxes));
        b.Plain(c.animatedPart); b.Vector(c.parts);
    }
    b.Plain(static_cast<std::uint64_t>(m.casterLevels.size()));
    for (const auto &l : m.casterLevels) {
        b.Plain(l.error); b.Plain(l.triangles); b.Plain(static_cast<std::uint8_t>(l.shading)); b.Vector(l.ranges);
    }
    return std::move(b.out);
}
inline bool LoadCrowdMesh(const std::vector<std::uint8_t> &bytes, CrowdMesh &out) {
    mesh_cache_detail::Reader r{bytes};
    std::uint32_t version = 0;
    r.Plain(version);
    if (version != CrowdMeshCacheVersion) return false;
    CrowdMesh m;
    mesh_cache_detail::CrowdMeshFields(r, m);
    if (!r.ok || m.levels > CrowdLevels) return false;
    std::uint64_t n = 0;
    r.Plain(n);
    if (!r.ok || n > 4096) return false;
    m.parts.resize(n);
    for (auto &p : m.parts) {
        std::uint8_t cull = 0;
        r.Plain(p.firstVertex); r.Plain(p.vertexCount); r.Plain(p.firstCommand); r.Plain(p.commands);
        r.Plain(cull); r.Plain(p.environment); r.Plain(p.group);
        p.cullBack = cull != 0;
    }
    r.Plain(n);
    if (!r.ok || n > 4096) return false;
    m.rayClasses.resize(n);
    for (auto &c : m.rayClasses) {
        std::uint8_t cull = 0, boxes = 0;
        r.Plain(cull); r.Plain(c.environment); r.Plain(c.first); r.Plain(c.count); r.Plain(boxes);
        r.Plain(c.animatedPart); r.Vector(c.parts);
        if (!r.ok || c.animatedPart < -1 ||
            (c.animatedPart >= 0 && static_cast<std::size_t>(c.animatedPart) >= m.parts.size())) return false;
        for (const std::uint32_t part : c.parts)
            if (part >= m.parts.size()) return false;
        c.cullBack = cull != 0;
        c.boxes = boxes != 0;
    }
    r.Plain(n);
    if (!r.ok || n > 64) return false;
    m.casterLevels.resize(n);
    for (auto &l : m.casterLevels) {
        std::uint8_t shading = 0;
        r.Plain(l.error); r.Plain(l.triangles); r.Plain(shading); r.Vector(l.ranges);
        l.shading = shading != 0;
    }
    if (!r.ok || r.at != bytes.size()) return false;
    out = std::move(m);
    return true;
}

}  // namespace foreverviewer::crowd
