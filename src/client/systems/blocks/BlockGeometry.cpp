#include <unordered_set>
#include <mutex>
#include <iostream>
#include "client/systems/blocks/BlockGeometry.hpp"
#include "client/systems/resources/BlockTransform.hpp"

#include "util/Json.hpp"
#include "world/level/block/BlockPalette.hpp"
#include "util/FileIo.hpp"
#include "util/ThreadPool.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iterator>
#include "util/Log.hpp"

namespace fs = std::filesystem;

namespace perlin {
    namespace {
        using block_transform::Apply;
        using block_transform::BedrockRotation;
        using block_transform::Identity;
        using block_transform::Mat3;
        using block_transform::TransformRotation;

        constexpr const char* kFaceNames[6] = {"down", "up", "north", "south", "west", "east"};
        constexpr int kFaceVerts[6][4][3] = {
            {{0, 0, 1}, {0, 0, 0}, {1, 0, 0}, {1, 0, 1}}, {{0, 1, 0}, {0, 1, 1}, {1, 1, 1}, {1, 1, 0}},
            {{1, 1, 0}, {1, 0, 0}, {0, 0, 0}, {0, 1, 0}}, {{0, 1, 1}, {0, 0, 1}, {1, 0, 1}, {1, 1, 1}},
            {{0, 1, 0}, {0, 0, 0}, {0, 0, 1}, {0, 1, 1}}, {{1, 1, 1}, {1, 0, 1}, {1, 0, 0}, {1, 1, 0}}};
        constexpr float kDirVec[6][3] = {{0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}, {-1, 0, 0}, {1, 0, 0}};

        int NearestDir(const float n[3]) {
            int best = 1;
            float bd = -1e9f;
            for (int d = 0; d < 6; d++) {
                const float dot = n[0] * kDirVec[d][0] + n[1] * kDirVec[d][1] + n[2] * kDirVec[d][2];
                if (dot > bd + 1e-6f) {
                    bd = dot;
                    best = d;
                }
            }
            return best;
        }

        void ReadVec(const json::View v, float* out, int n) {
            for (int i = 0; i < n; i++)
                if (v[static_cast<size_t>(i)].isNumber())
                    out[i] = v[static_cast<size_t>(i)].real();
        }

        // The X axis of a model file runs west, the one of the world runs east.
        void ReadModelPoint(const json::View v, float* out) {
            ReadVec(v, out, 3);
            out[0] = -out[0];
        }

        using States = StateList;

        bool EvalAtom(std::string atom, const States& states) {
            auto trim = [](std::string s) {
                while (!s.empty() && (s.front() == ' ' || s.front() == '(' || s.front() == '\t'))
                    s.erase(s.begin());
                while (!s.empty() && (s.back() == ' ' || s.back() == ')' || s.back() == '\t'))
                    s.pop_back();
                return s;
            };
            atom = trim(atom);
            if (atom == "true" || atom == "1")
                return true;
            if (atom == "false" || atom == "0")
                return false;
            size_t fn = atom.find("block_property(");
            size_t skip = 15;
            if (fn == std::string::npos) {
                fn = atom.find("block_state(");
                skip = 12;
            }
            if (fn == std::string::npos)
                return false;
            const size_t q0 = atom.find_first_of("'\"", fn + skip);
            if (q0 == std::string::npos)
                return false;
            const size_t q1 = atom.find(atom[q0], q0 + 1);
            if (q1 == std::string::npos)
                return false;
            const std::string name = atom.substr(q0 + 1, q1 - q0 - 1);
            const size_t close = atom.find(')', q1);
            std::string rest = close == std::string::npos ? "" : trim(atom.substr(close + 1));

            const StateValue* sv = nullptr;
            for (const auto& [k, v] : states)
                if (k == name || k == "minecraft:" + name || "minecraft:" + k == name)
                    sv = &v;
            if (!sv)
                return false;
            if (rest.empty())
                return StateNumber(*sv).value_or(PlainStateText(*sv).empty() ? 0 : 1) != 0;
            std::string op;
            for (const char* o : {"==", "!=", ">=", "<=", ">", "<"})
                if (rest.starts_with(o)) {
                    op = o;
                    break;
                }
            if (op.empty())
                return false;
            std::string rhs = trim(rest.substr(op.size()));
            int cmp;
            if (!rhs.empty() && (rhs[0] == '\'' || rhs[0] == '"')) {
                rhs = rhs.substr(1, rhs.size() >= 2 ? rhs.size() - 2 : 0);
                const std::string have = PlainStateText(*sv);
                cmp = have.compare(rhs);
            } else {
                double want = rhs == "true" ? 1 : (rhs == "false" ? 0 : std::atof(rhs.c_str()));
                const double have = StateNumber(*sv).value_or(PlainStateText(*sv).empty() ? 0 : 1);
                cmp = have < want ? -1 : (have > want ? 1 : 0);
            }
            if (op == "==")
                return cmp == 0;
            if (op == "!=")
                return cmp != 0;
            if (op == ">=")
                return cmp >= 0;
            if (op == "<=")
                return cmp <= 0;
            if (op == ">")
                return cmp > 0;
            return cmp < 0;
        }

        bool EvalCondition(const std::string& cond, const States& states) {
            size_t pos = 0;
            while (pos <= cond.size()) {
                size_t or_ = cond.find("||", pos);
                const std::string term =
                    cond.substr(pos, or_ == std::string::npos ? std::string::npos : or_ - pos);
                bool all = true;
                size_t p = 0;
                while (p <= term.size()) {
                    size_t and_ = term.find("&&", p);
                    const std::string atom =
                        term.substr(p, and_ == std::string::npos ? std::string::npos : and_ - p);
                    if (!EvalAtom(atom, states)) {
                        all = false;
                        break;
                    }
                    if (and_ == std::string::npos)
                        break;
                    p = and_ + 2;
                }
                if (all)
                    return true;
                if (or_ == std::string::npos)
                    break;
                pos = or_ + 2;
            }
            return false;
        }
    }

    void BlockGeometry::ReadPolyMesh(const json::View mesh, Bone& bone) {
        const json::View positions = mesh["positions"], uvs = mesh["uvs"], polys = mesh["polys"];
        if (!positions.isArray())
            return;
        bone.polyNormalized = mesh["normalized_uvs"].boolean(false);
        const auto corner = [&](Bone::Poly& poly, int k, size_t pi, size_t ui) {
            if (pi < positions.size())
                ReadModelPoint(positions[pi], poly.pos[k]);
            if (uvs.isArray() && ui < uvs.size())
                ReadVec(uvs[ui], poly.uv[k], 2);
        };
        const auto finish = [&](Bone::Poly& poly, int count) {
            if (count < 3)
                return;
            // A mirrored face shows its back until its corners run the other way round.
            std::reverse(poly.pos, poly.pos + count);
            std::reverse(poly.uv, poly.uv + count);
            for (int k = count; k < 4; k++) {
                std::copy_n(poly.pos[count - 1], 3, poly.pos[k]);
                std::copy_n(poly.uv[count - 1], 2, poly.uv[k]);
            }
            bone.polys.push_back(poly);
        };
        if (polys.isArray()) {
            for (const json::View p : polys.items()) {
                Bone::Poly poly;
                int count = 0;
                for (const json::View c : p.items()) {
                    if (count == 4 || !c.isArray() || c.size() < 3)
                        break;
                    corner(poly, count++, static_cast<size_t>(c[0].integer(-1)),
                           static_cast<size_t>(c[2].integer(-1)));
                }
                finish(poly, count);
            }
        } else if (polys.isString()) {
            const size_t group = polys.str() == "quad_list" ? 4 : polys.str() == "tri_list" ? 3 : 0;
            for (size_t i = 0; group && i + group <= positions.size(); i += group) {
                Bone::Poly poly;
                for (size_t k = 0; k < group; k++)
                    corner(poly, static_cast<int>(k), i + k, i + k);
                finish(poly, static_cast<int>(group));
            }
        }
    }

    void BlockGeometry::ReadModelFile(const std::string& text,
                                      std::vector<std::pair<std::string, Geometry>>& out) {
        {
            const auto doc = json::Document::Parse(text, true);
            if (!doc)
                return;
            const json::View root = doc->root();
            auto addGeometry = [&](const std::string& id, const json::View g, bool legacy) {
                Geometry geo;
                const json::View desc = legacy ? g : g["description"];
                geo.tw = desc["texture_width"].real(desc["texturewidth"].real(16));
                geo.th = desc["texture_height"].real(desc["textureheight"].real(16));
                for (const json::View b : g["bones"].items()) {
                    Bone bone;
                    bone.name = b["name"].str();
                    bone.parent = b["parent"].str();
                    ReadModelPoint(b["pivot"], bone.pivot);
                    ReadVec(b["rotation"], bone.rot, 3);
                    for (const json::View c : b["cubes"].items()) {
                        Cube cube;
                        ReadVec(c["origin"], cube.origin, 3);
                        ReadVec(c["size"], cube.size, 3);
                        cube.origin[0] = -cube.origin[0] - cube.size[0];

                        if (c["pivot"].isArray())
                            ReadModelPoint(c["pivot"], cube.pivot);
                        else
                            for (int a = 0; a < 3; a++)
                                cube.pivot[a] = cube.origin[a] + cube.size[a] * 0.5f;
                        ReadVec(c["rotation"], cube.rot, 3);
                        cube.inflate = c["inflate"].real(b["inflate"].real(0));
                        cube.mirror = c["mirror"].boolean(b["mirror"].boolean(false));
                        const json::View uv = c["uv"];
                        if (uv.isArray()) {
                            cube.boxUv = true;
                            ReadVec(uv, cube.uvBox, 2);
                        } else if (uv.isObject()) {
                            for (int f = 0; f < 6; f++) {
                                const json::View fv = uv[kFaceNames[f]];
                                if (!fv.isObject())
                                    continue;
                                cube.faces[f].has = true;
                                ReadVec(fv["uv"], cube.faces[f].uv, 2);
                                ReadVec(fv["uv_size"], cube.faces[f].size, 2);
                                cube.faces[f].rotation =
                                    ((static_cast<int>(std::lround(fv["uv_rotation"].real(0) / 90.0f)) % 4) +
                                     4) %
                                    4;
                                cube.faces[f].mat = fv["material_instance"].str();
                                // These two start at the south-east or north-east corner and run back.
                                if (f < 2)
                                    for (int a = 0; a < 2; a++) {
                                        cube.faces[f].uv[a] += cube.faces[f].size[a];
                                        cube.faces[f].size[a] = -cube.faces[f].size[a];
                                    }
                            }
                        }
                        bone.cubes.push_back(cube);
                    }
                    if (const json::View mesh = b["poly_mesh"]; mesh.isObject())
                        ReadPolyMesh(mesh, bone);
                    geo.bones.push_back(std::move(bone));
                }
                out.emplace_back(id, std::move(geo));
            };
            if (root["minecraft:geometry"].isArray()) {
                for (const json::View g : root["minecraft:geometry"].items()) {
                    std::string id = g["description"]["identifier"].str();
                    if (!id.empty())
                        addGeometry(id, g, false);
                }
            } else {
                for (const auto m : root.members())
                    if (m.key.starts_with("geometry."))
                        addGeometry(m.key, m.value, true);
            }
        }
    }

    BlockGeometry::Models BlockGeometry::ReadModels(const std::string& packRoot, ThreadPool& pool) {
        std::vector<fs::path> files;
        std::error_code ec;
        for (fs::recursive_directory_iterator it(packRoot + "/models", ec), end; !ec && it != end;
             it.increment(ec))
            if (std::error_code unreadable;
                it->path().extension() == ".json" && it->is_regular_file(unreadable))
                files.push_back(it->path());
        std::vector<std::vector<std::pair<std::string, Geometry>>> read(files.size());
        pool.ParallelFor(files.size(), [&](size_t i) {
            ReadModelFile(file::Read(files[i]), read[i]);
        });
        Models models;
        for (auto& part : read)
            std::ranges::move(part, std::back_inserter(models.list));
        return models;
    }

    void BlockGeometry::KeepModels(const std::string& packRoot, Models models) {
        std::unique_lock lock(mutex);
        keptModels.insert_or_assign(packRoot, std::move(models));
    }

    void BlockGeometry::AddModels(Models models) {
        for (auto& [id, geometry] : models.list)
            geometries[id] = std::move(geometry);

        {
            Geometry full;
            full.tw = 16;
            full.th = 16;
            Bone bone;
            bone.name = "body";
            Cube cube;
            cube.origin[0] = -8;
            cube.origin[1] = 0;
            cube.origin[2] = -8;
            cube.size[0] = 16;
            cube.size[1] = 16;
            cube.size[2] = 16;
            for (int f = 0; f < 6; f++) {
                cube.faces[f].has = true;
                cube.faces[f].uv[0] = 0;
                cube.faces[f].uv[1] = 0;
                cube.faces[f].size[0] = 16;
                cube.faces[f].size[1] = 16;
                cube.faces[f].mat = kFaceNames[f];
            }
            bone.cubes.push_back(std::move(cube));
            full.bones.push_back(std::move(bone));
            geometries["minecraft:geometry.full_block"] = std::move(full);
        }
    }

    static bool ParseComponentSet(const json::View comps,
                                  const std::unordered_map<std::string, std::string>& terrain,
                                  const std::string& packRoot, const BlockGeometry::FetchFn& fetch,
                                  std::string& geometryOut, bool& hasGeometry, bool& hasMaterials,
                                  std::unordered_map<std::string, int>& tiles,
                                  std::unordered_map<std::string, BlockGeometry::MaterialLighting>& lighting,
                                  std::unordered_map<std::string, BlockGeometry::MaterialTexture>& paths,
                                  bool& hasTransform, float* rot, float* trans, float* scale) {
        const json::View g = comps["minecraft:geometry"];
        if (g.isString()) {
            geometryOut = g.str();
            hasGeometry = true;
        } else if (g.isObject()) {
            geometryOut = g["identifier"].str();
            hasGeometry = !geometryOut.empty();
        }
        const json::View mi = comps["minecraft:material_instances"];
        if (mi.isObject()) {
            hasMaterials = true;

            // Servers send a table of materials whose missing settings are off. In packs they are on.
            const bool sent = mi["materials"].isObject();
            const json::View table = sent ? mi["materials"] : mi;
            for (const auto m : table.members()) {
                if (!m.value.isObject())
                    continue;
                const std::string key = m.key;
                const std::string tex = m.value["texture"].str();
                int tile = 0;
                auto it = terrain.find(tex);
                if (it != terrain.end() && (tile = fetch({it->second, tex}, packRoot)) != 0)
                    paths[key] = {it->second, tex};
                if (!tile) {

                    std::string bare = tex;
                    const size_t colon = bare.find(':');
                    if (colon != std::string::npos)
                        bare.erase(0, colon + 1);
                    tile = fetch({"textures/blocks/" + bare, tex}, packRoot);
                    if (tile)
                        paths[key] = {"textures/blocks/" + bare, tex};
                }
                tiles[key] = tile;
                auto& light = lighting[key];
                light.dimming = sent ? (m.value["packed_bools"].integer(0) & 1) != 0
                                     : m.value["face_dimming"].boolean(true);
                const auto ao = m.value["ambient_occlusion"];
                if (sent)
                    light.aoExponent = 0.0f;
                if (ao.isBool())
                    light.aoExponent = ao.boolean() ? 1.0f : 0.0f;
                else if (ao.isNumber())
                    light.aoExponent = std::max(0.0f, ao.real());
            }
            if (mi["mappings"].isObject())
                for (const auto m : mi["mappings"].members()) {
                    if (!m.value.isString())
                        continue;
                    const auto target = tiles.find(m.value.str());
                    if (target != tiles.end() && !tiles.contains(m.key)) {
                        tiles[m.key] = target->second;
                        lighting[m.key] = lighting[m.value.str()];
                        if (const auto path = paths.find(m.value.str()); path != paths.end())
                            paths[m.key] = path->second;
                    }
                }
        }
        const json::View tr = comps["minecraft:transformation"];
        if (tr.isObject()) {
            hasTransform = true;
            ReadVec(tr["rotation"], rot, 3);
            ReadVec(tr["translation"], trans, 3);
            ReadVec(tr["scale"], scale, 3);

            if (!tr["rotation"].isArray() && !tr["translation"].isArray() && !tr["scale"].isArray()) {
                auto num = [&](const char* key) -> float {
                    const json::View v = tr[key];
                    return v.isNumber() ? static_cast<float>(v.real()) : 0.0f;
                };
                auto numOr = [&](const char* key, float fallback) -> float {
                    const json::View v = tr[key];
                    return v.isNumber() ? static_cast<float>(v.real()) : fallback;
                };
                const float rx = num("RX"), ry = num("RY"), rz = num("RZ");
                const float tx = num("TX"), ty = num("TY"), tz = num("TZ");
                if (tr["RX"].isNumber() || tr["RY"].isNumber() || tr["RZ"].isNumber()) {
                    rot[0] = rx * 90.0f;
                    rot[1] = ry * 90.0f;
                    rot[2] = rz * 90.0f;
                }
                if (tr["TX"].isNumber() || tr["TY"].isNumber() || tr["TZ"].isNumber()) {
                    trans[0] = tx;
                    trans[1] = ty;
                    trans[2] = tz;
                }
                if (tr["SX"].isNumber() || tr["SY"].isNumber() || tr["SZ"].isNumber()) {
                    scale[0] = numOr("SX", 1.0f);
                    scale[1] = numOr("SY", 1.0f);
                    scale[2] = numOr("SZ", 1.0f);
                }
            }
        }
        return hasGeometry || hasMaterials || hasTransform;
    }

    void BlockGeometry::ScanPack(const std::string& packRoot, const std::string& blocksDir,
                                 const FetchFn& fetch) {
        {
            ThreadPool pool(BackgroundThreads(), true);
            AddModels(ReadModels(packRoot, pool));
        }
        if (geometries.empty())
            return;

        std::unordered_map<std::string, std::string> terrain;
        if (const auto doc =
                json::Document::Parse(file::Read(packRoot + "/textures/terrain_texture.json"), true)) {
            const json::View root = doc->root();
            const json::View data = root.contains("texture_data") ? root["texture_data"] : root;
            for (const auto m : data.members()) {
                std::string path;
                const json::View t = m.value["textures"];
                if (t.isString())
                    path = t.str();
                else if (t.isArray() && !t.empty())
                    path = t[static_cast<size_t>(0)].isString() ? t[static_cast<size_t>(0)].str()
                                                                : t[static_cast<size_t>(0)]["path"].str();
                if (!path.empty())
                    terrain[m.key] = path;
            }
        }

        std::error_code ec;
        if (!fs::exists(blocksDir, ec))
            return;
        int found = 0;
        for (const auto& entry : fs::recursive_directory_iterator(blocksDir, ec)) {
            if (!entry.is_regular_file() || entry.path().extension() != ".json")
                continue;
            const auto doc = json::Document::Parse(file::Read(entry.path()), true);
            if (!doc)
                continue;
            const json::View def = doc->root()["minecraft:block"];
            const std::string id = def["description"]["identifier"].str();
            if (id.empty())
                continue;
            Block block;
            ParseComponentSet(def["components"], terrain, packRoot, fetch, block.base.geometry,
                              block.base.hasGeometry, block.base.hasMaterials, block.base.tiles,
                              block.base.lighting, block.base.paths, block.base.hasTransform, block.base.rot,
                              block.base.trans, block.base.scale);
            bool any = block.base.hasGeometry;
            for (const json::View p : def["permutations"].items()) {
                Components c;
                if (ParseComponentSet(p["components"], terrain, packRoot, fetch, c.geometry, c.hasGeometry,
                                      c.hasMaterials, c.tiles, c.lighting, c.paths, c.hasTransform, c.rot,
                                      c.trans, c.scale)) {
                    any = any || c.hasGeometry;
                    block.perms.emplace_back(p["condition"].str(), std::move(c));
                }
            }
            if (!any)
                continue;
            block.cut = CutSheets(block, packRoot, fetch);
            blocks[id] = std::move(block);
            found++;
        }
        std::printf("[geometry] %s: %zu geometries, %d geometry blocks\n", packRoot.c_str(),
                    geometries.size(), found);
    }

    namespace {

        constexpr int kPart = 16;
        constexpr float kEdge = 1e-3f;

        // Where the parts of a sheet that a face shows start. A tile of the atlas holds one part.
        // None when the face or its parts leave the sheet.
        std::vector<int> SheetParts(float from, float to, float sheet) {
            const float lo = std::min(from, to), hi = std::max(from, to);
            const int size = static_cast<int>(sheet);
            if (lo < -kEdge || hi > sheet + kEdge)
                return {};
            // Faces inside one cell of the sheet share its tile.
            int first = static_cast<int>(std::floor(lo / kPart + kEdge)) * kPart, count = 1;
            if (hi > static_cast<float>(first + kPart) + kEdge) {
                first = static_cast<int>(std::floor(lo + kEdge));
                count = static_cast<int>(std::ceil((hi - static_cast<float>(first) - kEdge) / kPart));
            }
            first = std::min(first, size - count * kPart);
            if (first < 0)
                return {};
            std::vector<int> parts;
            for (int i = 0; i < count; i++)
                parts.push_back(first + i * kPart);
            return parts;
        }

        std::string PartKey(const std::string& mat, float tw, float th, int x, int y) {
            return mat + '|' + std::to_string(tw) + 'x' + std::to_string(th) + '|' + std::to_string(x) + ',' +
                   std::to_string(y);
        }
    }

    bool BlockGeometry::FaceUv(const Cube& cube, int face, float (&uv)[4], std::string& mat) {
        if (!cube.boxUv) {
            const auto& fc = cube.faces[face];
            if (!fc.has)
                return false;
            uv[0] = fc.uv[0];
            uv[1] = fc.uv[1];
            uv[2] = fc.uv[0] + fc.size[0];
            uv[3] = fc.uv[1] + fc.size[1];
            mat = fc.mat.empty() ? "*" : fc.mat;
            return true;
        }
        const float w = std::floor(cube.size[0]), h = std::floor(cube.size[1]), d = std::floor(cube.size[2]);
        const float u = cube.uvBox[0], v = cube.uvBox[1];
        float fu, fv, fw, fh;
        const int side = cube.mirror && face >= 4 ? 9 - face : face;
        switch (side) {
        case 1:
            fu = u + d + w;
            fv = v + d;
            fw = -w;
            fh = -d;
            break;
        case 0:
            fu = u + d + 2 * w;
            fv = v;
            fw = -w;
            fh = d;
            break;
        case 2:
            fu = u + d;
            fv = v + d;
            fw = w;
            fh = h;
            break;
        case 5:
            fu = u;
            fv = v + d;
            fw = d;
            fh = h;
            break;
        case 3:
            fu = u + d + w + d;
            fv = v + d;
            fw = w;
            fh = h;
            break;
        default:
            fu = u + d + w;
            fv = v + d;
            fw = d;
            fh = h;
            break;
        }
        uv[0] = fu;
        uv[1] = fv;
        uv[2] = fu + fw;
        uv[3] = fv + fh;
        mat = "*";
        return true;
    }

    bool BlockGeometry::CutSheets(Block& block, const std::string& root, const FetchFn& fetch) const {
        bool complete = true;
        std::vector<const Geometry*> used;
        const auto add = [&](const Components& c) {
            if (!c.hasGeometry)
                return;
            auto git = geometries.find(c.geometry);
            if (git == geometries.end() && c.geometry.starts_with("minecraft:"))
                git = geometries.find(c.geometry.substr(10));
            if (git == geometries.end())
                complete = false;
            else if (git->second.tw > 16 || git->second.th > 16)
                used.push_back(&git->second);
        };
        add(block.base);
        for (const auto& [cond, c] : block.perms)
            add(c);
        if (used.empty())
            return complete;
        const auto cut = [&](Components& c) {
            if (c.paths.empty())
                return;
            for (const Geometry* g : used)
                for (const Bone& bone : g->bones)
                    for (const Cube& cube : bone.cubes) {
                        for (int f = 0; f < 6; f++) {
                            float uv[4];
                            std::string mat;
                            if (!FaceUv(cube, f, uv, mat))
                                continue;
                            if (!c.tiles.contains(mat))
                                mat = "*";
                            const auto path = c.paths.find(mat);
                            if (path == c.paths.end())
                                continue;
                            for (const int y : SheetParts(uv[1], uv[3], g->th))
                                for (const int x : SheetParts(uv[0], uv[2], g->tw)) {
                                    const std::string key = PartKey(mat, g->tw, g->th, x, y);
                                    if (c.cells.contains(key))
                                        continue;
                                    char crop[96];
                                    std::snprintf(crop, sizeof crop, "#%.9g,%.9g,%.9g,%.9g", x / g->tw,
                                                  y / g->th, (x + kPart) / g->tw, (y + kPart) / g->th);
                                    if (const int tile =
                                            fetch({path->second.path + crop, path->second.atlasTile}, root))
                                        c.cells[key] = tile;
                                    else
                                        complete = false;
                                }
                        }
                    }
        };
        cut(block.base);
        for (auto& [cond, c] : block.perms)
            cut(c);
        return complete;
    }

    void BlockGeometry::CutCustomSheets(const std::string& root, const FetchFn& fetch) {
        std::unique_lock lock(mutex);
        for (auto& [name, block] : blocks)
            if (!block.cut) {
                block.cut = CutSheets(block, root, fetch);
                ForgetBaked(block);
            }
        withoutModel.clear();
    }

    void BlockGeometry::ForgetBaked(Block& block) {
        for (const uint16_t id : block.baked)
            byId.erase(id);
        block.baked.clear();
    }

    std::vector<ModelQuad> BlockGeometry::Bake(const Geometry& g, const Components& c) const {
        std::vector<ModelQuad> out;
        const Mat3 blockRot = c.hasTransform ? TransformRotation(c.rot) : Identity();
        auto place = [&](float v[3]) {
            v[0] = v[0] / 16.0f + 0.5f;
            v[1] = v[1] / 16.0f;
            v[2] = v[2] / 16.0f + 0.5f;
            if (c.hasTransform)
                block_transform::Place(blockRot, c.trans, c.scale, v);
        };
        std::unordered_map<std::string, const Bone*> byName;
        for (const Bone& b : g.bones)
            byName[b.name] = &b;

        for (const Bone& bone : g.bones) {
            std::vector<std::pair<const float*, Mat3>> turns;
            int depth = 0;
            for (const Bone* b = &bone; b && depth < 16; depth++) {
                if (b->rot[0] != 0 || b->rot[1] != 0 || b->rot[2] != 0)
                    turns.emplace_back(b->pivot, BedrockRotation(b->rot));
                auto it = b->parent.empty() ? byName.end() : byName.find(b->parent);
                b = it == byName.end() ? nullptr : it->second;
            }
            for (const Cube& cube : bone.cubes) {
                float lo[3], hi[3];
                for (int a = 0; a < 3; a++) {
                    lo[a] = cube.origin[a] - cube.inflate;
                    hi[a] = cube.origin[a] + cube.size[a] + cube.inflate;
                }
                const bool rotated = cube.rot[0] != 0 || cube.rot[1] != 0 || cube.rot[2] != 0;
                const Mat3 cubeRot = rotated ? BedrockRotation(cube.rot) : Identity();

                for (int f = 0; f < 6; f++) {
                    float uv[4];
                    std::string mat;
                    if (!FaceUv(cube, f, uv, mat))
                        continue;
                    auto tit = c.tiles.find(mat);
                    if (tit == c.tiles.end())
                        tit = c.tiles.find("*");
                    if (tit == c.tiles.end() || tit->second == 0)
                        continue;
                    if (cube.mirror)
                        std::swap(uv[0], uv[2]);
                    ModelQuad whole{};
                    whole.tile = tit->second;
                    whole.tex = 0xFFFF;
                    whole.tint = -1;
                    whole.cull = -1;
                    whole.light = 0;
                    const auto light = c.lighting.find(tit->first);
                    if (light != c.lighting.end())
                        whole.aoExponent = light->second.aoExponent;
                    whole.shade = (light == c.lighting.end() || light->second.dimming) ? 1 : 0;
                    // How far along the texture each corner is.
                    int along[4] = {0, 0, 1, 1}, down[4] = {0, 1, 1, 0};
                    if (const int quarter = cube.boxUv ? 0 : cube.faces[f].rotation) {
                        static constexpr int kRing[4] = {0, 3, 2, 1};
                        int ru[4], rv[4];
                        for (int k = 0; k < 4; k++) {
                            ru[k] = along[kRing[k]];
                            rv[k] = down[kRing[k]];
                        }
                        for (int k = 0; k < 4; k++) {
                            along[kRing[k]] = ru[(k + 4 - quarter) % 4];
                            down[kRing[k]] = rv[(k + 4 - quarter) % 4];
                        }
                    }
                    float corners[2][2][3];
                    for (int i = 0; i < 4; i++) {
                        float p[3];
                        for (int a = 0; a < 3; a++)
                            p[a] = kFaceVerts[f][i][a] ? hi[a] : lo[a];
                        if (rotated)
                            Apply(cubeRot, cube.pivot, p);
                        for (const auto& [pivot, rotation] : turns)
                            Apply(rotation, pivot, p);
                        place(p);
                        std::copy_n(p, 3, corners[along[i]][down[i]]);
                    }
                    const auto add = [&](ModelQuad q, const float (&part)[4], float x, float y, float perU,
                                         float perV) {
                        const auto share = [](float at, float from, float to) {
                            return at == from ? 0.0f : at == to ? 1.0f : (at - from) / (to - from);
                        };
                        for (int i = 0; i < 4; i++) {
                            const float u = part[along[i] * 2], v = part[down[i] * 2 + 1];
                            const float s = uv[0] == uv[2] ? static_cast<float>(along[i])
                                                           : share(u, uv[0], uv[2]);
                            const float t = uv[1] == uv[3] ? static_cast<float>(down[i])
                                                           : share(v, uv[1], uv[3]);
                            for (int a = 0; a < 3; a++)
                                q.pos[i][a] = std::lerp(std::lerp(corners[0][0][a], corners[1][0][a], s),
                                                        std::lerp(corners[0][1][a], corners[1][1][a], s), t);
                            q.uv[i][0] = (u - x) * perU;
                            q.uv[i][1] = (v - y) * perV;
                        }
                        float e1[3], e2[3];
                        for (int a = 0; a < 3; a++) {
                            e1[a] = q.pos[1][a] - q.pos[0][a];
                            e2[a] = q.pos[2][a] - q.pos[0][a];
                        }
                        const float n[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2],
                                            e1[0] * e2[1] - e1[1] * e2[0]};
                        if (std::fabs(n[0]) + std::fabs(n[1]) + std::fabs(n[2]) < 1e-9f)
                            return;
                        q.dir = static_cast<uint8_t>(NearestDir(n));
                        q.shadeDir = q.dir;
                        const int axis = q.dir < 2 ? 1 : (q.dir < 4 ? 2 : 0);
                        const float plane = (q.dir & 1) ? 1.0f : 0.0f;
                        if (std::ranges::all_of(q.pos, [&](const auto& po) {
                                return std::fabs(po[axis] - plane) <= 1e-4f;
                            }))
                            q.cull = static_cast<int8_t>(q.dir);
                        out.push_back(q);
                    };
                    struct Part {
                        int tile, start[2];
                    };
                    std::vector<Part> parts;
                    bool cut = g.tw > 16 || g.th > 16;
                    if (cut)
                        for (const int y : SheetParts(uv[1], uv[3], g.th))
                            for (const int x : SheetParts(uv[0], uv[2], g.tw)) {
                                const auto cell = c.cells.find(PartKey(tit->first, g.tw, g.th, x, y));
                                cut = cut && cell != c.cells.end();
                                if (cut)
                                    parts.push_back({cell->second, {x, y}});
                            }
                    if (!cut || parts.empty()) {
                        add(whole, uv, 0, 0, 16.0f / g.tw, 16.0f / g.th);
                        continue;
                    }
                    for (const auto& [tile, start] : parts) {
                        ModelQuad q = whole;
                        q.tile = tile;
                        const float x = static_cast<float>(start[0]), y = static_cast<float>(start[1]);
                        const float shown[4] = {
                            std::clamp(uv[0], x, x + kPart), std::clamp(uv[1], y, y + kPart),
                            std::clamp(uv[2], x, x + kPart), std::clamp(uv[3], y, y + kPart)};
                        add(q, shown, x, y, 1, 1);
                    }
                }
            }
            if (bone.polys.empty())
                continue;
            auto tit = c.tiles.find("*");
            if (tit == c.tiles.end() || tit->second == 0)
                continue;
            for (const Bone::Poly& poly : bone.polys) {
                ModelQuad q{};
                q.tile = tit->second;
                q.tex = 0xFFFF;
                q.tint = -1;
                q.cull = -1;
                q.light = 0;
                const auto dit = c.lighting.find("*");
                if (dit != c.lighting.end())
                    q.aoExponent = dit->second.aoExponent;
                q.shade = (dit == c.lighting.end() || dit->second.dimming) ? 1 : 0;
                for (int i = 0; i < 4; i++) {
                    float p[3] = {poly.pos[i][0], poly.pos[i][1], poly.pos[i][2]};
                    for (const auto& [pivot, rotation] : turns)
                        Apply(rotation, pivot, p);
                    place(p);
                    std::copy_n(p, 3, q.pos[i]);

                    const float u = bone.polyNormalized ? poly.uv[i][0] : poly.uv[i][0] / g.tw;
                    const float v = bone.polyNormalized ? poly.uv[i][1] : poly.uv[i][1] / g.th;
                    q.uv[i][0] = u * 16.0f;
                    q.uv[i][1] = (1.0f - v) * 16.0f;
                }
                const float e1[3] = {q.pos[1][0] - q.pos[0][0], q.pos[1][1] - q.pos[0][1],
                                     q.pos[1][2] - q.pos[0][2]};
                const float e2[3] = {q.pos[2][0] - q.pos[0][0], q.pos[2][1] - q.pos[0][1],
                                     q.pos[2][2] - q.pos[0][2]};
                const float n[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2],
                                    e1[0] * e2[1] - e1[1] * e2[0]};
                if (std::fabs(n[0]) + std::fabs(n[1]) + std::fabs(n[2]) < 1e-9f)
                    continue;
                q.dir = static_cast<uint8_t>(NearestDir(n));
                q.shadeDir = q.dir;
                out.push_back(q);
            }
        }
        return out;
    }

    void BlockGeometry::Clear() {
        std::unique_lock lock(mutex);
        blocks.clear();
        geometries.clear();
        byId.clear();
        withoutModel.clear();
        loadedPacks.clear();
        keptModels.clear();
        terrainKey.clear();
        customTerrain.clear();
    }

    bool EvaluateBlockCondition(const std::string& condition, uint16_t localId) {
        return EvalCondition(condition, BlockRegistry::Instance().States(localId));
    }

    void BlockGeometry::AddCustom(const std::string& name, const std::string& definitionJson,
                                  const std::vector<std::string>& packRoots, const std::string& textureRoot,
                                  const FetchFn& fetch) {
        const auto doc = json::Document::Parse(definitionJson, true);
        if (!doc)
            return;
        std::unique_lock lock(mutex);
        std::string key;
        for (const std::string& root : packRoots)
            key += root + "|";
        for (const std::string& root : packRoots) {
            if (std::ranges::find(loadedPacks, root) == loadedPacks.end()) {
                loadedPacks.push_back(root);
                if (auto kept = keptModels.extract(root)) {
                    AddModels(std::move(kept.mapped()));
                } else {
                    ThreadPool pool(BackgroundThreads(), true);
                    AddModels(ReadModels(root, pool));
                }
                for (auto& [other, block] : blocks) {
                    block.cut = false;
                    ForgetBaked(block);
                }
            }
        }
        if (key != terrainKey) {
            terrainKey = key;
            customTerrain.clear();
            for (const std::string& root : packRoots) {
                const auto terrainDoc =
                    json::Document::Parse(file::Read(root + "/textures/terrain_texture.json"), true);
                if (!terrainDoc)
                    continue;
                const json::View troot = terrainDoc->root();
                const json::View data = troot.contains("texture_data") ? troot["texture_data"] : troot;
                for (const auto m : data.members()) {
                    std::string path;
                    const json::View t = m.value["textures"];
                    if (t.isString())
                        path = t.str();
                    else if (t.isArray() && !t.empty())
                        path = t[static_cast<size_t>(0)].isString() ? t[static_cast<size_t>(0)].str()
                                                                    : t[static_cast<size_t>(0)]["path"].str();
                    if (!path.empty())
                        customTerrain[m.key] = path;
                }
            }
        }
        const json::View root = doc->root();
        Block block;
        ParseComponentSet(root["components"], customTerrain, textureRoot, fetch, block.base.geometry,
                          block.base.hasGeometry, block.base.hasMaterials, block.base.tiles,
                          block.base.lighting, block.base.paths, block.base.hasTransform, block.base.rot,
                          block.base.trans, block.base.scale);
        bool any = block.base.hasGeometry;
        for (const json::View p : root["permutations"].items()) {
            Components c;
            if (ParseComponentSet(p["components"], customTerrain, textureRoot, fetch, c.geometry,
                                  c.hasGeometry, c.hasMaterials, c.tiles, c.lighting, c.paths, c.hasTransform,
                                  c.rot, c.trans, c.scale)) {
                any = any || c.hasGeometry;
                block.perms.emplace_back(p["condition"].str(), std::move(c));
            }
        }
        if (const auto known = blocks.find(name); known != blocks.end())
            ForgetBaked(known->second);
        if (any)
            blocks[name] = std::move(block);
        else
            blocks.erase(name);
        withoutModel.clear();
    }

    const BlockGeometry::Geometry* BlockGeometry::ResolveGeometry(const std::string& identifier) const {
        auto it = geometries.find(identifier);
        if (it == geometries.end() && identifier.starts_with("minecraft:"))
            it = geometries.find(identifier.substr(10));
        if (it == geometries.end())
            it = geometries.find("minecraft:" + identifier);
        return it == geometries.end() ? nullptr : &it->second;
    }

    std::vector<ModelQuad> BlockGeometry::CarriedCube(const std::array<int, 6>& tiles) {
        if (std::ranges::find(tiles, 0) != tiles.end())
            return {};
        std::vector<ModelQuad> faces(tiles.size());
        for (size_t f = 0; f < tiles.size(); ++f) {
            auto& quad = faces[f];
            quad.dir = quad.shadeDir = static_cast<uint8_t>(f);
            quad.tint = quad.cull = -1;
            quad.tile = tiles[f];
            for (int i = 0; i < 4; ++i) {
                std::copy_n(kFaceVerts[f][i], 3, quad.pos[i]);
                quad.uv[i][0] = i >= 2 ? 16.0f : 0.0f;
                quad.uv[i][1] = i == 1 || i == 2 ? 16.0f : 0.0f;
            }
        }
        return faces;
    }

    std::vector<ModelQuad> BlockGeometry::ItemQuads(const std::string& name, uint32_t runtimeId) {
        if (runtimeId) {
            auto& palette = BlockPalette::Instance();
            const auto local = palette.InternRuntime(static_cast<int32_t>(runtimeId));
            if (palette.Registry().Name(local) == name) {
                if (const auto* entry = Find(local))
                    return entry->quads;
            }
        }
        // Some stacks omit the runtime ID or carry an unrelated block state.
        std::shared_lock lock(mutex);
        const auto block = blocks.find(name);
        if (block == blocks.end() || !block->second.base.hasGeometry)
            return {};
        const auto& base = block->second.base;
        if (const auto* geometry = ResolveGeometry(base.geometry))
            return Bake(*geometry, base);
        return {};
    }

    const ModelEntry* BlockGeometry::Find(uint16_t localId) {
        std::shared_lock readLock(mutex);
        if (blocks.empty())
            return nullptr;
        if (const auto it = byId.find(localId); it != byId.end())
            return it->second;
        if (withoutModel.contains(localId))
            return nullptr;
        const auto& registry = BlockRegistry::Instance();
        const std::string& name = registry.Name(localId);
        ModelEntry pending;
        bool havePending = false;
        auto bit = blocks.find(name);
        if (bit != blocks.end()) {
            const Block& block = bit->second;
            const States& states = registry.States(localId);
            Components eff = block.base;
            for (const auto& [cond, comp] : block.perms) {
                if (!EvalCondition(cond, states))
                    continue;
                if (comp.hasGeometry) {
                    eff.hasGeometry = true;
                    eff.geometry = comp.geometry;
                }
                if (comp.hasMaterials) {
                    for (const auto& [k, v] : comp.tiles) {
                        eff.tiles[k] = v;

                        std::erase_if(eff.cells, [&](const auto& cell) {
                            return cell.first.starts_with(k + "|");
                        });
                    }
                    for (const auto& [k, v] : comp.cells)
                        eff.cells[k] = v;
                    for (const auto& [k, v] : comp.lighting)
                        eff.lighting[k] = v;
                }
                if (comp.hasTransform) {
                    eff.hasTransform = true;
                    for (int i = 0; i < 3; i++) {
                        eff.rot[i] = comp.rot[i];
                        eff.trans[i] = comp.trans[i];
                        eff.scale[i] = comp.scale[i];
                    }
                }
            }
            if (eff.hasGeometry) {
                if (const auto* geometry = ResolveGeometry(eff.geometry)) {
                    ModelEntry entry;
                    entry.direct = true;
                    entry.quads = Bake(*geometry, eff);
                    constexpr size_t kMaxQuadsPerBlock = 160;
                    if (entry.quads.size() > kMaxQuadsPerBlock) {
                        static std::mutex reportMutex;
                        static std::unordered_set<std::string> reported;
                        {
                            std::lock_guard<std::mutex> reportLock(reportMutex);
                            if (reported.insert(name).second)
                                Log("perf", "block {} has {} quads; keeping the {} largest", name,
                                    entry.quads.size(), kMaxQuadsPerBlock);
                        }
                        const auto area = [](const ModelQuad& q) {
                            const float ax = q.pos[1][0] - q.pos[0][0], ay = q.pos[1][1] - q.pos[0][1],
                                        az = q.pos[1][2] - q.pos[0][2];
                            const float bx = q.pos[3][0] - q.pos[0][0], by = q.pos[3][1] - q.pos[0][1],
                                        bz = q.pos[3][2] - q.pos[0][2];
                            const float cx = ay * bz - az * by, cy = az * bx - ax * bz,
                                        cz = ax * by - ay * bx;
                            return cx * cx + cy * cy + cz * cz;
                        };
                        std::vector<size_t> order(entry.quads.size());
                        for (size_t i = 0; i < order.size(); i++)
                            order[i] = i;
                        std::nth_element(order.begin(),
                                         order.begin() + static_cast<std::ptrdiff_t>(kMaxQuadsPerBlock),
                                         order.end(), [&](size_t l, size_t r) {
                                             return area(entry.quads[l]) > area(entry.quads[r]);
                                         });
                        order.resize(kMaxQuadsPerBlock);
                        std::ranges::sort(order);
                        std::vector<ModelQuad> kept;
                        kept.reserve(kMaxQuadsPerBlock);
                        for (const size_t i : order)
                            kept.push_back(entry.quads[i]);
                        entry.quads = std::move(kept);
                    }
                    if (!entry.quads.empty()) {
                        pending = std::move(entry);
                        havePending = true;
                    }
                }
            }
        }
        readLock.unlock();
        std::unique_lock lock(mutex);
        if (!havePending) {
            withoutModel.insert(localId);
            return nullptr;
        }
        const ModelEntry* result = &storage.emplace_back(std::move(pending));
        byId[localId] = result;
        if (const auto block = blocks.find(name); block != blocks.end())
            block->second.baked.push_back(localId);
        return result;
    }
}
