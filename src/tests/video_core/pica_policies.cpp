// Copyright 2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

#include <array>
#include <bit>
#include <cmath>
#include <optional>
#include <catch2/catch_test_macros.hpp>
#include "core/frontend/framebuffer_layout.h"
#include "video_core/pica/list_repeat_policy.h"
#include "video_core/pica/program_analysis.h"
#include "video_core/pica/texture_usage_policy.h"
#include "video_core/pica/viewport_cover_policy.h"
#include "video_core/pica/wide_screen_policy.h"

namespace Pica {
namespace {

u32 ToF24Raw(f32 v) {
    const u32 bits = std::bit_cast<u32>(v);
    if ((bits & 0x7FFFFFFFu) == 0) {
        return 0;
    }
    const u32 sign = (bits >> 31) << 23;
    const u32 exp = (((bits >> 23) & 0xFFu) - 127u + 63u) & 0x7Fu;
    const u32 mant = (bits >> 7) & 0xFFFFu;
    return sign | (exp << 16) | mant;
}

Uniforms MakeProjectionUniforms(std::size_t base, f32 m00, f32 m01, f32 m10, f32 m11, f32 m32) {
    Uniforms u{};
    u.f[base].x = f24::FromFloat32(m00);
    u.f[base].y = f24::FromFloat32(m01);
    u.f[base + 1].x = f24::FromFloat32(m10);
    u.f[base + 1].y = f24::FromFloat32(m11);
    u.f[base + 3].z = f24::FromFloat32(m32);
    return u;
}

TEST_CASE("WideScreenPolicy projection detection, config parsing, and draw decisions",
          "[video_core]") {
    SECTION("FindProjectionAxis distinguishes turned 5:3, upright 5:3, shadow 1:1, and custom") {
        const std::array<f32, 4> default_ratios{5.f / 3.f, 0.f, 0.f, 0.f};

        // Turned top screen (portrait 240x400): scale on y is smaller (1.2) than x (2.0) -> ratio 5:3, axis 1.
        const auto turned = MakeProjectionUniforms(4, 0.f, 2.0f, 1.2f, 0.f, -1.f);
        CHECK(WideScreenPolicy::FindProjectionAxis(turned, default_ratios) == 1);

        // Upright buffer: x scale smaller (1.2) than y scale (2.0) -> ratio 5:3, axis 0.
        const auto upright = MakeProjectionUniforms(0, 1.2f, 0.f, 0.f, 2.0f, -1.f);
        CHECK(WideScreenPolicy::FindProjectionAxis(upright, default_ratios) == 0);

        // Square shadow projection (1:1) must not be widened.
        const auto shadow = MakeProjectionUniforms(8, 1.5f, 0.f, 0.f, 1.5f, -1.f);
        CHECK(WideScreenPolicy::FindProjectionAxis(shadow, default_ratios) == -1);

        // Split-half projection (10:3) rejected by default, accepted with custom ratio.
        const auto split = MakeProjectionUniforms(2, 0.f, 2.0f, 0.6f, 0.f, -1.f);
        CHECK(WideScreenPolicy::FindProjectionAxis(split, default_ratios) == -1);
        const std::array<f32, 4> custom_ratios{5.f / 3.f, 10.f / 3.f, 0.f, 0.f};
        CHECK(WideScreenPolicy::FindProjectionAxis(split, custom_ratios) == 1);
    }

    SECTION("FindCombinedProjectionAxis finds a projection multiplied by the camera's matrix") {
        using Rows = std::array<std::array<f32, 4>, 4>;
        const std::array<f32, 4> ratios{5.f / 3.f, 0.f, 0.f, 0.f};
        const auto find = [&ratios](const Rows& rows, bool reversed, std::size_t base = 0) {
            Uniforms u{};
            for (std::size_t i = 0; i < rows.size(); i++) {
                auto& f = u.f[base + i];
                f.x = f24::FromFloat32(rows[i][reversed ? 3 : 0]);
                f.y = f24::FromFloat32(rows[i][reversed ? 2 : 1]);
                f.z = f24::FromFloat32(rows[i][reversed ? 1 : 2]);
                f.w = f24::FromFloat32(rows[i][reversed ? 0 : 3]);
            }
            CHECK(WideScreenPolicy::FindProjectionAxis(u, ratios) == -1);
            return WideScreenPolicy::FindCombinedProjectionAxis(u, ratios);
        };
        // As Monster Hunter 3 Ultimate uploads it (there in reverse), a turned top screen
        const Rows camera{{{0.f, 2.0496f, -0.63082f, 337.28f},
                           {-1.2867f, -0.00073074f, -0.0023908f, -129.24f},
                           {0.f, -0.29232f, -0.95639f, -277.17f},
                           {0.f, -0.2923f, -0.95633f, -227.16f}}};
        CHECK(find(camera, true) == 1);
        CHECK(find(camera, false) == 1);
        CHECK(find(camera, true, 90) == 1);

        // An upright one, and an object's scale on top
        CHECK(find({camera[1], camera[0], camera[2], camera[3]}, true) == 0);
        Rows scaled = camera;
        for (auto& row : scaled) {
            for (std::size_t i = 0; i < 3; i++) {
                row[i] *= 2.5f;
            }
        }
        CHECK(find(scaled, true) == 1);

        // Not another shape, an orthographic projection (no W row), or bones one after another
        Rows square = camera;
        square[1][0] = -2.1445f;
        CHECK(find(square, true) == -1);
        Rows flat = camera;
        flat[3] = {0.f, 0.f, 0.f, 1.f};
        CHECK(find(flat, true) == -1);
        const Rows bones{{{0.f, 1.f, 0.f, 10.f},
                          {-0.6f, 0.f, 0.f, 20.f},
                          {0.f, 0.f, 1.f, 30.f},
                          {0.8f, 0.f, 0.6f, 40.f}}};
        CHECK(find(bones, true) == -1);
        CHECK(find(bones, false) == -1);
        CHECK(find(Rows{}, false) == -1);
    }

    SECTION("ParseConfig handles overrides, comments, whitespace, and Reset") {
        WideScreenPolicy policy;
        policy.ParseConfig("# Luigi-style override\n"
                           "  ratio = 3.3333 # comment\n"
                           "HUD = stretch\n"
                           "widen = off\n");
        CHECK_FALSE(policy.IsEnabled());
        CHECK_FALSE(policy.KeepsFlatShape());
        CHECK(policy.Ratios()[1] > 3.33f);
        CHECK(policy.Ratios()[1] < 3.34f);

        policy.Reset();
        CHECK(policy.IsEnabled());
        CHECK(policy.KeepsFlatShape());
        CHECK(policy.Ratios()[1] == 0.f);
    }

    SECTION("Decide widens a scene on the bottom screen only with field = bottom") {
        WideScreenPolicy policy;
        RegsInternal regs{};
        ShaderSetup vs_setup{};
        // The overworld of Inazuma Eleven 1 and 2, as uploaded: turned, 4:3, 16 degrees high
        vs_setup.uniforms = MakeProjectionUniforms(86, 0.f, 7.11603f, -5.33735f, 0.f, -1.f);
        vs_setup.uniforms_epoch = 1;
        regs.rasterizer.viewport_size_x.Assign(ToF24Raw(120.f));
        regs.rasterizer.viewport_size_y.Assign(ToF24Raw(160.f));
        regs.rasterizer.viewport_corner.y.Assign(112);
        const auto decide = [&](f32 half_height) {
            regs.rasterizer.viewport_size_y.Assign(ToF24Raw(half_height));
            return policy.Decide(
                regs, vs_setup, [] { return false; }, [](DrawBox&) { return false; });
        };
        CHECK(decide(160.f) == WideScales{});
        CHECK_FALSE(policy.DrawsWide());

        policy.ParseConfig("field = bottom\nfield_flag = 0042FA0C 002B3AFC\nfield_map = 4:3\n"
                           "match_flag = 0042F7AC 002B3AFC\n");
        CHECK(policy.Field().Sample([](VAddr address) -> std::optional<u32> {
            return address == 0x0042F7AC ? 7 : address == 0x002B3AFC ? 6 : 0;
        }) == FieldScene::Match);
        CHECK(policy.Field().Wanted());
        CHECK(policy.Field().CropsMap(FieldScene::World));
        policy.SetBottomFactor(0.75f);
        // The world is not on: everything is as in any game
        CHECK(decide(160.f) == WideScales{});
        CHECK_FALSE(policy.DrawsWide());

        CHECK(policy.Field().SetDrawn(FieldScene::World));
        CHECK_FALSE(policy.Field().SetDrawn(FieldScene::World));
        const WideScales scales = decide(160.f);
        CHECK(policy.DrawsWide());
        CHECK(scales.x == 1.f);
        CHECK(scales.y == 0.75f);
        CHECK(scales.flat == 0.75f);
        // The top screen is not touched, and a 5:3 projection there is not taken for the field's
        CHECK(decide(200.f) == WideScales{});
        // Nor is it with a factor of its own: it is shown in the 4:3 place meanwhile
        policy.SetFactor(15.f / 16.f);
        CHECK(decide(200.f).y == 1.f);
        CHECK(decide(160.f).y == 0.75f);

        policy.Reset();
        CHECK(decide(160.f) == WideScales{});
    }

    SECTION("The field policy goes by the game's stamp and by the buffer that is shown") {
        FieldScreenPolicy field;
        CHECK(field.Sample([](VAddr) { return std::optional<u32>{1}; }) == FieldScene::None);

        field.Configure(true, 0x100, 0x200);
        const auto sample = [&](u32 stamp, u32 count) {
            return field.Sample([&](VAddr address) -> std::optional<u32> {
                return address == 0x100 ? stamp : count;
            });
        };
        CHECK(sample(1001, 1000) == FieldScene::World);
        CHECK(sample(1001, 1004) == FieldScene::World);
        CHECK(sample(0, 3) == FieldScene::None);      // off: another screen of the game
        CHECK(sample(1001, 1100) == FieldScene::None); // left behind by a phase that is over
        CHECK(sample(1101, 1000) == FieldScene::None);
        CHECK(field.Sample([](VAddr) { return std::optional<u32>{}; }) == FieldScene::None);

        // Each buffer is shown as it was drawn, whatever is drawn meanwhile
        field.SetDrawn(FieldScene::World);
        field.NoteTransfer(0x1000);
        field.SetDrawn(FieldScene::None);
        CHECK(field.Shown(0x1000) == FieldScene::World);
        CHECK(field.Shown(0x2000) == FieldScene::None);
        field.NoteTransfer(0x2000);
        field.SetDrawn(FieldScene::World);
        CHECK(field.Shown(0x2000) == FieldScene::None);
        field.NoteTransfer(0x2000);
        CHECK(field.Shown(0x2000) == FieldScene::World);

        // A match has a stamp of its own; its top screen is never cropped
        field.SetCropsMap(true);
        field.ConfigureMatch(0x300, 0x200);
        const auto both = [&](u32 world, u32 match) {
            return field.Sample([&](VAddr address) -> std::optional<u32> {
                return address == 0x100 ? world : address == 0x300 ? match : 1000;
            });
        };
        CHECK(both(0, 1001) == FieldScene::Match);
        CHECK(both(900, 1001) == FieldScene::Match);
        CHECK(both(1001, 900) == FieldScene::World);
        CHECK(both(900, 0) == FieldScene::None);
        CHECK(field.CropsMap(FieldScene::World));
        CHECK_FALSE(field.CropsMap(FieldScene::Match));
        CHECK_FALSE(field.CropsMap(FieldScene::None));

        field.ForgetBuffers();
        field.SetDrawn(FieldScene::None);
        CHECK(field.Shown(0x1000) == FieldScene::None);
        field.Reset();
        CHECK_FALSE(field.Wanted());
    }

    SECTION("What belongs to a side of the field goes to that side of the picture") {
        WideScreenPolicy policy;
        policy.ParseConfig("field = bottom\nfield_flag = 100 200\nfield_menu = 300\n"
                           "field_right = 272 0 320 48\nmenu_left = 0 0 150 180\n"
                           "menu_right = 140 185 320 240 # money\n"
                           "menu_left_low = 0 0 145 240\n");
        const auto sample = [&](u32 world, u32 windows, u32 pointer = 0x400) {
            return policy.Field().Sample([&](VAddr address) -> std::optional<u32> {
                return address == 0x100   ? world
                       : address == 0x300 ? pointer
                       : address == 0x400 ? windows
                                          : 1000;
            });
        };
        CHECK(sample(1001, 0) == FieldScene::World);
        CHECK(sample(1001, 2) == FieldScene::Menu);
        CHECK(sample(1001, 2, 0) == FieldScene::World);
        CHECK(sample(0, 2) == FieldScene::None);

        const FieldEdgePolicy& edges = policy.FieldEdges();
        CHECK(edges.HasAny(FieldScene::World));
        CHECK_FALSE(edges.HasAny(FieldScene::Match));
        CHECK_FALSE(edges.HasAny(FieldScene::None));
        const FieldEdgePolicy::Rect bag{280.f, 2.f, 312.f, 34.f};
        const FieldEdgePolicy::Rect letter{290.f, 10.f, 300.f, 24.f};
        const FieldEdgePolicy::Rect order{18.f, 112.f, 146.f, 128.f};
        const FieldEdgePolicy::Rect frame{146.f, 196.f, 150.f, 200.f};
        const FieldEdgePolicy::Rect dialog{40.f, 150.f, 280.f, 230.f};
        CHECK(edges.SideOf(FieldScene::World, bag) == 1);
        CHECK(edges.SideOf(FieldScene::Menu, bag) == 1);
        CHECK(edges.SideOf(FieldScene::Match, bag) == 0);
        CHECK(edges.SideOf(FieldScene::World, letter) == 0);
        CHECK(edges.SideOf(FieldScene::World, order) == 0);
        CHECK(edges.SideOf(FieldScene::Menu, order) == -1);
        CHECK(edges.SideOf(FieldScene::Menu, frame) == 1);
        CHECK(edges.SideOf(FieldScene::Menu, dialog) == 0);
        // The last orders of a long menu, beside the money
        const FieldEdgePolicy::Rect last{30.f, 190.f, 135.f, 206.f};
        const FieldEdgePolicy::Rect corner{135.f, 190.f, 143.f, 206.f};
        CHECK(edges.SideOf(FieldScene::Menu, last) == -1);
        CHECK(edges.SideOf(FieldScene::Menu, corner) == -1);
        // (A draw may hold the text of several of them, from the wide area down into the low one)
        const FieldEdgePolicy::Rect texts{30.f, 132.f, 90.f, 204.f};
        CHECK(edges.SideOf(FieldScene::Menu, texts) == -1);
        CHECK(edges.SideOf(FieldScene::World, last) == 0);

        // Moved before it is squeezed: the bag's right edge, 8 from the screen's, is 8 from the
        // picture's, 426.7 wide
        policy.Field().SetDrawn(FieldScene::World);
        const DrawBox box{1.f - 34.f / 120.f, 1.f - 2.f / 120.f, 1.f - 312.f / 160.f,
                          1.f - 280.f / 160.f, 1.f, 1.f, 1.f, 0.f, 0.f};
        const f32 shift = policy.EdgeShift(box, 0.75f);
        const f32 seen = -(box.bottom + shift) * 0.75f * (640.f / 3.f);
        CHECK(std::abs(seen - (640.f / 3.f - 8.f)) < 0.01f);
        CHECK(policy.EdgeShift(box, 1.f) == 0.f);
        DrawBox deep = box;
        deep.min_w = deep.max_w = 5.f;
        CHECK(policy.EdgeShift(deep, 0.75f) == 0.f);

        // Touches: where it is seen, not where it was, the rest as it is
        const f32 past = 160.f / 3.f;
        const auto touch = [&](FieldScene scene, f32 x, f32 y) {
            return edges.TouchX(scene, x, y, 4.f / 3.f);
        };
        CHECK(std::abs(touch(FieldScene::World, 280.f + past, 20.f) - 280.f) < 0.01f);
        CHECK(touch(FieldScene::World, 300.f, 20.f) == 271.f);
        CHECK(touch(FieldScene::World, 300.f, 60.f) == 300.f);
        CHECK(touch(FieldScene::World, 20.f, 60.f) == 20.f);
        CHECK(std::abs(touch(FieldScene::Menu, 20.f - past, 60.f) - 20.f) < 0.01f);
        CHECK(touch(FieldScene::Menu, 120.f, 60.f) == 150.f);
        CHECK(std::abs(touch(FieldScene::Menu, 20.f - past, 200.f) - 20.f) < 0.01f);
        CHECK(std::abs(touch(FieldScene::Menu, 200.f + past, 200.f) - 200.f) < 0.01f);
        CHECK(touch(FieldScene::Match, 20.f - past, 60.f) == 20.f - past);
        CHECK(edges.TouchX(FieldScene::World, 300.f, 20.f, 1.f) == 300.f);

        policy.Reset();
        CHECK_FALSE(policy.FieldEdges().HasAny(FieldScene::Menu));
    }

    SECTION("The field's layout puts the screens in each other's place") {
        // 16:9 above 4:3, as a layout with both would have them
        Layout::FramebufferLayout layout{1920, 2160, true, true, {0, 0, 1920, 1080},
                                         {240, 1080, 1680, 2160}, true};
        layout.render_3d_mode = Settings::StereoRenderOption::Off;
        const Layout::FramebufferLayout cropped = Layout::FieldLayout(layout, true);
        CHECK(cropped.bottom_screen == layout.top_screen);
        CHECK(cropped.top_screen == layout.bottom_screen);
        CHECK(std::abs(Layout::FieldWidening(layout) - 4.f / 3.f) < 0.001f);

        // The whole map: 5:3 in the middle of the 4:3 place
        const Layout::FramebufferLayout whole = Layout::FieldLayout(layout, false);
        CHECK(whole.top_screen.GetWidth() == 1440);
        CHECK(whole.top_screen.GetHeight() == 864);
        CHECK(whole.top_screen.top == 1080 + 108);

        // What a match's panel is drawn for: that place, whatever its shape
        CHECK(std::abs(Layout::FieldPanelRatio(layout) - 4.f / 3.f) < 0.001f);
        layout.bottom_screen = {0, 1080, 1920, 2160};
        CHECK(std::abs(Layout::FieldPanelRatio(layout) - 16.f / 9.f) < 0.001f);
        layout.bottom_screen = {240, 1080, 1680, 2160};

        // A display that has one screen gets the other, and touches with it
        layout.bottom_screen_enabled = false;
        CHECK_FALSE(layout.IsWithinTouchscreen(960, 540));
        CHECK(Layout::FieldLayout(layout, true).IsWithinTouchscreen(960, 540));
        CHECK_FALSE(Layout::FieldLayout(layout, true).top_screen_enabled);
    }

    SECTION("A strip from side to side of the bottom screen is told from a fade") {
        WideScreenPolicy policy;
        RegsInternal regs{};
        ShaderSetup vs_setup{};
        regs.rasterizer.viewport_size_x.Assign(ToF24Raw(120.f));
        regs.rasterizer.viewport_size_y.Assign(ToF24Raw(160.f));
        regs.texturing.main_config.texture0_enable.Assign(1);
        regs.texturing.texture0.width.Assign(256);
        regs.texturing.texture0.height.Assign(64);
        regs.pipeline.num_vertices = 4;
        policy.ParseConfig("field = bottom\nfield_flag = 100 200\nmatch_flag = 300 200\n");
        policy.SetBottomFactor(0.75f);
        // (On its side, as it is stored: left to right is up)
        const DrawBox strip{0.667f, 1.f, -1.f, 1.f, 1.f, 1.f, 1.f, 0.f, 0.f};
        const DrawBox fade{-1.f, 1.f, -1.f, 1.f, 1.f, 1.f, 1.f, 0.f, 0.f};
        const auto is_strip = [&](FieldScene scene, const DrawBox& what) {
            policy.Field().SetDrawn(scene);
            const WideScales scales = policy.Decide(
                regs, vs_setup, [] { return false; },
                [&](DrawBox& box) {
                    box = what;
                    return true;
                });
            CHECK((scene == FieldScene::None || scales.flat == 1.f));
            return policy.IsStrip();
        };
        CHECK(is_strip(FieldScene::Match, strip));
        CHECK_FALSE(is_strip(FieldScene::Match, fade));
        CHECK(is_strip(FieldScene::World, strip));
        CHECK_FALSE(is_strip(FieldScene::None, strip));

        // The top screen's draws are laid out anew in a match, for a place of another shape
        regs.rasterizer.viewport_size_y.Assign(ToF24Raw(200.f));
        policy.Field().SetDrawn(FieldScene::Match);
        CHECK_FALSE(policy.IsMatchPanelDraw(regs));
        policy.MatchLayout().SetPlaceRatio(4.f / 3.f);
        CHECK(policy.IsMatchPanelDraw(regs));
        policy.Field().SetDrawn(FieldScene::World);
        CHECK_FALSE(policy.IsMatchPanelDraw(regs));
        regs.rasterizer.viewport_size_y.Assign(ToF24Raw(160.f));
        policy.Field().SetDrawn(FieldScene::Match);
        CHECK_FALSE(policy.IsMatchPanelDraw(regs));
    }

    SECTION("Over the bottom screen only a plain colour is stretched") {
        WideScreenPolicy policy;
        RegsInternal regs{};
        ShaderSetup vs_setup{};
        regs.rasterizer.viewport_size_x.Assign(ToF24Raw(120.f));
        regs.rasterizer.viewport_size_y.Assign(ToF24Raw(160.f));
        regs.pipeline.num_vertices = 4;
        policy.ParseConfig("field = bottom\nfield_flag = 100 200\nmatch_flag = 300 200\n");
        policy.SetBottomFactor(0.75f);
        const auto flat = [&](FieldScene scene, f32 reach, u32 width, u32 height,
                              f32 low = -1.f) {
            policy.Field().SetDrawn(scene);
            regs.texturing.main_config.texture0_enable.Assign(width != 0);
            regs.texturing.texture0.width.Assign(width);
            regs.texturing.texture0.height.Assign(height);
            return policy
                .Decide(
                    regs, vs_setup, [] { return false; },
                    [&](DrawBox& box) {
                        box = {low, 1.f, -1.f, 1.f, reach, 1.f, 1.f, 0.f, 0.f, reach};
                        return true;
                    })
                .flat;
        };
        for (const FieldScene scene : {FieldScene::World, FieldScene::Menu, FieldScene::Match}) {
            // A fade, with a tile of its colour or none
            CHECK(flat(scene, 1.f, 16, 16) == 1.f);
            CHECK_FALSE(policy.IsWholePicture());
            CHECK(flat(scene, 1.f, 0, 0) == 1.f);
            CHECK_FALSE(policy.IsWholePicture());
            // A photo: PicaCore::DrawPlaced gives it its place
            CHECK(flat(scene, 1.f, 512, 256) == 1.f);
            CHECK(policy.IsWholePicture());
            CHECK_FALSE(policy.IsStrip());
            // The grass of a pitch that reaches past the screen: as wide as the rest of the pitch
            CHECK(flat(scene, 2.274f, 128, 256) == 0.75f);
            CHECK_FALSE(policy.IsWholePicture());
            // The same where the pitch ends half way up, and a picture that does
            CHECK(flat(scene, 2.724f, 128, 256, 0.333f) == 0.75f);
            CHECK_FALSE(policy.IsStrip());
            CHECK(flat(scene, 1.f, 512, 128, 0.f) == 1.f);
            CHECK(policy.IsStrip());
            CHECK_FALSE(policy.IsWholePicture());
        }
        CHECK(flat(FieldScene::None, 1.f, 512, 256) == 1.f);
        CHECK_FALSE(policy.IsWholePicture());
        // Nothing to do on a display of the screen's own shape
        policy.SetBottomFactor(1.f);
        CHECK(flat(FieldScene::World, 1.f, 512, 256) == 1.f);
        CHECK_FALSE(policy.IsWholePicture());
    }

    SECTION("What covers the bottom screen in several pieces is stretched as one") {
        WideScreenPolicy policy;
        RegsInternal regs{};
        ShaderSetup vs_setup{};
        regs.rasterizer.viewport_size_x.Assign(ToF24Raw(120.f));
        regs.rasterizer.viewport_size_y.Assign(ToF24Raw(160.f));
        regs.texturing.main_config.texture0_enable.Assign(1);
        policy.ParseConfig("field = bottom\nfield_flag = 100 200\nmatch_flag = 300 200\n");
        policy.SetBottomFactor(0.75f);
        policy.Field().SetDrawn(FieldScene::World);
        // (On its side, as it is stored: left to right is up, bottom to top from right to left)
        const auto flat = [&](u32 address, u32 size, f32 low, f32 high, f32 reach, u32 vertices) {
            regs.texturing.texture0.address.Assign(address);
            regs.texturing.texture0.width.Assign(size);
            regs.texturing.texture0.height.Assign(16);
            regs.pipeline.num_vertices = vertices;
            return policy
                .Decide(
                    regs, vs_setup, [] { return false; },
                    [&](DrawBox& box) {
                        box = {low, high, -1.f, -0.15f, reach, 1.f, 1.f, 0.f, 0.f, reach};
                        return true;
                    })
                .flat;
        };
        constexpr u32 BOLT = 0x1000;
        // A small plain piece keeps its shape, and so does a bar at the side of the screen
        CHECK(flat(BOLT, 8, -1.f, -0.454f, 1.057f, 4) == 0.75f);
        CHECK(flat(BOLT, 8, -1.f, 1.f, 1.f, 4) == 0.75f);
        CHECK(flat(BOLT, 8, -1.f, -0.454f, 1.057f, 4) == 0.75f);
        // One from top to bottom and past the side: what has its texture goes with it, large or small
        CHECK(flat(BOLT, 8, -1.f, 1.f, 1.057f, 4) == 1.f);
        CHECK(flat(BOLT, 8, -1.f, -0.454f, 1.057f, 4) == 1.f);
        CHECK(flat(BOLT, 8, 0.f, 0.f, 0.f, 12) == 1.f);
        CHECK(flat(BOLT + 0x100, 8, -1.f, -0.454f, 1.057f, 4) == 0.75f);
        // A picture is never such a piece
        CHECK(flat(BOLT + 0x200, 64, -1.f, 1.f, 1.057f, 4) == 0.75f);
        // It may swing back for a while
        CHECK(flat(BOLT, 8, -1.f, 1.f, 1.02f, 4) == 1.f);
        for (u32 i = 0; i < 20; ++i) {
            flat(BOLT, 8, -1.f, 1.f, 1.02f, 4);
            policy.FieldEffect().EndPicture();
        }
        // Pictures nothing is drawn for leave it as it is, others without it end it
        for (u32 i = 0; i < 20; ++i) {
            policy.FieldEffect().EndPicture();
        }
        CHECK(flat(BOLT, 8, -1.f, -0.454f, 1.057f, 4) == 1.f);
        for (u32 i = 0; i <= FieldEffectPolicy::Thresholds::PICTURES_KEPT; ++i) {
            flat(BOLT + 0x100, 8, -1.f, -0.454f, 1.057f, 4);
            policy.FieldEffect().EndPicture();
        }
        CHECK(flat(BOLT, 8, -1.f, -0.454f, 1.057f, 4) == 0.75f);
    }

    SECTION("A backdrop made of one quarter four times covers the whole bottom screen") {
        FieldEffectPolicy effect;
        constexpr u32 BLUR = 0x1000;
        // The first one ever is not known yet, the others are
        CHECK_FALSE(effect.NoteQuarter(BLUR, -1.f, 0.f, -1.f, 0.f));
        CHECK(effect.NoteQuarter(BLUR, -1.f, 0.f, 0.f, 1.f));
        CHECK(effect.NoteQuarter(BLUR, 0.f, 1.f, -1.f, 0.f));
        effect.NoteDraw();
        effect.EndPicture();
        CHECK(effect.NoteQuarter(BLUR, -1.f, 0.f, -1.f, 0.f));
        // Not a piece of another size, nor a photo with a texture for each quarter
        CHECK_FALSE(effect.NoteQuarter(BLUR, -1.f, 0.2f, -1.f, 0.f));
        CHECK_FALSE(effect.NoteQuarter(BLUR + 0x100, -1.f, 0.f, -1.f, 0.f));
        CHECK_FALSE(effect.NoteQuarter(BLUR + 0x200, -1.f, 0.f, 0.f, 1.f));
        CHECK_FALSE(effect.NoteQuarter(BLUR + 0x300, 0.f, 1.f, -1.f, 0.f));
        // Some pictures without it and it is over; the same corner again does not bring it back
        for (u32 i = 0; i <= FieldEffectPolicy::Thresholds::PICTURES_KEPT; ++i) {
            effect.NoteDraw();
            effect.EndPicture();
        }
        CHECK_FALSE(effect.NoteQuarter(BLUR, -1.f, 0.f, -1.f, 0.f));
        CHECK_FALSE(effect.NoteQuarter(BLUR, -1.f, 0.f, -1.f, 0.f));
    }

    SECTION("A band that runs across the bottom screen reaches both sides") {
        using Piece = FieldEffectPolicy::BandPiece;
        constexpr f32 REACH = 4.f / 3.f;
        FieldEffectPolicy effect;
        const auto pair = [&](f32 left, u32 second_texture = 0x1000) {
            effect.EndPicture();
            CHECK(effect.NoteBand(Piece{0x1000, left, left + 2.f, 0.2f, 0.6f}, REACH) == 0.f);
            return effect.NoteBand(Piece{second_texture, left + 2.f, left + 4.f, 0.2f, 0.6f}, REACH);
        };
        // Enough of it at both sides; at the right it ends short; at the left it does
        CHECK(pair(-1.75f) == 0.f);
        CHECK(pair(-2.75f) == 2.f);
        CHECK(pair(-1.125f) == -4.f);
        // On its way in it is left alone, and so are two other pieces side by side
        CHECK(pair(-0.5f) == 0.f);
        CHECK(pair(-2.75f, 0x2000) == 0.f);
        // The other way round
        effect.EndPicture();
        CHECK(effect.NoteBand(Piece{0x1000, -0.75f, 1.25f, 0.2f, 0.6f}, REACH) == 0.f);
        CHECK(effect.NoteBand(Piece{0x1000, -2.75f, -0.75f, 0.2f, 0.6f}, REACH) == 4.f);
        // One piece alone
        effect.EndPicture();
        CHECK(effect.NoteBand(Piece{0x1000, -0.75f, 1.25f, 0.2f, 0.6f}, REACH) == 0.f);
    }

    SECTION("A match's panel is laid out for the shape of its place") {
        using Box = MatchLayoutPolicy::Box;
        using Placement = MatchLayoutPolicy::Placement;
        MatchLayoutPolicy layout;
        CHECK_FALSE(layout.IsOtherShape());
        layout.SetPlaceRatio(4.f / 3.f);
        CHECK(layout.IsOtherShape());
        const auto near = [](f32 a, f32 b) { return std::abs(a - b) < 1e-5f; };

        // The backdrop fills the place; a piece keeps its shape about the middle
        CHECK(layout.Place(Box{-1.f, 1.f, -1.f, 1.05f}) == Placement{});
        const Placement face = layout.Place(Box{0.57f, 0.89f, 0.342f, 0.875f});
        CHECK(face.scale_x == 1.f);
        CHECK(near(face.scale_y, 0.8f));
        CHECK(face.offset_y == 0.f);
        // A backdrop in quarters fills it too, if it is a plain colour
        const Box quarter{-1.f, 0.f, -1.05f, 0.f};
        CHECK(layout.Place(quarter, true) == Placement{});
        CHECK(layout.Place(Box{0.f, 1.05f, 0.f, 1.05f}, true) == Placement{});
        CHECK(near(layout.Place(quarter).scale_y, 0.8f));
        CHECK(near(layout.Place(Box{-0.5f, 0.5f, -1.f, 0.f}, true).scale_y, 0.8f));
        CHECK(near(layout.Place(Box{-1.f, 0.f, -0.5f, 0.5f}, true).scale_y, 0.8f));
        // One waiting past an edge stays out of view
        CHECK(layout.Place(Box{-0.1f, 0.1f, 1.f, 1.2f}) == Placement{});

        // The scoreboard's frame takes what is on it along to the edge, and nothing else
        const Box digit{-0.3f, -0.25f, 0.808f, 0.975f};
        CHECK(layout.Place(digit).offset_y == 0.f);
        layout.NotePiece(Box{0.06f, 0.89f, 0.667f, 1.f}); // (off the middle)
        layout.NotePiece(Box{-0.3f, 0.3f, 0.3f, 1.f});    // (too far down)
        CHECK(layout.Place(digit).offset_y == 0.f);
        const Box frame{-0.4f, 0.4f, 0.75f, 1.f};
        layout.NotePiece(frame);
        CHECK(near(layout.Place(frame).offset_y, 0.2f));
        CHECK(near(layout.Place(digit).offset_y, 0.2f));
        CHECK(layout.Place(Box{0.57f, 0.89f, 0.8f, 0.9f}).offset_y == 0.f);
        CHECK(layout.Place(Box{-0.1f, 0.1f, 0.6f, 0.9f}).offset_y == 0.f);
        layout.EndPicture();
        CHECK(layout.Place(digit).offset_y == 0.f);

        // A wider place: the same across, and what goes from side to side still does
        layout.SetPlaceRatio(16.f / 9.f);
        CHECK(near(layout.Place(digit).scale_x, 15.f / 16.f));
        CHECK(layout.Place(digit).scale_y == 1.f);
        CHECK(layout.Place(Box{-1.f, 1.f, 0.f, 0.2f}) == Placement{});

        layout.Reset();
        CHECK_FALSE(layout.IsOtherShape());
    }

    SECTION("Decide preserves bottom screen, full-screen fades, and GPU-texture filters") {
        WideScreenPolicy policy;
        RegsInternal regs{};
        ShaderSetup vs_setup{};
        vs_setup.uniforms = MakeProjectionUniforms(0, 0.f, 2.0f, 1.2f, 0.f, -1.f);
        vs_setup.uniforms_epoch = 1;

        // Top screen viewport: 240x400 (half 120x200 at origin 0,0).
        regs.rasterizer.viewport_size_x.Assign(ToF24Raw(120.f));
        regs.rasterizer.viewport_size_y.Assign(ToF24Raw(200.f));
        regs.rasterizer.viewport_corner.x.Assign(0);
        regs.rasterizer.viewport_corner.y.Assign(0);
        regs.pipeline.num_vertices = 24;

        // Factor 1.0 -> identity fast path.
        policy.SetFactor(1.f);
        CHECK(policy.Decide(regs, vs_setup, [] { return false; }, [](DrawBox&) { return false; }) ==
              WideScales{});
        CHECK_FALSE(policy.DrawsWide());

        // Factor 15/16 (16:9) -> perspective y and flat HUD both scaled.
        constexpr f32 factor = 15.f / 16.f;
        policy.SetFactor(factor);
        const WideScales hud =
            policy.Decide(regs, vs_setup, [] { return false; }, [](DrawBox&) { return false; });
        CHECK(policy.DrawsWide());
        CHECK(hud.x == 1.f);
        CHECK(hud.y == factor);
        CHECK(hud.flat == factor);

        // Draw sampling a GPU-produced texture leaves flat unscaled (post-process filter).
        const WideScales filter =
            policy.Decide(regs, vs_setup, [] { return true; }, [](DrawBox&) { return false; });
        CHECK(filter.y == factor);
        CHECK(filter.flat == 1.f);

        // Small quad spanning full screen height leaves flat unscaled (fade/background).
        regs.pipeline.num_vertices = 4;
        const WideScales fade = policy.Decide(
            regs, vs_setup, [] { return false; },
            [](DrawBox& box) {
                box = {-1.f, 1.f, -1.f, 1.f};
                return true;
            });
        CHECK(fade.y == factor);
        CHECK(fade.flat == 1.f);

        // Bottom screen viewport (240x320 -> half 120x160) is untouched even with 5:3 uniforms left over.
        regs.rasterizer.viewport_size_x.Assign(ToF24Raw(120.f));
        regs.rasterizer.viewport_size_y.Assign(ToF24Raw(160.f));
        const WideScales bottom =
            policy.Decide(regs, vs_setup, [] { return false; }, [](DrawBox&) { return false; });
        CHECK(bottom == WideScales{});
    }

    SECTION("Decide leaves full-screen screen-parallel perspective overlays unsqueezed with guards") {
        WideScreenPolicy policy;
        RegsInternal regs{};
        ShaderSetup vs_setup{};
        vs_setup.uniforms = MakeProjectionUniforms(0, 0.f, 2.0f, 1.2f, 0.f, -1.f);
        vs_setup.uniforms_epoch = 1;

        regs.rasterizer.viewport_size_x.Assign(ToF24Raw(120.f));
        regs.rasterizer.viewport_size_y.Assign(ToF24Raw(200.f));
        regs.rasterizer.viewport_corner.x.Assign(0);
        regs.rasterizer.viewport_corner.y.Assign(0);
        regs.pipeline.num_vertices = 6;
        regs.lighting.disable.Assign(1);
        regs.framebuffer.output_merger.depth_write_enable.Assign(0);

        constexpr f32 factor = 15.f / 16.f;
        policy.SetFactor(factor);

        const DrawBox fe_overlay{-1.f, 1.f, -1.f, 1.f, 1.033f, 600.f, 600.f, -0.4167f, -0.4167f};

        // Positive case: unlit, non-depth-writing, screen-parallel full-screen quad at w=600.
        const WideScales overlay = policy.Decide(
            regs, vs_setup, [] { return false; },
            [&](DrawBox& box) {
                box = fe_overlay;
                return true;
            });
        CHECK(overlay == WideScales{1.f, 1.f, 1.f});

        // Guard: lighting enabled -> keep perspective scale.
        regs.lighting.disable.Assign(0);
        const WideScales lit = policy.Decide(
            regs, vs_setup, [] { return false; },
            [&](DrawBox& box) {
                box = fe_overlay;
                return true;
            });
        CHECK(lit.y == factor);
        regs.lighting.disable.Assign(1);

        // Positive case: depth_write_enable set while depth_test_enable is off (NW4C / MK7 fade
        // overlays leave depth_write_enable dirty with depth testing disabled, so no depth is
        // written).
        regs.framebuffer.output_merger.depth_test_enable.Assign(0);
        regs.framebuffer.output_merger.depth_write_enable.Assign(1);
        const WideScales ztest_off = policy.Decide(
            regs, vs_setup, [] { return false; },
            [&](DrawBox& box) {
                box = fe_overlay;
                return true;
            });
        CHECK(ztest_off == WideScales{1.f, 1.f, 1.f});

        // Guard: depth test and depth write both enabled -> keep perspective scale.
        regs.framebuffer.output_merger.depth_test_enable.Assign(1);
        regs.framebuffer.output_merger.depth_write_enable.Assign(1);
        const WideScales depth_write = policy.Decide(
            regs, vs_setup, [] { return false; },
            [&](DrawBox& box) {
                box = fe_overlay;
                return true;
            });
        CHECK(depth_write.y == factor);
        regs.framebuffer.output_merger.depth_test_enable.Assign(0);
        regs.framebuffer.output_merger.depth_write_enable.Assign(0);

        // Guard: varying clip W (tilted 3D plane) -> keep perspective scale.
        DrawBox tilted = fe_overlay;
        tilted.min_w = 590.f;
        tilted.max_w = 610.f;
        CHECK(policy.Decide(regs, vs_setup, [] { return false; },
                            [&](DrawBox& box) {
                                box = tilted;
                                return true;
                            })
                  .y == factor);

        // Guard: varying NDC Z -> keep perspective scale.
        DrawBox sloped_z = fe_overlay;
        sloped_z.max_z = -0.40f;
        CHECK(policy.Decide(regs, vs_setup, [] { return false; },
                            [&](DrawBox& box) {
                                box = sloped_z;
                                return true;
                            })
                  .y == factor);

        // Guard: oversized close-up 3D wall (unclamped |NDC| > OVERLAY_MAX_NDC) -> keep scale.
        DrawBox close_wall = fe_overlay;
        close_wall.max_abs_ndc = 3.5f;
        CHECK(policy.Decide(regs, vs_setup, [] { return false; },
                            [&](DrawBox& box) {
                                box = close_wall;
                                return true;
                            })
                  .y == factor);

        // Guard: does not cover all 4 edges (e.g. horizontal band only) -> keep perspective scale.
        DrawBox partial = fe_overlay;
        partial.left = -0.5f;
        CHECK(policy.Decide(regs, vs_setup, [] { return false; },
                            [&](DrawBox& box) {
                                box = partial;
                                return true;
                            })
                  .y == factor);

        // Guard: unpopulated min_w (0) -> keep perspective scale.
        const DrawBox unpopulated{-1.f, 1.f, -1.f, 1.f};
        CHECK(policy.Decide(regs, vs_setup, [] { return false; },
                            [&](DrawBox& box) {
                                box = unpopulated;
                                return true;
                            })
                  .y == factor);
    }

    SECTION("Decide leaves corner scratchpad clear quads unsqueezed with guards") {
        WideScreenPolicy policy;
        RegsInternal regs{};
        ShaderSetup vs_setup{};
        vs_setup.uniforms = MakeProjectionUniforms(0, 0.f, 2.0f, 1.2f, 0.f, -1.f);
        vs_setup.uniforms_epoch = 1;

        regs.rasterizer.viewport_size_x.Assign(ToF24Raw(120.f));
        regs.rasterizer.viewport_size_y.Assign(ToF24Raw(200.f));
        regs.rasterizer.viewport_corner.x.Assign(0);
        regs.rasterizer.viewport_corner.y.Assign(0);
        regs.pipeline.num_vertices = 6;
        regs.lighting.disable.Assign(1);
        auto& om = regs.framebuffer.output_merger;
        om.depth_test_enable.Assign(0);
        om.depth_write_enable.Assign(1);
        om.alpha_test.enable.Assign(0);
        om.stencil_test.enable.Assign(0);
        om.red_enable.Assign(1);
        om.green_enable.Assign(1);
        om.blue_enable.Assign(1);
        om.alphablend_enable.Assign(1);
        om.alpha_blending.blend_equation_rgb.Assign(FramebufferRegs::BlendEquation::Add);
        om.alpha_blending.factor_source_rgb.Assign(FramebufferRegs::BlendFactor::One);
        om.alpha_blending.factor_dest_rgb.Assign(FramebufferRegs::BlendFactor::Zero);

        constexpr f32 factor = 15.f / 16.f;
        policy.SetFactor(factor);

        // Fire Emblem [0..114, 0..102] bloom scratchpad clear anchored at (0, 0).
        const DrawBox corner_clear{-1.f, -0.05f, -1.f, -0.49f, 1.f, 1.f, 1.f, 0.f, 0.f};

        CHECK(policy.Decide(regs, vs_setup, [] { return false; },
                            [&](DrawBox& box) {
                                box = corner_clear;
                                return true;
                            })
                  .flat == 1.f);

        // Guard: depth test enabled -> keep HUD squeeze.
        om.depth_test_enable.Assign(1);
        CHECK(policy.Decide(regs, vs_setup, [] { return false; },
                            [&](DrawBox& box) {
                                box = corner_clear;
                                return true;
                            })
                  .flat == factor);
        om.depth_test_enable.Assign(0);

        // Guard: depth write disabled -> keep HUD squeeze.
        om.depth_write_enable.Assign(0);
        CHECK(policy.Decide(regs, vs_setup, [] { return false; },
                            [&](DrawBox& box) {
                                box = corner_clear;
                                return true;
                            })
                  .flat == factor);
        om.depth_write_enable.Assign(1);

        // Guard: translucent alpha blend -> keep HUD squeeze.
        om.alpha_blending.factor_source_rgb.Assign(FramebufferRegs::BlendFactor::SourceAlpha);
        om.alpha_blending.factor_dest_rgb.Assign(
            FramebufferRegs::BlendFactor::OneMinusSourceAlpha);
        CHECK(policy.Decide(regs, vs_setup, [] { return false; },
                            [&](DrawBox& box) {
                                box = corner_clear;
                                return true;
                            })
                  .flat == factor);
        om.alpha_blending.factor_source_rgb.Assign(FramebufferRegs::BlendFactor::One);
        om.alpha_blending.factor_dest_rgb.Assign(FramebufferRegs::BlendFactor::Zero);

        // Guard: textured quad -> keep HUD squeeze (GPU textures use takes_gpu_picture).
        regs.texturing.main_config.texture0_enable.Assign(1);
        CHECK(policy.Decide(regs, vs_setup, [] { return false; },
                            [&](DrawBox& box) {
                                box = corner_clear;
                                return true;
                            })
                  .flat == factor);
        regs.texturing.main_config.texture0_enable.Assign(0);

        // Guard: interior quad not flush against a viewport corner -> keep HUD squeeze.
        DrawBox interior = corner_clear;
        interior.bottom = -0.8f;
        CHECK(policy.Decide(regs, vs_setup, [] { return false; },
                            [&](DrawBox& box) {
                                box = interior;
                                return true;
                            })
                  .flat == factor);

        // Guard: non-flat w != 1 -> keep HUD squeeze.
        DrawBox persp = corner_clear;
        persp.min_w = 10.f;
        persp.max_w = 10.f;
        CHECK(policy.Decide(regs, vs_setup, [] { return false; },
                            [&](DrawBox& box) {
                                box = persp;
                                return true;
                            })
                  .flat == factor);
    }

    SECTION("Decide keeps flat == y on lit depth-using 3D meshes so vertices crossing w=1 never spike") {
        WideScreenPolicy policy;
        RegsInternal regs{};
        ShaderSetup vs_setup{};
        vs_setup.uniforms = MakeProjectionUniforms(0, 0.f, 2.0f, 1.2f, 0.f, -1.f);
        vs_setup.uniforms_epoch = 1;

        constexpr f32 factor = 15.f / 16.f;
        policy.SetFactor(factor);

        // 2x-vertical AA top screen (480x400 -> half 240x200), lit + depth-tested 3D mesh (e.g. Mario Golf Toad).
        regs.rasterizer.viewport_size_x.Assign(ToF24Raw(240.f));
        regs.rasterizer.viewport_size_y.Assign(ToF24Raw(200.f));
        regs.rasterizer.viewport_corner.x.Assign(0);
        regs.rasterizer.viewport_corner.y.Assign(0);
        regs.pipeline.num_vertices = 1896;
        regs.lighting.disable.Assign(0);
        regs.texturing.tev_stage0.color_op.Assign(TexturingRegs::TevStageConfig::Operation::Modulate);
        regs.texturing.tev_stage0.color_source1.Assign(
            TexturingRegs::TevStageConfig::Source::Texture0);
        regs.texturing.tev_stage0.color_source2.Assign(
            TexturingRegs::TevStageConfig::Source::PrimaryFragmentColor);
        regs.framebuffer.output_merger.depth_test_enable.Assign(1);
        regs.framebuffer.output_merger.depth_write_enable.Assign(1);

        const WideScales toad =
            policy.Decide(regs, vs_setup, [] { return false; }, [](DrawBox&) { return false; });
        CHECK(toad.x == 1.f);
        CHECK(toad.y == factor);
        CHECK(toad.flat == factor);

        // Verify WidenVertex is continuous across w = 1.0 (no horizontal spike).
        for (const f32 w : {0.999f, 1.0f, 1.001f}) {
            OutputVertex v{};
            v.pos = {f24::FromFloat32(0.25f), f24::FromFloat32(-0.85f), f24::FromFloat32(-0.9f),
                     f24::FromFloat32(w)};
            WideScreenPolicy::WidenVertex(toad, v);
            CHECK(std::abs(v.pos.y.ToFloat32() - (-0.85f * factor)) < 1e-3f);
        }

        // Lit depth-tested 3D mesh on 240x400 sampling a GPU shadow map or under hud=stretch.
        regs.rasterizer.viewport_size_x.Assign(ToF24Raw(120.f));
        const WideScales shadow_receiver =
            policy.Decide(regs, vs_setup, [] { return true; }, [](DrawBox&) { return false; });
        CHECK(shadow_receiver.y == factor);
        CHECK(shadow_receiver.flat == factor);

        policy.ParseConfig("hud = stretch\n");
        const WideScales stretched_hud_3d =
            policy.Decide(regs, vs_setup, [] { return false; }, [](DrawBox&) { return false; });
        CHECK(stretched_hud_3d.y == factor);
        CHECK(stretched_hud_3d.flat == factor);

        // Guard: unlit draw (e.g. 2D HUD / post-process filter) keeps flat = 1.0.
        regs.lighting.disable.Assign(1);
        const WideScales unlit_hud =
            policy.Decide(regs, vs_setup, [] { return false; }, [](DrawBox&) { return false; });
        CHECK(unlit_hud.flat == 1.f);

        // Guard: stale lighting.disable=0 with unlit TEV (e.g. PQ2 60x100 blur-bake corner quad
        // sampling the GPU framebuffer while leaving lighting enabled) must NOT clobber flat=1.0.
        {
            RegsInternal stale_lit = regs;
            stale_lit.texturing.tev_stage0.color_source2.Assign(
                TexturingRegs::TevStageConfig::Source::PrimaryColor);
            stale_lit.framebuffer.output_merger.depth_test_enable.Assign(1);
            stale_lit.framebuffer.output_merger.depth_write_enable.Assign(0);
            const WideScales gpu_corner_quad = policy.Decide(
                stale_lit, vs_setup, [] { return true; }, [](DrawBox&) { return false; });
            CHECK(gpu_corner_quad.y == factor);
            CHECK(gpu_corner_quad.flat == 1.f);
        }

        // Guard: lit draw with neither depth test nor depth write keeps flat = 1.0.
        regs.lighting.disable.Assign(0);
        regs.framebuffer.output_merger.depth_test_enable.Assign(0);
        regs.framebuffer.output_merger.depth_write_enable.Assign(0);
        const WideScales no_depth =
            policy.Decide(regs, vs_setup, [] { return true; }, [](DrawBox&) { return false; });
        CHECK(no_depth.flat == 1.f);

        // Guard: upright projection (axis 0 -> x scaled, y == 1.0) does not scale flat y.
        regs.framebuffer.output_merger.depth_test_enable.Assign(1);
        vs_setup.uniforms = MakeProjectionUniforms(0, 1.2f, 0.f, 0.f, 2.0f, -1.f);
        vs_setup.uniforms_epoch = 2;
        const WideScales upright =
            policy.Decide(regs, vs_setup, [] { return false; }, [](DrawBox&) { return false; });
        CHECK(upright.x == factor);
        CHECK(upright.y == 1.f);
        CHECK(upright.flat == 1.f);
    }

    SECTION("Decide preserves full-screen flat backgrounds and multi-quad blurs with stale 3D uniforms and lighting enabled") {
        WideScreenPolicy policy;
        RegsInternal regs{};
        ShaderSetup vs_setup{};
        // Stale 3D perspective projection left in uniforms while drawing 2D background/blur.
        vs_setup.uniforms = MakeProjectionUniforms(86, 0.f, 2.0f, 1.2f, 0.f, -1.f);
        vs_setup.uniforms_epoch = 1;

        constexpr f32 factor = 15.f / 16.f;
        policy.SetFactor(factor);

        regs.rasterizer.viewport_size_x.Assign(ToF24Raw(120.f));
        regs.rasterizer.viewport_size_y.Assign(ToF24Raw(200.f));
        regs.rasterizer.viewport_corner.x.Assign(0);
        regs.rasterizer.viewport_corner.y.Assign(0);
        // Persona Q2 leaves lighting enabled and depth_test_enable=1 (depth_write=0) on 2D draws.
        regs.lighting.disable.Assign(0);
        regs.framebuffer.output_merger.depth_test_enable.Assign(1);
        regs.framebuffer.output_merger.depth_write_enable.Assign(0);
        regs.pipeline.use_gs.Assign(PipelineRegs::UseGS::No);
        regs.pipeline.triangle_topology.Assign(PipelineRegs::TriangleTopology::List);

        // 1. 6-vertex full-screen flat background (w == 1.0) must NOT be clobbered by IsLitPerspectiveMesh.
        regs.pipeline.num_vertices = 6;
        const DrawBox flat_bg{-1.f, 1.f, -1.f, 1.f, 1.f, 1.f, 1.f, -0.5f, -0.5f};
        const WideScales bg = policy.Decide(
            regs, vs_setup, [] { return false; },
            [&](DrawBox& box) {
                box = flat_bg;
                return true;
            });
        CHECK(bg.y == factor);
        CHECK(bg.flat == 1.f);

        // Guard: 6-vertex lit 3D perspective wall (w == 600, TEV reads PrimaryFragmentColor) still
        // gets flat == y so w=1 crossing never spikes.
        RegsInternal lit_wall_regs = regs;
        lit_wall_regs.texturing.tev_stage0.color_op.Assign(
            TexturingRegs::TevStageConfig::Operation::Modulate);
        lit_wall_regs.texturing.tev_stage0.color_source1.Assign(
            TexturingRegs::TevStageConfig::Source::Texture0);
        lit_wall_regs.texturing.tev_stage0.color_source2.Assign(
            TexturingRegs::TevStageConfig::Source::PrimaryFragmentColor);
        const DrawBox persp_wall{-1.f, 1.f, -1.f, 1.f, 1.f, 600.f, 600.f, -0.5f, -0.5f};
        const WideScales wall = policy.Decide(
            lit_wall_regs, vs_setup, [] { return false; },
            [&](DrawBox& box) {
                box = persp_wall;
                return true;
            });
        CHECK(wall.y == factor);
        CHECK(wall.flat == factor);

        // 2. 120-vertex (20-quad) full-screen flat blur overlay (e.g. Persona Q2 draw 1) stretches with draw 0.
        regs.pipeline.num_vertices = 120;
        CHECK(WideScreenPolicy::MayBeMultiQuadFullScreenFlat(regs));
        const WideScales blur = policy.Decide(
            regs, vs_setup, [] { return false; }, [](DrawBox&) { return false; },
            [] { return true; });
        CHECK(blur.y == factor);
        CHECK(blur.flat == 1.f);

        // Rejection guard: depth_write_enable=1 rejects 3D meshes in O(1) without calling classifier.
        regs.framebuffer.output_merger.depth_write_enable.Assign(1);
        CHECK_FALSE(WideScreenPolicy::MayBeMultiQuadFullScreenFlat(regs));
        bool called = false;
        const WideScales depth_writer = policy.Decide(
            regs, vs_setup, [] { return false; }, [](DrawBox&) { return false; },
            [&] {
                called = true;
                return true;
            });
        CHECK_FALSE(called);
        CHECK(depth_writer.flat == factor);
        regs.framebuffer.output_merger.depth_write_enable.Assign(0);

        // Rejection guards: vertex count cap (>192) and non-multiple-of-6 vertex count.
        regs.pipeline.num_vertices = 498;
        CHECK_FALSE(WideScreenPolicy::MayBeMultiQuadFullScreenFlat(regs));
        regs.pipeline.num_vertices = 57;
        CHECK_FALSE(WideScreenPolicy::MayBeMultiQuadFullScreenFlat(regs));
    }

    SECTION("MultiQuadFlatClassifier distinguishes full-screen offset blurs from batched HUD sprites") {
        auto add_quad = [](WideScreenPolicy::MultiQuadFlatClassifier& c, f32 x0, f32 x1, f32 y0,
                           f32 y1, f32 w = 1.f) {
            c.BeginQuad();
            c.AddVertex(x0 * w, y0 * w, 0.f, w);
            c.AddVertex(x1 * w, y0 * w, 0.f, w);
            c.AddVertex(x1 * w, y1 * w, 0.f, w);
            c.AddVertex(x0 * w, y0 * w, 0.f, w);
            c.AddVertex(x1 * w, y1 * w, 0.f, w);
            c.AddVertex(x0 * w, y1 * w, 0.f, w);
            return c.FinishQuad();
        };

        // Positive: 20 offset full-screen quads (+/-15 guest px -> +/-0.125 NDC) like Persona Q2.
        {
            WideScreenPolicy::MultiQuadFlatClassifier c;
            bool ok = true;
            for (int i = 0; i < 20; ++i) {
                const f32 dx = (i % 2 == 0 ? 0.12f : -0.12f);
                const f32 dy = (i % 3 == 0 ? 0.08f : -0.08f);
                ok = ok && add_quad(c, -1.0f + dx, 1.0f + dx, -1.0f + dy, 1.0f + dy);
            }
            CHECK(ok);
            CHECK(c.CoversViewport());
        }

        // Reject: batched HUD sprites at opposite screen corners (overall union is full-screen,
        // but quad 0 fails span immediately).
        {
            WideScreenPolicy::MultiQuadFlatClassifier c;
            CHECK_FALSE(add_quad(c, -1.0f, -0.6f, -1.0f, -0.8f));
        }

        // Reject: thin full-screen border frame strip (spans Y fully, thin in X).
        {
            WideScreenPolicy::MultiQuadFlatClassifier c;
            CHECK_FALSE(add_quad(c, -1.0f, -0.9f, -1.0f, 1.0f));
        }

        // Reject: mixed batch (quad 0 full-screen + quad 1 HUD icon).
        {
            WideScreenPolicy::MultiQuadFlatClassifier c;
            CHECK(add_quad(c, -1.0f, 1.0f, -1.0f, 1.0f));
            CHECK_FALSE(add_quad(c, -0.8f, -0.5f, 0.7f, 0.9f));
        }

        // Reject: perspective quad (w != 1.0).
        {
            WideScreenPolicy::MultiQuadFlatClassifier c;
            CHECK_FALSE(add_quad(c, -1.0f, 1.0f, -1.0f, 1.0f, 10.f));
        }

        // Reject: oversized geometry (|NDC| > 1.35).
        {
            WideScreenPolicy::MultiQuadFlatClassifier c;
            CHECK_FALSE(add_quad(c, -2.0f, 2.0f, -2.0f, 2.0f));
        }

        // Positive: Persona Q2 draw 1 pattern (4 full-screen interior quads + 16 out-of-viewport
        // 10-pixel feathering skirt strips strictly outside [-1, 1]).
        {
            WideScreenPolicy::MultiQuadFlatClassifier c;
            bool ok = true;
            const std::array<std::pair<f32, f32>, 4> shifts{
                {{0.02f, 0.0125f}, {0.02f, -0.0075f}, {-0.0125f, -0.0075f}, {-0.0125f, 0.0125f}}};
            for (const auto& [dx, dy] : shifts) {
                const f32 x0 = -1.025f + dx;
                const f32 x1 = 1.025f + dx;
                const f32 y0 = -1.015f + dy;
                const f32 y1 = 1.015f + dy;
                ok = ok && add_quad(c, x0, x1, y0, y1);
                // 4 out-of-viewport feathering skirts framing the full-screen quad.
                ok = ok && add_quad(c, x1, x1 + 0.083f, y0 - 0.05f, y1 + 0.05f);
                ok = ok && add_quad(c, x0 - 0.083f, x1 + 0.083f, y0 - 0.05f, y0);
                ok = ok && add_quad(c, x0 - 0.083f, x0, y0 - 0.05f, y1 + 0.05f);
                ok = ok && add_quad(c, x0 - 0.083f, x1 + 0.083f, y1, y1 + 0.05f);
            }
            CHECK(ok);
            CHECK(c.CoversViewport());
        }

        // Reject: only out-of-viewport skirt quads (no full-screen interior quads) cannot cover viewport.
        {
            WideScreenPolicy::MultiQuadFlatClassifier c;
            CHECK(add_quad(c, 1.01f, 1.10f, -1.05f, 1.05f));
            CHECK(add_quad(c, -1.10f, -1.01f, -1.05f, 1.05f));
            CHECK_FALSE(c.CoversViewport());
        }

        // Reject: out-of-viewport skirt with non-flat w != 1.0 or |NDC| > MULTI_QUAD_MAX_ABS_NDC.
        {
            WideScreenPolicy::MultiQuadFlatClassifier c;
            CHECK_FALSE(add_quad(c, 1.01f, 1.10f, -1.05f, 1.05f, 5.f));
            CHECK_FALSE(add_quad(c, 1.01f, 1.50f, -1.05f, 1.05f));
        }

        // Reject: quads all shifted to one side so union fails to cover all 4 viewport edges.
        {
            WideScreenPolicy::MultiQuadFlatClassifier c;
            CHECK(add_quad(c, -0.85f, 1.15f, -1.0f, 1.0f));
            CHECK(add_quad(c, -0.82f, 1.18f, -1.0f, 1.0f));
            CHECK_FALSE(c.CoversViewport());
        }
    }

    SECTION("Flat-2D host-pixel snapping prevents 16:9 half-pixel atlas seams") {
        WideScreenPolicy policy;
        RegsInternal regs{};
        ShaderSetup vs_setup{};
        vs_setup.uniforms = MakeProjectionUniforms(0, 0.f, 2.0f, 1.2f, 0.f, -1.f);
        vs_setup.uniforms_epoch = 1;

        regs.rasterizer.viewport_size_x.Assign(ToF24Raw(120.f));
        regs.rasterizer.viewport_size_y.Assign(ToF24Raw(200.f));
        regs.rasterizer.viewport_corner.x.Assign(0);
        regs.rasterizer.viewport_corner.y.Assign(0);
        regs.pipeline.num_vertices = 24;
        regs.lighting.disable.Assign(1);

        constexpr f32 factor = 15.f / 16.f;
        policy.SetFactor(factor);

        // Positive: squeezed flat HUD draw on whole top screen enables snap_flat.
        const WideScales hud =
            policy.Decide(regs, vs_setup, [] { return false; }, [](DrawBox&) { return false; });
        CHECK(hud.flat == factor);
        CHECK(hud.snap_flat);

        // Rejection guards for snap_flat:
        // 1. GPU-produced texture post-process filter leaves flat == 1.0 -> snap_flat = false.
        const WideScales gpu_tex =
            policy.Decide(regs, vs_setup, [] { return true; }, [](DrawBox&) { return false; });
        CHECK(gpu_tex.flat == 1.f);
        CHECK_FALSE(gpu_tex.snap_flat);

        // 2. Full-screen flat overlay -> snap_flat = false.
        regs.pipeline.num_vertices = 6;
        const WideScales full_flat = policy.Decide(
            regs, vs_setup, [] { return false; },
            [](DrawBox& box) {
                box = {-1.f, 1.f, -1.f, 1.f, 1.f, 1.f, 1.f, 0.f, 0.f};
                return true;
            });
        CHECK(full_flat.flat == 1.f);
        CHECK_FALSE(full_flat.snap_flat);

        // 3. Lit depth-tested 3D mesh on whole top screen -> snap_flat = false (avoid snapping 3D
        // vertices crossing w == 1.0).
        {
            RegsInternal lit_regs = regs;
            lit_regs.pipeline.num_vertices = 120;
            lit_regs.lighting.disable.Assign(0);
            lit_regs.texturing.tev_stage0.color_op.Assign(
                TexturingRegs::TevStageConfig::Operation::Modulate);
            lit_regs.texturing.tev_stage0.color_source1.Assign(
                TexturingRegs::TevStageConfig::Source::Texture0);
            lit_regs.texturing.tev_stage0.color_source2.Assign(
                TexturingRegs::TevStageConfig::Source::PrimaryFragmentColor);
            lit_regs.framebuffer.output_merger.depth_test_enable.Assign(1);
            const WideScales mesh = policy.Decide(
                lit_regs, vs_setup, [] { return false; }, [](DrawBox&) { return false; });
            CHECK(mesh.flat == factor);
            CHECK_FALSE(mesh.snap_flat);
        }

        // 4. Bottom screen -> snap_flat = false.
        {
            RegsInternal bot_regs = regs;
            bot_regs.rasterizer.viewport_size_y.Assign(ToF24Raw(160.f));
            const WideScales bottom = policy.Decide(
                bot_regs, vs_setup, [] { return false; }, [](DrawBox&) { return false; });
            CHECK_FALSE(bottom.snap_flat);
        }

        // 5. hud = stretch -> flat == 1.0 -> snap_flat = false.
        {
            WideScreenPolicy stretched;
            stretched.SetFactor(factor);
            stretched.ParseConfig("hud = stretch\n");
            const WideScales s = stretched.Decide(
                regs, vs_setup, [] { return false; }, [](DrawBox&) { return false; });
            CHECK(s.flat == 1.f);
            CHECK_FALSE(s.snap_flat);
        }

        // FlatSnapHalfHeight validation: exact integer viewports pass, non-integer/disabled fail.
        CHECK(WideScreenPolicy::FlatSnapHalfHeight(hud, 0.f, 1600.f) == 800.f);
        CHECK(WideScreenPolicy::FlatSnapHalfHeight(hud, 0.f, 1800.f) == 900.f);
        CHECK(WideScreenPolicy::FlatSnapHalfHeight(hud, 0.f, 1601.f) == 0.f);
        CHECK(WideScreenPolicy::FlatSnapHalfHeight(hud, 0.5f, 1600.f) == 0.f);
        CHECK(WideScreenPolicy::FlatSnapHalfHeight(hud, 0.f, 0.f) == 0.f);
        CHECK(WideScreenPolicy::FlatSnapHalfHeight(hud, 0.f, -1600.f) == 0.f);
        CHECK(WideScreenPolicy::FlatSnapHalfHeight(
                  hud, 0.f, std::numeric_limits<f32>::quiet_NaN()) == 0.f);
        CHECK(WideScreenPolicy::FlatSnapHalfHeight(
                  hud, 0.f, std::numeric_limits<f32>::infinity()) == 0.f);
        CHECK(WideScreenPolicy::FlatSnapHalfHeight(WideScales{1.f, factor, factor, false}, 0.f,
                                                   1600.f) == 0.f);
        CHECK(WideScreenPolicy::FlatSnapHalfHeight(WideScales{1.f, factor, 1.f, true}, 0.f,
                                                   1600.f) == 0.f);

        // Fire Emblem Awakening dialogue box seam regression test at 4x (half_h = 800) in 16:9:
        // Q13 right edge (guest x = 30 -> ndc_y = +0.85) and Q16 right edge (guest x = 226 ->
        // ndc_y = -0.13) unsnapped land on exact Vulkan half-integer pixel centers (1437.5 and
        // 702.5). Snapping moves them to exact integer boundaries (1438.0 and 703.0), while
        // keeping adjacent quads sharing the same vertex watertight and leaving perspective
        // vertices untouched.
        const f32 half_h = WideScreenPolicy::FlatSnapHalfHeight(hud, 0.f, 1600.f);
        REQUIRE(half_h == 800.f);

        auto to_vk_y = [half_h](f32 ndc_y) { return (ndc_y + 1.f) * half_h; };

        OutputVertex q13_edge{};
        q13_edge.pos = {f24::FromFloat32(0.f), f24::FromFloat32(0.85f), f24::FromFloat32(0.f),
                        f24::FromFloat32(1.f)};
        OutputVertex q11_shared_edge = q13_edge;
        WideScreenPolicy::WidenVertex(hud, q13_edge, half_h);
        WideScreenPolicy::WidenVertex(hud, q11_shared_edge, half_h);
        CHECK(q13_edge.pos.y == q11_shared_edge.pos.y);
        const f32 q13_vk_y = to_vk_y(q13_edge.pos.y.ToFloat32());
        CHECK(std::abs(q13_vk_y - 1438.f) < 1e-2f);

        OutputVertex q16_edge{};
        q16_edge.pos = {f24::FromFloat32(0.f), f24::FromFloat32(-0.13f), f24::FromFloat32(0.f),
                        f24::FromFloat32(1.f)};
        WideScreenPolicy::WidenVertex(hud, q16_edge, half_h);
        const f32 q16_vk_y = to_vk_y(q16_edge.pos.y.ToFloat32());
        CHECK(std::abs(q16_vk_y - 703.f) < 1e-2f);

        // Perspective vertex (w != 1.0) must NOT be snapped.
        OutputVertex persp{};
        persp.pos = {f24::FromFloat32(0.f), f24::FromFloat32(0.85f * 10.f), f24::FromFloat32(0.f),
                     f24::FromFloat32(10.f)};
        WideScreenPolicy::WidenVertex(hud, persp, half_h);
        CHECK(std::abs(persp.pos.y.ToFloat32() - (0.85f * 10.f * factor)) < 1e-2f);

        // Reset clears factor-dependent runtime state cleanly.
        policy.Reset();
        CHECK_FALSE(policy.DrawsWide());
        CHECK(policy.GetScales() == WideScales{});
    }
}

TEST_CASE("ProgramAnalysis static bytecode walkers", "[video_core]") {
    SECTION("WalkUniformsRead tracks direct uniforms, IFU branches, LOOP ints, and indexed reads") {
        // Encode synthetic PICA instructions:
        //   0: IFU b0, dest=3, count=1 (if b0: run [1..3), else run [3..4))
        //   1: ADD r0, c5 (reg 0x25 in src1 bits [18:12])
        //   2: LOOP i2, dest=2
        //   3: ADD r0, c70 (reg 0x66 in src1 bits [18:12])
        //   4: END (opcode 0x22)
        const u32 ifu_b0 = (0x27u << 26) | (0u << 22) | (3u << 10) | 1u;
        const u32 add_c5 = (0x00u << 26) | ((0x20u + 5u) << 12);
        const u32 loop_i2 = (0x29u << 26) | (2u << 22) | (2u << 10);
        const u32 add_c70 = (0x00u << 26) | ((0x20u + 70u) << 12);
        const u32 end_op = (0x22u << 26);
        const std::array<u32, 5> code{ifu_b0, add_c5, loop_i2, add_c70, end_op};

        ProgramAnalysis::UniformSet set{};
        bool indexed = false;
        u32 ints = 0;

        // b0 == 1 -> takes [1..3): reads c5 and loop i2, skips c70.
        REQUIRE(ProgramAnalysis::WalkUniformsRead(code, 0, 1u, true, set, indexed, ints));
        CHECK((set[0] & (u64{1} << 5)) != 0);
        CHECK((set[1] & (u64{1} << (70 - 64))) == 0);
        CHECK(ints == (1u << 2));
        CHECK_FALSE(indexed);

        // b0 == 0 -> takes [3..4): reads c70, skips c5 and i2.
        REQUIRE(ProgramAnalysis::WalkUniformsRead(code, 0, 0u, true, set, indexed, ints));
        CHECK((set[0] & (u64{1} << 5)) == 0);
        CHECK((set[1] & (u64{1} << (70 - 64))) != 0);
        CHECK(ints == 0u);

        // by_bools == false -> walks both sides.
        REQUIRE(ProgramAnalysis::WalkUniformsRead(code, 0, 0u, false, set, indexed, ints));
        CHECK((set[0] & (u64{1} << 5)) != 0);
        CHECK((set[1] & (u64{1} << (70 - 64))) != 0);
        CHECK(ints == (1u << 2));

        // Indexed uniform read sets indexed_read.
        const u32 add_indexed = (0x00u << 26) | (1u << 19) | ((0x20u + 10u) << 12);
        const std::array<u32, 2> indexed_code{add_indexed, end_op};
        REQUIRE(ProgramAnalysis::WalkUniformsRead(indexed_code, 0, 0u, true, set, indexed, ints));
        CHECK(indexed);
    }

    SECTION("ComputeTemporariesReadFirst distinguishes written vs. read-before-write temps") {
        // Swizzle 0: dest mask all 4 components (0xF in bits [3:0]).
        const std::array<u32, 1> swizzles{0xFu};
        // 0: MOV r2, v0  -> writes all 4 components of r2 (dest = 0x12 in bits [25:21], src1 = v0)
        // 1: ADD r4, r2, r3 -> reads r2 (already written) and r3 (NOT written yet)
        // 2: END
        const u32 mov_r2_v0 = (0x13u << 26) | (0x12u << 21) | (0x00u << 12) | 0u;
        const u32 add_r4_r2_r3 =
            (0x00u << 26) | (0x14u << 21) | (0x12u << 12) | (0x13u << 7) | 0u;
        const u32 end_op = (0x22u << 26);
        const std::array<u32, 3> code{mov_r2_v0, add_r4_r2_r3, end_op};

        const u32 mask = ProgramAnalysis::ComputeTemporariesReadFirst(code, swizzles, 0);
        CHECK((mask & (1u << 2)) == 0);
        CHECK((mask & (1u << 3)) != 0);
    }
}

TEST_CASE("ListRepeatPolicy bottom-screen, role-move, prefix, and backoff helpers",
          "[video_core]") {
    using T = ListRepeatPolicy::Thresholds;

    // Bottom screen: 240x320 or 320x240 with up to +16 px margin; top screen 240x400 excluded.
    CHECK(ListRepeatPolicy::IsBottomScreen(Common::Rectangle<s32>{0, 320, 240, 0}));
    CHECK(ListRepeatPolicy::IsBottomScreen(Common::Rectangle<s32>{0, 328, 248, 0}));
    CHECK(ListRepeatPolicy::IsBottomScreen(Common::Rectangle<s32>{0, 240, 320, 0}));
    CHECK_FALSE(ListRepeatPolicy::IsBottomScreen(Common::Rectangle<s32>{0, 400, 240, 0}));
    CHECK_FALSE(ListRepeatPolicy::IsBottomScreen(Common::Rectangle<s32>{0, 340, 240, 0}));

    // Role-move acceptance: distance <= MOST_MOVED and size change <= new_size / 4.
    CHECK(ListRepeatPolicy::RoleMoveAcceptable(512, 4096, 4096));
    CHECK(ListRepeatPolicy::RoleMoveAcceptable(T::MOST_MOVED, 4000, 4000));
    CHECK_FALSE(ListRepeatPolicy::RoleMoveAcceptable(T::MOST_MOVED + 1, 4000, 4000));
    CHECK_FALSE(ListRepeatPolicy::RoleMoveAcceptable(128, 2000, 4000));

    // Prefix and min draw thresholds.
    CHECK_FALSE(ListRepeatPolicy::ShouldKeepPrefix(T::MIN_PREFIX - 1));
    CHECK(ListRepeatPolicy::ShouldKeepPrefix(T::MIN_PREFIX));
    CHECK_FALSE(ListRepeatPolicy::HasEnoughDrawsToKeep(T::MIN_KEPT_DRAWS - 1));
    CHECK(ListRepeatPolicy::HasEnoughDrawsToKeep(T::MIN_KEPT_DRAWS));

    // Backoff schedules: diff backoff kicks in at streak >= 2 and clamps at MAX_CHANGED_STREAK.
    CHECK(ListRepeatPolicy::NextRecordAfterDiff(100, 1) == 0);
    CHECK(ListRepeatPolicy::NextRecordAfterDiff(100, 2) == 104);
    CHECK(ListRepeatPolicy::NextRecordAfterDiff(100, 5) == 132);
    CHECK(ListRepeatPolicy::NextRecordAfterDiff(100, 20) == 100 + (u64{1} << T::MAX_CHANGED_STREAK));
    CHECK(ListRepeatPolicy::NextRecordAfterCheckFailure(100, 1) == 116);
    CHECK(ListRepeatPolicy::NextRecordAfterCheckFailure(100, 2) == 164);
}

TEST_CASE("TextureUsagePolicy identifies referenced vs unreferenced PICA texture units",
          "[video_core][pica_texture_usage]") {
    using Stage = TexturingRegs::TevStageConfig;
    using Source = Stage::Source;
    using Op = Stage::Operation;
    using TexType = TexturingRegs::TextureConfig::TextureType;

    auto make_base = [] {
        RegsInternal regs{};
        regs.lighting.disable.Assign(1);
        for (auto* stage : {&regs.texturing.tev_stage0, &regs.texturing.tev_stage1,
                            &regs.texturing.tev_stage2, &regs.texturing.tev_stage3,
                            &regs.texturing.tev_stage4, &regs.texturing.tev_stage5}) {
            stage->color_op.Assign(Op::Replace);
            stage->alpha_op.Assign(Op::Replace);
            stage->color_source1.Assign(Source::Previous);
            stage->alpha_source1.Assign(Source::Previous);
        }
        return regs;
    };

    // DQXI sky-dome case: texture0 enabled as 2D, but TEV stage 0 only uses PrimaryColor * Constant.
    {
        auto regs = make_base();
        regs.texturing.main_config.texture0_enable.Assign(1);
        regs.texturing.texture0.type.Assign(TexType::Texture2D);
        regs.texturing.tev_stage0.color_op.Assign(Op::Modulate);
        regs.texturing.tev_stage0.alpha_op.Assign(Op::Modulate);
        regs.texturing.tev_stage0.color_source1.Assign(Source::PrimaryColor);
        regs.texturing.tev_stage0.color_source2.Assign(Source::Constant);
        regs.texturing.tev_stage0.alpha_source1.Assign(Source::PrimaryColor);
        regs.texturing.tev_stage0.alpha_source2.Assign(Source::Constant);
        // Unused operand3 pointing at Texture0 must be ignored for 2-operand Modulate.
        regs.texturing.tev_stage0.color_source3.Assign(Source::Texture0);
        CHECK(TextureUsagePolicy::SampledUnits(regs) == 0u);
        CHECK_FALSE(TextureUsagePolicy::IsUnitSampled(regs, 0));
    }

    // Active TEV references in color, alpha, and 3-operand Lerp are detected accurately.
    {
        auto regs = make_base();
        regs.texturing.main_config.texture0_enable.Assign(1);
        regs.texturing.main_config.texture1_enable.Assign(1);
        regs.texturing.main_config.texture2_enable.Assign(1);
        regs.texturing.texture0.type.Assign(TexType::Texture2D);
        regs.texturing.tev_stage0.color_op.Assign(Op::Modulate);
        regs.texturing.tev_stage0.color_source1.Assign(Source::PrimaryColor);
        regs.texturing.tev_stage0.color_source2.Assign(Source::Texture1);
        regs.texturing.tev_stage1.alpha_op.Assign(Op::Lerp);
        regs.texturing.tev_stage1.alpha_source1.Assign(Source::Previous);
        regs.texturing.tev_stage1.alpha_source2.Assign(Source::Constant);
        regs.texturing.tev_stage1.alpha_source3.Assign(Source::Texture2);
        CHECK(TextureUsagePolicy::SampledUnits(regs) == ((1u << 1) | (1u << 2)));
        CHECK_FALSE(TextureUsagePolicy::IsUnitSampled(regs, 0));
        CHECK(TextureUsagePolicy::IsUnitSampled(regs, 1));
        CHECK(TextureUsagePolicy::IsUnitSampled(regs, 2));
    }

    // Disabled texture0 type rejects unit 0 even if referenced by TEV.
    {
        auto regs = make_base();
        regs.texturing.main_config.texture0_enable.Assign(1);
        regs.texturing.texture0.type.Assign(TexType::Disabled);
        regs.texturing.tev_stage0.color_source1.Assign(Source::Texture0);
        CHECK(TextureUsagePolicy::SampledUnits(regs) == 0u);
    }

    // Lighting bump mapping & shadow lookup mark bump_selector / shadow_selector when lighting is enabled.
    {
        auto regs = make_base();
        regs.texturing.main_config.texture0_enable.Assign(1);
        regs.texturing.main_config.texture1_enable.Assign(1);
        regs.texturing.texture0.type.Assign(TexType::Shadow2D);
        regs.lighting.disable.Assign(0);
        regs.lighting.config0.bump_mode.Assign(LightingRegs::LightingBumpMode::NormalMap);
        regs.lighting.config0.bump_selector.Assign(1);
        regs.lighting.config0.enable_shadow.Assign(1);
        regs.lighting.config0.shadow_selector.Assign(0);
        CHECK(TextureUsagePolicy::SampledUnits(regs) == ((1u << 0) | (1u << 1)));

        // Disabling lighting clears bump/shadow texture reads.
        regs.lighting.disable.Assign(1);
        CHECK(TextureUsagePolicy::SampledUnits(regs) == 0u);
    }

    // UsesFragmentLighting distinguishes genuinely lit draws from stale lighting.disable=0.
    {
        auto regs = make_base();
        regs.lighting.disable.Assign(0);
        regs.texturing.tev_stage0.color_op.Assign(Op::Modulate);
        regs.texturing.tev_stage0.color_source1.Assign(Source::PrimaryColor);
        regs.texturing.tev_stage0.color_source2.Assign(Source::Texture0);
        // Unused operand 3 must be ignored for 2-operand Modulate.
        regs.texturing.tev_stage0.color_source3.Assign(Source::PrimaryFragmentColor);
        CHECK_FALSE(TextureUsagePolicy::UsesFragmentLighting(regs));

        // Active diffuse / specular operands are detected.
        regs.texturing.tev_stage1.color_op.Assign(Op::Modulate);
        regs.texturing.tev_stage1.color_source1.Assign(Source::Previous);
        regs.texturing.tev_stage1.color_source2.Assign(Source::PrimaryFragmentColor);
        CHECK(TextureUsagePolicy::UsesFragmentLighting(regs));

        regs.texturing.tev_stage1.color_source2.Assign(Source::SecondaryFragmentColor);
        CHECK(TextureUsagePolicy::UsesFragmentLighting(regs));

        // Disabling hardware lighting overrides TEV references.
        regs.lighting.disable.Assign(1);
        CHECK_FALSE(TextureUsagePolicy::UsesFragmentLighting(regs));

        // Stage 0 Source::Previous hardware fallback to source3 is handled.
        auto stage0_fb = make_base();
        stage0_fb.lighting.disable.Assign(0);
        stage0_fb.texturing.tev_stage0.color_op.Assign(Op::Replace);
        stage0_fb.texturing.tev_stage0.color_source1.Assign(Source::Previous);
        stage0_fb.texturing.tev_stage0.color_source3.Assign(Source::PrimaryFragmentColor);
        CHECK(TextureUsagePolicy::UsesFragmentLighting(stage0_fb));
    }
}

TEST_CASE("ViewportEdgeCoverage verifies continuous 4-edge boundary coverage for large backdrops",
          "[video_core][viewport_cover]") {
    ViewportEdgeCoverage cov;
    constexpr f32 W = 480.f;
    constexpr f32 H = 400.f;

    // Full-screen two-triangle quad covering [0, W] x [0, H] passes all 4 edges.
    const std::array<Common::Vec2<f32>, 3> t0{{{0.f, 0.f}, {W, 0.f}, {W, H}}};
    const std::array<Common::Vec2<f32>, 3> t1{{{0.f, 0.f}, {W, H}, {0.f, H}}};
    cov.AddPolygon(t0.data(), t0.size(), W, H);
    cov.AddPolygon(t1.data(), t1.size(), W, H);
    CHECK(cov.CoversAllEdges(W, H));

    // Quad stopping 0.4 px short of the outer edge (covers pixel centers 0.5..W-0.5, NOT host subpixels)
    // must be rejected.
    cov.Reset();
    const std::array<Common::Vec2<f32>, 4> inset_quad{
        {{0.4f, 0.4f}, {W - 0.4f, 0.4f}, {W - 0.4f, H - 0.4f}, {0.4f, H - 0.4f}}};
    cov.AddPolygon(inset_quad.data(), inset_quad.size(), W, H);
    CHECK_FALSE(cov.CoversAllEdges(W, H));

    // Multi-triangle mesh tiling the edges with tiny sub-1e-3f clip seams passes; a real 0.2 px gap fails.
    cov.Reset();
    const std::array<Common::Vec2<f32>, 4> left_half{
        {{-10.f, -10.f}, {W * 0.5f, -10.f}, {W * 0.5f, H + 10.f}, {-10.f, H + 10.f}}};
    const std::array<Common::Vec2<f32>, 4> right_half_seam{
        {{W * 0.5f + 0.0005f, -10.f}, {W + 10.f, -10.f}, {W + 10.f, H + 10.f}, {W * 0.5f + 0.0005f, H + 10.f}}};
    cov.AddPolygon(left_half.data(), left_half.size(), W, H);
    cov.AddPolygon(right_half_seam.data(), right_half_seam.size(), W, H);
    CHECK(cov.CoversAllEdges(W, H));

    cov.Reset();
    const std::array<Common::Vec2<f32>, 4> right_half_gap{
        {{W * 0.5f + 0.2f, -10.f}, {W + 10.f, -10.f}, {W + 10.f, H + 10.f}, {W * 0.5f + 0.2f, H + 10.f}}};
    cov.AddPolygon(left_half.data(), left_half.size(), W, H);
    cov.AddPolygon(right_half_gap.data(), right_half_gap.size(), W, H);
    CHECK_FALSE(cov.CoversAllEdges(W, H));

    // Exceeding MAX_EDGE_SPANS conservatively reports not-exact until Reset().
    cov.Reset();
    for (std::size_t i = 0; i <= ViewportEdgeCoverage::Thresholds::MAX_EDGE_SPANS; ++i) {
        const std::array<Common::Vec2<f32>, 3> tiny{
            {{0.f, 0.f}, {1.f, 0.f}, {0.5f, 1.f}}};
        cov.AddPolygon(tiny.data(), tiny.size(), W, H);
    }
    CHECK_FALSE(cov.CoversAllEdges(W, H));
    cov.Reset();
    cov.AddPolygon(t0.data(), t0.size(), W, H);
    cov.AddPolygon(t1.data(), t1.size(), W, H);
    CHECK(cov.CoversAllEdges(W, H));
}

} // namespace
} // namespace Pica
