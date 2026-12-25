// Copyright 2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// The top screen at 16:9: finding the projection a game draws its scene with and the scale
// that widens it (WideScreenPolicy).

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>
#include "common/file_util.h"
#include "common/logging/log.h"
#include "core/file_sys/ncch_container.h"
#include "video_core/pica/pica_core.h"
#include "video_core/pica/wide_screen_policy.h"
#include "video_core/rasterizer_interface.h"

namespace Pica {

namespace {

bool IsKnownRatio(f32 ratio, const std::array<f32, 4>& ratios) {
    return std::ranges::any_of(ratios, [ratio](f32 wanted) {
        return wanted > 0.f &&
               std::abs(ratio - wanted) <= WideScreenPolicy::Thresholds::RATIO_TOLERANCE * wanted;
    });
}

} // namespace

s8 WideScreenPolicy::FindProjectionAxis(const Uniforms& uniforms,
                                        const std::array<f32, 4>& ratios) {
    for (std::size_t base = 0; base + 3 < uniforms.f.size(); base++) {
        const auto& last = uniforms.f[base + 3];
        if (last.x.ToFloat32() != 0.f || last.y.ToFloat32() != 0.f ||
            std::abs(std::abs(last.z.ToFloat32()) - 1.f) > Thresholds::PROJECTION_Z_TOLERANCE ||
            last.w.ToFloat32() != 0.f) {
            continue;
        }
        const f32 first_x = uniforms.f[base].x.ToFloat32();
        const f32 first_y = uniforms.f[base].y.ToFloat32();
        const f32 second_x = uniforms.f[base + 1].x.ToFloat32();
        const f32 second_y = uniforms.f[base + 1].y.ToFloat32();
        const bool turned = first_x == 0.f && first_y != 0.f && second_x != 0.f && second_y == 0.f;
        const bool upright = first_x != 0.f && first_y == 0.f && second_x == 0.f && second_y != 0.f;
        if (!turned && !upright) {
            continue;
        }
        const f32 one = std::abs(turned ? first_y : first_x);
        const f32 other = std::abs(turned ? second_x : second_y);
        const f32 ratio = std::max(one, other) / std::min(one, other);
        if (!IsKnownRatio(ratio, ratios)) {
            continue;
        }
        return one < other ? s8{0} : s8{1};
    }
    return -1;
}

s8 WideScreenPolicy::FindCombinedProjectionAxis(const Uniforms& uniforms,
                                                const std::array<f32, 4>& ratios) {
    using Row = std::array<f32, 3>;
    const auto dot = [](const Row& a, const Row& b) {
        return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    };
    // (Squares throughout: lengths only matter as ratios)
    const auto perpendicular = [&dot](const Row& a, const Row& b, f32 squares) {
        const f32 d = dot(a, b);
        constexpr f32 TOLERANCE = Thresholds::COMBINED_PERPENDICULAR_TOLERANCE;
        return d * d <= TOLERANCE * TOLERANCE * squares;
    };
    for (std::size_t base = 0; base + 3 < uniforms.f.size(); base++) {
        for (const bool reversed : {false, true}) {
            const auto row = [&](std::size_t i) {
                const auto& f = uniforms.f[base + i];
                return reversed ? Row{f.y.ToFloat32(), f.z.ToFloat32(), f.w.ToFloat32()}
                                : Row{f.x.ToFloat32(), f.y.ToFloat32(), f.z.ToFloat32()};
            };
            const Row depth = row(2);
            const Row w = row(3);
            const f32 depth_square = dot(depth, depth);
            const f32 w_square = dot(w, w);
            const f32 along = dot(depth, w);
            if (!(depth_square > 0.f) || !(w_square > 0.f) ||
                along * along < (1.f - Thresholds::COMBINED_PARALLEL_TOLERANCE) * depth_square *
                                    w_square) {
                continue;
            }
            const Row first = row(0);
            const Row second = row(1);
            const f32 first_square = dot(first, first);
            const f32 second_square = dot(second, second);
            if (!(first_square > 0.f) || !(second_square > 0.f) ||
                !perpendicular(first, second, first_square * second_square) ||
                !perpendicular(first, w, first_square * w_square) ||
                !perpendicular(second, w, second_square * w_square)) {
                continue;
            }
            const f32 ratio = std::sqrt(std::max(first_square, second_square) /
                                        std::min(first_square, second_square));
            if (IsKnownRatio(ratio, ratios)) {
                return first_square < second_square ? s8{0} : s8{1};
            }
        }
    }
    return -1;
}

#ifdef CITRA_ENABLE_TRACE_MARKERS
void WideScreenPolicy::NoteDecision(f32 current_factor, const WideScales& out) {
    stats.counts[1] += axis >= 0;
    stats.counts[2] += out.flat != 1.f;
    if (++stats.counts[0] == Thresholds::STATS_LOG_EVERY) {
        LOG_INFO(HW_GPU,
                 "Top screen of another shape (factor {:.4f}): of the last {} draws {} carried "
                 "the game's projection and have their vertices with perspective squeezed, {} "
                 "onto the whole top screen have those without squeezed about the middle, {} "
                 "small ones are left to fill the screen from side to side, {} flat ones take a "
                 "picture the GPU made and are left as they are; besides those, {} onto the "
                 "bottom screen are left as they are",
                 current_factor, stats.counts[0], stats.counts[1], stats.counts[2], stats.counts[3],
                 stats.counts[5], stats.counts[4]);
        stats.counts = {};
    }
}
#endif

void WideScreenPolicy::ParseConfig(std::string_view text) {
    bool field_wanted = false;
    VAddr field_stamp = 0;
    VAddr field_count = 0;
    VAddr match_stamp = 0;
    VAddr match_count = 0;
    VAddr menu_pointer = 0;
    VAddr unused = 0;
    using Edges = FieldEdgePolicy;
    static constexpr std::array<std::pair<std::string_view, Edges::Area>, Edges::Areas> AREAS{{
        {"field_left=", Edges::FieldLeft},
        {"field_right=", Edges::FieldRight},
        {"menu_left=", Edges::MenuLeft},
        {"menu_right=", Edges::MenuRight},
        {"menu_left_low=", Edges::MenuLeftLow},
    }};
    // (Two addresses: read from the line as it was, the space between them is gone in `compact`)
    const auto read_flag = [](std::string_view line, VAddr& stamp, VAddr& count) {
        const std::string addresses{line.substr(line.find('=') + 1)};
        char* rest = nullptr;
        stamp = static_cast<VAddr>(std::strtoul(addresses.c_str(), &rest, 16));
        count = static_cast<VAddr>(std::strtoul(rest, nullptr, 16));
    };
    // (Four numbers, likewise)
    const auto read_area = [](std::string_view line) {
        const std::string numbers{line.substr(line.find('=') + 1)};
        const char* from = numbers.c_str();
        std::array<f32, 4> value{};
        for (f32& number : value) {
            char* rest = nullptr;
            number = std::strtof(from, &rest);
            from = rest;
        }
        return Edges::Rect{value[0], value[1], value[2], value[3]};
    };
    std::size_t at = 0;
    while (at < text.size()) {
        std::size_t end = text.find('\n', at);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        std::string_view line = text.substr(at, end - at);
        at = end + 1;
        if (const std::size_t comment = line.find('#'); comment != std::string_view::npos) {
            line = line.substr(0, comment);
        }
        std::string compact;
        for (const char c : line) {
            if (c != ' ' && c != '\t' && c != '\r') {
                compact += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            }
        }
        if (compact == "widen=off") {
            enabled = false;
        } else if (compact == "hud=stretch") {
            keeps_flat_shape = false;
        } else if (compact == "field=bottom") {
            field_wanted = true;
        } else if (compact == "field_map=4:3") {
            field.SetCropsMap(true);
        } else if (compact.starts_with("field_flag=")) {
            read_flag(line, field_stamp, field_count);
        } else if (compact.starts_with("match_flag=")) {
            read_flag(line, match_stamp, match_count);
        } else if (compact.starts_with("field_menu=")) {
            read_flag(line, menu_pointer, unused);
        } else if (compact.starts_with("ratio=")) {
            const f32 ratio = std::strtof(compact.c_str() + 6, nullptr);
            for (f32& entry : ratios) {
                if (ratio >= 1.f && entry == 0.f) {
                    entry = ratio;
                    break;
                }
            }
        }
        for (const auto& [name, area] : AREAS) {
            if (compact.starts_with(name)) {
                field_edges.Set(area, read_area(line));
            }
        }
    }
    if (field_wanted) {
        field.Configure(true, field_stamp, field_count);
        field.ConfigureMatch(match_stamp, match_count);
        field.ConfigureMenu(menu_pointer);
        field.SetDrawn(field_stamp == 0 ? FieldScene::World : FieldScene::None);
    }
}

void WideScreenPolicy::LoadPatch(u64 program_id) {
    enabled = true;
    keeps_flat_shape = true;
    epoch_seen = 0;
    ratios = {5.f / 3.f, 0.f, 0.f, 0.f};
    SetBottomFactor(1.f);
    field.Reset();
    field_edges.Reset();
    match_layout.Reset();
    field_effect.Reset();
    // Games whose projection is not in the console's plain 5:3.
    struct KnownGame {
        u64 program_id;
        f32 ratio;
    };
    static constexpr std::array<KnownGame, 1> KNOWN_GAMES{{
        // Luigi's Mansion: Dark Moon (USA) draws its scene in two halves, one above the
        // other, each at twice the height.
        {0x0004000000055F00ull, 10.f / 3.f},
    }};
    for (const KnownGame& game : KNOWN_GAMES) {
        if (game.program_id == program_id) {
            ratios[1] = game.ratio;
        }
    }
    const std::string path = FileSys::ExternalModsFile(program_id, "widescreen.txt");
    std::string text;
    if (FileUtil::ReadFileToString(true, path, text) == 0) {
        return;
    }
    ParseConfig(text);
    LOG_INFO(HW_GPU, "{}: the scene is {}, what is drawn flat {}", path,
             enabled ? "drawn for the shape the top screen is shown at" : "left as it is",
             enabled && keeps_flat_shape ? "keeps its proportions" : "is stretched");
    if (field.Wanted()) {
        LOG_INFO(HW_GPU, "{}: the world is on the bottom screen, and is shown in the top one's "
                         "place while it is on",
                 path);
    }
}

void PicaCore::NoteMatchPiece(bool is_indexed) {
    DrawBox box;
    if (wide_screen.IsMatchPanelDraw(regs.internal) && SmallDrawBox(is_indexed, box, false)) {
        wide_screen.MatchLayout().NotePiece({-box.top, -box.bottom, box.left, box.right});
    }
}

void PicaCore::AddTriangles(std::span<const OutputVertex> vertices) {
    PrimitiveAssembler assembler{regs.internal.pipeline.triangle_topology};
    for (const OutputVertex& vertex : vertices) {
        assembler.SubmitVertex(vertex, [this](const auto& a, const auto& b, const auto& c) {
            rasterizer->AddTriangle(a, b, c);
        });
    }
}

void PicaCore::DrawShifted(std::vector<OutputVertex>& vertices, f32 shift) {
    for (OutputVertex& vertex : vertices) {
        vertex.pos.y = f24::FromFloat32(vertex.pos.y.ToFloat32() + shift);
    }
    AddTriangles(vertices);
}

void PicaCore::DrawPlaced(std::vector<OutputVertex>& vertices, PlacedAs as) {
    using Topology = PipelineRegs::TriangleTopology;
    // A viewer's x is -y of the vertex, and their y is its x (the pictures lie on their side)
    const auto across = [](const OutputVertex& v) { return -v.pos.y.ToFloat32(); };
    const auto up = [](const OutputVertex& v) { return v.pos.x.ToFloat32(); };

    if (as != PlacedAs::Panel) {
        const f32 factor = wide_screen.BottomFactor();
        const auto [low, high] = std::ranges::minmax_element(
            vertices, [&](const auto& a, const auto& b) { return across(a) < across(b); });
        const f32 left = across(*low);
        const f32 right = across(*high);
        const std::vector<OutputVertex> whole = vertices;
        for (OutputVertex& vertex : vertices) {
            vertex.pos.y = f24::FromFloat32(vertex.pos.y.ToFloat32() * factor);
        }
        AddTriangles(vertices);
        if (as == PlacedAs::Band) {
            const f32 copy = wide_screen.GetScales().copy;
            for (std::size_t i = 0; i < whole.size(); ++i) {
                vertices[i].pos.y =
                    f24::FromFloat32((whole[i].pos.y.ToFloat32() - copy) * factor);
            }
            AddTriangles(vertices);
            return;
        }
        // What is at a strip's ends goes on to the sides of the screen. Beside a picture it is black
        // there, as much as the picture itself is to be seen.
        const auto end = [&](f32 at, f32 opposite, f32 from, f32 to) {
            for (std::size_t i = 0; i < whole.size(); ++i) {
                OutputVertex vertex = whole[i];
                const bool here = across(vertex) == at;
                // (The corner across from this one, at the same height)
                const auto other = std::ranges::find_if(whole, [&](const OutputVertex& v) {
                    return across(v) == (here ? opposite : at) && up(v) == up(vertex);
                });
                if (other == whole.end()) {
                    return;
                }
                constexpr f32 IN = MatchLayoutPolicy::Thresholds::STRIP_END;
                vertex = OutputVertex::Mix(here ? vertex : *other, here ? *other : vertex, IN);
                vertex.pos = whole[i].pos;
                vertex.pos.y = f24::FromFloat32(-(across(whole[i]) == left ? from : to));
                if (as == PlacedAs::Picture) {
                    vertex.color.x = vertex.color.y = vertex.color.z = f24::Zero();
                }
                vertices[i] = vertex;
            }
            AddTriangles(vertices);
        };
        if (factor < 1.f) {
            end(left, right, -1.f, left * factor);
            end(right, left, right * factor, 1.f);
        }
        return;
    }

    const bool plain = !WideScreenPolicy::HasPicture(regs.internal);
    // A quad at a time where there are several (the letters of the names are one draw)
    const Topology topology = regs.internal.pipeline.triangle_topology;
    const bool lists = topology == Topology::List || topology == Topology::Shader;
    constexpr std::size_t QUAD = 6;
    const std::size_t each =
        lists && vertices.size() % QUAD == 0 ? QUAD : std::max<std::size_t>(vertices.size(), 1);
    for (std::size_t at = 0; at < vertices.size(); at += each) {
        const std::span<OutputVertex> piece{vertices.data() + at, each};
        constexpr f32 FAR = std::numeric_limits<f32>::max();
        MatchLayoutPolicy::Box box{FAR, -FAR, FAR, -FAR};
        for (const OutputVertex& vertex : piece) {
            const f32 w = std::max(vertex.pos.w.ToFloat32(), 1e-6f);
            box.left = std::min(box.left, across(vertex) / w);
            box.right = std::max(box.right, across(vertex) / w);
            box.bottom = std::min(box.bottom, up(vertex) / w);
            box.top = std::max(box.top, up(vertex) / w);
        }
        const auto place = wide_screen.MatchLayout().Place(box, plain);
        for (OutputVertex& vertex : piece) {
            const f32 w = vertex.pos.w.ToFloat32();
            vertex.pos.x = f24::FromFloat32(up(vertex) * place.scale_y + place.offset_y * w);
            vertex.pos.y = f24::FromFloat32(-across(vertex) * place.scale_x);
        }
    }
    AddTriangles(vertices);
}

WideScales PicaCore::DecideWideScales(bool is_indexed) {
    WideScales scales = wide_screen.Decide(
        regs.internal, vs_setup,
        [this]() {
            const auto textures = regs.internal.texturing.GetTextures();
            return std::ranges::any_of(textures, [this](const auto& texture) {
                using Format = TexturingRegs::TextureFormat;
                if (!texture.enabled || texture.format >= Format::ETC1) {
                    return false;
                }
                const u32 size = texture.config.width * texture.config.height *
                                 TexturingRegs::NibblesPerPixel(texture.format) / 2;
                return size != 0 &&
                       this->rasterizer->HoldsNewer(texture.config.GetPhysicalAddress(), size);
            });
        },
        [this, is_indexed](DrawBox& box) { return SmallDrawBox(is_indexed, box, false); },
        [this, is_indexed]() { return IsMultiQuadFullScreenFlat(is_indexed); });
    if (const u32 most = wide_screen.MaxEdgeVertices(scales); most != 0) {
        DrawBox box;
        if (SmallDrawBox(is_indexed, box, false, most)) {
            scales.shift = wide_screen.EdgeShift(box, scales.flat);
        }
    }
    return scales;
}

} // namespace Pica
