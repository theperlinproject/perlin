#include "../support/TempDirectory.hpp"
#include "client/systems/renderer/gpu/device/GpuFeatures.hpp"
#include "client/systems/renderer/gpu/device/DeviceRecovery.hpp"
#include "client/systems/renderer/gpu/device/PipelineList.hpp"

#include <gtest/gtest.h>

using perlin::gpu::GpuFeatures;

TEST(PipelineList, KeepsEveryStateAndDropsDamagedLines) {
    using namespace perlin::gpu;
    PipelineKey key;
    key.program = 7;
    key.layout = VertexLayout::TerrainCompactHalfPosition;
    key.cull = conduit::cull_mode::front;
    key.front = conduit::front_face::counter_clockwise;
    key.depthTest = key.blend = key.alphaToCoverage = true;
    key.depthOp = conduit::compare_op::always;
    key.srcColor = conduit::blend_factor::src_alpha_saturate;
    key.dstAlpha = conduit::blend_factor::inv_dst_alpha;
    key.alphaOp = conduit::blend_op::maximum;
    key.mask = conduit::color_mask::rgb;
    key.colorCount = 3;
    key.color2 = conduit::format::bgra8_unorm;
    key.depth = conduit::format::unknown;
    key.biasConstant = -120;
    key.biasSlope = 35;
    const std::string text = pipeline_list::Write({{"entity", key}, {"sky", {}}});
    auto read = pipeline_list::Read(text);
    ASSERT_EQ(read.size(), 2u);
    EXPECT_EQ(read[0].program, "entity");
    EXPECT_TRUE(read[0].key == key);
    EXPECT_TRUE(read[1].key == PipelineKey{});
    read = pipeline_list::Read(text + "broken 12 zz\nunknown ffffffffffffffff 0 0 0\nlong 0 0 0 0 0\n");
    EXPECT_EQ(read.size(), 2u);
    EXPECT_TRUE(pipeline_list::Read("another file\n" + text).empty());
    EXPECT_TRUE(pipeline_list::Read("").empty());
}

TEST(GpuFeatures, TimestampTrialsPauseAndRecover) {
    perlin::gpu::TimestampHealth clock;
    for (int pass = 0; pass < 3; ++pass) {
        for (int i = 0; i < 7; ++i)
            clock.Observe(false);
        EXPECT_TRUE(clock.Available());
        clock.Observe(true);
    }
    for (int i = 0; i < 100; ++i)
        clock.Observe(false);
    EXPECT_FALSE(clock.Available());
    clock.Observe(true);
    EXPECT_TRUE(clock.Available());
}

namespace {

    GpuFeatures::Profile Desktop() {
        GpuFeatures::Profile p;
        p.type = conduit::adapter_type::discrete;
        p.api = conduit::api::vulkan;
        p.vendor = 0x10DE;
        p.name = "NVIDIA GeForce RTX 4070";
        p.gpuDriven = p.multiDraw = p.firstInstance = true;
        return p;
    }
}

TEST(GpuFeatures, FollowTheAdapter) {
    using conduit::api;
    using perlin::gpu::RendererLabel;
    conduit::device_caps caps;
    EXPECT_EQ(RendererLabel(api::vulkan, caps), "Vulkan (version unavailable)") << "unknown version";
    caps.adapter.api_version = (1u << 22) | (3u << 12) | 296;
    EXPECT_EQ(RendererLabel(api::vulkan, caps), "Vulkan 1.3.296") << "Vulkan patch";
    caps.adapter.api_version = (4u << 22) | (6u << 12);
    EXPECT_EQ(RendererLabel(api::opengl, caps), "OpenGL 4.6.0") << "desktop GL";
    caps.adapter.api_version = 0xc200;
    EXPECT_EQ(RendererLabel(api::d3d12, caps), "Direct3D 12 (FL 12_2)") << "D3D12 feature level";
    caps.adapter.api_version = 0xb100;
    EXPECT_EQ(RendererLabel(api::d3d11, caps), "Direct3D 11 (FL 11_1)") << "D3D11 feature level";
    caps.adapter.api_version = 1008;
    EXPECT_EQ(RendererLabel(api::metal, caps), "Metal (Apple8)") << "Metal GPU family";
#ifndef __EMSCRIPTEN__
    caps.adapter.api_version = 0x19000202;
    EXPECT_EQ(RendererLabel(api::webgpu, caps), "WebGPU (wgpu-native 25.0.2.2)") << "WebGPU native version";
#endif
    caps.adapter.api_version = 0;
    caps.limits.max_texture2d = 8192;
    EXPECT_EQ(RendererLabel(api::webgpu, caps), "WebGPU (max 2D 8192)") << "WebGPU device limit";
    std::array<bool, GpuFeatures::kFeatureCount> on{};
    GpuFeatures::Profile p = Desktop();
    EXPECT_EQ(GpuFeatures::Choose(p, on), GpuFeatures::Level::GpuDrivenOcclusion)
        << "discrete gpu gets every feature";
    EXPECT_TRUE(on[GpuFeatures::GpuCull]) << "discrete gpu features on";
    EXPECT_TRUE(on[GpuFeatures::Occlusion]);
    EXPECT_TRUE(on[GpuFeatures::EntityCull]);
    EXPECT_TRUE(on[GpuFeatures::GpuUi]);

    p = Desktop();
    p.type = conduit::adapter_type::integrated;
    p.vendor = 0x8086;
    p.name = "Intel(R) UHD Graphics 620";
    EXPECT_EQ(GpuFeatures::Choose(p, on), GpuFeatures::Level::GpuDriven)
        << "intel integrated avoids the depth pyramid by default";
    EXPECT_TRUE(on[GpuFeatures::GpuCull]) << "other culling remains available";
    EXPECT_FALSE(on[GpuFeatures::Occlusion]);
    EXPECT_TRUE(on[GpuFeatures::FaceCull]);
    EXPECT_TRUE(on[GpuFeatures::EntityCull]);
    EXPECT_TRUE(on[GpuFeatures::GpuUi]);
    EXPECT_TRUE(GpuFeatures::MeasuresOcclusion(p)) << "but tries whether it pays off";
    p.safeMode = 1;
    EXPECT_FALSE(GpuFeatures::MeasuresOcclusion(p)) << "not after the driver was reset";
    p.safeMode = 0;
    p.type = conduit::adapter_type::discrete;
    EXPECT_EQ(GpuFeatures::Choose(p, on), GpuFeatures::Level::GpuDrivenOcclusion)
        << "Intel discrete remains eligible for occlusion";
    EXPECT_FALSE(GpuFeatures::MeasuresOcclusion(p));

    p = Desktop();
    p.type = conduit::adapter_type::integrated;
    p.vendor = 0x5143;
    p.api = conduit::api::vulkan;
    p.name = "Adreno (TM) 740";
    EXPECT_EQ(GpuFeatures::Choose(p, on), GpuFeatures::Level::Basic)
        << "tile-based mobile gpu draws directly";
    EXPECT_FALSE(on[GpuFeatures::GpuCull]) << "tile-based mobile gpu skips gpu-driven work";
    EXPECT_FALSE(on[GpuFeatures::Occlusion]);
    EXPECT_FALSE(on[GpuFeatures::GpuUi]);

    p = Desktop();
    p.type = conduit::adapter_type::integrated;
    p.vendor = 0x106B;
    p.api = conduit::api::vulkan;
    p.name = "Apple M5 (G17G C0)";
    EXPECT_EQ(GpuFeatures::Choose(p, on), GpuFeatures::Level::GpuDrivenOcclusion)
        << "apple's desktop chips cull the terrain";
    EXPECT_TRUE(on[GpuFeatures::GpuCull]);
    EXPECT_TRUE(on[GpuFeatures::FaceCull]);
    EXPECT_TRUE(on[GpuFeatures::Occlusion]);
    EXPECT_FALSE(on[GpuFeatures::ShadowCull]) << "only what was measured";
    EXPECT_FALSE(on[GpuFeatures::EntityCull]);
    EXPECT_FALSE(on[GpuFeatures::GpuUi]);
    p.safeMode = 1;
    EXPECT_EQ(GpuFeatures::Choose(p, on), GpuFeatures::Level::Basic);
    p.safeMode = 0;
    p.api = conduit::api::metal;
    EXPECT_EQ(GpuFeatures::Choose(p, on), GpuFeatures::Level::Basic) << "metal keeps its own path";

    p = Desktop();
    p.type = conduit::adapter_type::cpu;
    p.name = "llvmpipe (LLVM 20.1.2, 256 bits)";
    GpuFeatures::Choose(p, on);
    EXPECT_TRUE(GpuFeatures::Software(p)) << "llvmpipe is software";
    EXPECT_TRUE(on[GpuFeatures::GpuCull]) << "software renderer keeps cheap culling only";
    EXPECT_FALSE(on[GpuFeatures::Occlusion]);
    EXPECT_FALSE(on[GpuFeatures::EntityCull]);

    p = Desktop();
    p.gpuDriven = false;
    EXPECT_EQ(GpuFeatures::Choose(p, on), GpuFeatures::Level::MultiDraw)
        << "no indirect count falls back to multi-draw";
    EXPECT_FALSE(on[GpuFeatures::GpuCull]) << "multi-draw features";
    EXPECT_FALSE(on[GpuFeatures::Occlusion]);
    EXPECT_TRUE(on[GpuFeatures::GpuUi]);

    p = Desktop();
    p.multiDraw = false;
    p.gpuDriven = false;
    EXPECT_EQ(GpuFeatures::Choose(p, on), GpuFeatures::Level::Basic) << "no multi-draw is basic";
    EXPECT_FALSE(on[GpuFeatures::GpuUi]) << "basic has no batched ui";

    p = Desktop();
    p.safeMode = 1;
    GpuFeatures::Choose(p, on);
    EXPECT_FALSE(on[GpuFeatures::GpuCull]) << "safe mode 1 drops gpu-driven terrain";
    EXPECT_TRUE(on[GpuFeatures::GpuUi]);
    p.safeMode = 2;
    GpuFeatures::Choose(p, on);
    EXPECT_FALSE(on[GpuFeatures::GpuUi]) << "safe mode 2 drops batched ui";
}

TEST(SafeMode, ForgetsAResetAfterThreeDays) {
    using namespace std::chrono_literals;
    perlin::test::TempDirectory directory;
    const auto& data = directory.Path();
    const auto now = std::filesystem::file_time_type::clock::now();
    const auto after = [&](std::chrono::hours passed) {
        return perlin::gpu::CountedResets(data, now + passed);
    };
    EXPECT_EQ(after(0h), 0) << "nothing happened yet";
    perlin::gpu::RecordReset(data);
    EXPECT_EQ(after(1h), 1);
    EXPECT_EQ(after(80h), 0) << "one reset does not slow the game down for good";
    perlin::gpu::RecordReset(data);
    EXPECT_EQ(after(1h), 2);
    EXPECT_EQ(after(80h), 1) << "several resets count longer";
    EXPECT_EQ(after(1000h), 0);
}

TEST(SafeMode, RemembersTheLostDriverOnlyDuringRecovery) {
    using namespace perlin::gpu;
    perlin::test::TempDirectory directory;
    const auto& data = directory.Path();
    std::ofstream(data / kResetMarker) << 1;
    EXPECT_TRUE(RecoveryFailures({}, data, CountedResets(data)).empty());
    std::ofstream(data / "gpu-session.txt") << "d3d12 32902 123 9876543210\n";
    RecordReset(data);
    std::ofstream(data / "gpu-session.txt") << "d3d11 32902 123 9876543210\n";
    const auto failures = RecoveryFailures({}, data, CountedResets(data));
    ASSERT_EQ(failures.size(), 1u);
    EXPECT_EQ(failures.front().api, conduit::api::d3d12);
    EXPECT_EQ(failures.front().vendor_id, 0x8086u);
    EXPECT_EQ(failures.front().device_id, 123u);
    EXPECT_EQ(failures.front().driver_version, 9876543210ull);
    conduit::candidate dx12;
    dx12.adapter.api = conduit::api::d3d12;
    dx12.adapter.type = conduit::adapter_type::integrated;
    dx12.adapter.vendor_id = 0x8086;
    dx12.adapter.device_id = 123;
    dx12.adapter.driver_version = 9876543210ull;
    auto dx11 = dx12;
    dx11.adapter.api = conduit::api::d3d11;
    conduit::probe probe{{dx12, dx11}};
    conduit::system_info system;
    system.os = conduit::os_kind::windows;
    conduit::user_choice user;
    user.bias.push_back({conduit::api::d3d12, 1000});
    EXPECT_EQ(conduit::choose_profile(probe, user, {}, system).api, conduit::api::d3d12);
    EXPECT_EQ(conduit::choose_profile(probe, user, failures, system).api, conduit::api::d3d11);
    user.api = conduit::api::d3d12;
    EXPECT_EQ(conduit::choose_profile(probe, user, failures, system).api, conduit::api::d3d12);
    user.api = conduit::api::none;
    ++probe.candidates.front().adapter.driver_version;
    EXPECT_EQ(conduit::choose_profile(probe, user, failures, system).api, conduit::api::d3d12);
    EXPECT_TRUE(RecoveryFailures({}, data, 0).empty());
}

TEST(SafeMode, D3D12RecoveryUsesDirectDrawsFromFirstReset) {
    auto p = Desktop();
    p.vendor = 0x8086;
    p.type = conduit::adapter_type::integrated;
    p.api = conduit::api::d3d12;
    std::array<bool, GpuFeatures::kFeatureCount> on{};
    EXPECT_FALSE(perlin::gpu::ConservativeD3D12(p.api, 0));
    EXPECT_NE(GpuFeatures::Choose(p, on), GpuFeatures::Level::Basic);
    p.safeMode = 1;
    EXPECT_TRUE(perlin::gpu::ConservativeD3D12(p.api, p.safeMode));
    EXPECT_EQ(GpuFeatures::Choose(p, on), GpuFeatures::Level::Basic);
    EXPECT_FALSE(on[GpuFeatures::GpuUi]);
    EXPECT_FALSE(on[GpuFeatures::GpuCull]);
}

TEST(Presentation, AndroidDrawsFreelyWithoutVsync) {
    using conduit::api;
    using conduit::present_mode;
    using perlin::gpu::SwapchainImages;
    using perlin::platform::Os;
    EXPECT_EQ(SwapchainImages(api::vulkan, present_mode::immediate, 2, Os::Android), 5u);
    EXPECT_EQ(SwapchainImages(api::vulkan, present_mode::mailbox, 1, Os::Android), 4u);
    EXPECT_EQ(SwapchainImages(api::vulkan, present_mode::fifo, 2, Os::Android), 3u)
        << "more images would only queue older pictures";
    EXPECT_EQ(SwapchainImages(api::vulkan, present_mode::immediate, 2, Os::Windows), 3u);
    EXPECT_EQ(SwapchainImages(api::gles, present_mode::immediate, 2, Os::Android), 3u);
}

TEST(SafeMode, D3D12RecoveryHonorsVsync) {
    using conduit::present_mode;
    using perlin::gpu::InitialWindowPresentation;
    conduit::render_profile profile;
    profile.api = conduit::api::d3d12;
    profile.frames_in_flight = 3;
    profile.tearing = true;
    const bool recovering = perlin::gpu::ConservativeD3D12(profile.api, 1);

    const auto normal = InitialWindowPresentation(false, profile, false);
    EXPECT_EQ(normal.mode, present_mode::immediate);
    EXPECT_EQ(normal.framesInFlight, 3u);
    const auto safe = InitialWindowPresentation(false, profile, recovering);
    EXPECT_EQ(safe.mode, present_mode::immediate);
    EXPECT_EQ(safe.framesInFlight, 1u);
    EXPECT_EQ(InitialWindowPresentation(true, profile, recovering).mode, present_mode::fifo);

    profile.tearing = false;
    EXPECT_EQ(InitialWindowPresentation(false, profile, recovering).mode, present_mode::mailbox);
    EXPECT_EQ(InitialWindowPresentation(true, profile, recovering).mode, present_mode::fifo);
}
