#include "client/systems/renderer/gpu/mods/ModGpuHub.hpp"

#include <gtest/gtest.h>
#include <vector>

TEST(ModGpuHubPolicy, SharesLayersAndMergesWrites) {
    using namespace perlin::gpu;
    namespace S = perlin::gpu::stream;
    auto& hub = ModGpuHub::Instance();
    hub.RendererUp({});
    EXPECT_TRUE(hub.SnapshotLayers(ModStage::Overlay)->empty());
    const std::string plugin = "test";
    S::Writer writer;
    writer.add(S::Cmd::Draw, S::Draw{3, 1, 0, 0});
    const auto view = writer.finish();
    const std::vector<uint8_t> commands(view.begin(), view.end());
    EXPECT_EQ(hub.Submit(plugin, "b", ModStage::Overlay, 2, false, commands), HubStatus::Ok);
    EXPECT_EQ(hub.Submit(plugin, "a", ModStage::Overlay, 1, false, commands), HubStatus::Ok);
    auto initial = hub.SnapshotLayers(ModStage::Overlay);
    EXPECT_EQ(initial->size(), 2);
    if (initial->size() == 2) {
        EXPECT_EQ((*initial)[0].name, "a");
        EXPECT_EQ((*initial)[1].name, "b");
    }
    EXPECT_EQ(initial, hub.SnapshotLayers(ModStage::Overlay));
    EXPECT_EQ(hub.Submit(plugin, "a", ModStage::Overlay, 1, false, commands), HubStatus::Ok);
    EXPECT_EQ(initial, hub.SnapshotLayers(ModStage::Overlay));
    EXPECT_EQ(hub.Submit(plugin, "a", ModStage::Pre, 1, true, commands), HubStatus::Ok);
    auto once = hub.SnapshotLayers(ModStage::Pre);
    EXPECT_EQ(once->size(), 1);
    EXPECT_TRUE(hub.SnapshotLayers(ModStage::Pre)->empty());
    auto overlay = hub.SnapshotLayers(ModStage::Overlay);
    EXPECT_EQ(overlay->size(), 1);
    EXPECT_EQ(initial->size(), 2);
    EXPECT_EQ(hub.ClearLayer(plugin, "b"), HubStatus::Ok);
    EXPECT_TRUE(hub.SnapshotLayers(ModStage::Overlay)->empty());
    EXPECT_EQ(overlay->size(), 1);

    S::Writer depth;
    depth.add(S::Cmd::BindTexture, S::BindTexture{0, kModWorldDepth, 0, 0});
    const auto bytes = depth.finish();
    const std::vector<uint8_t> sample(bytes.begin(), bytes.end());
    EXPECT_FALSE(hub.NeedsWorldDepth());
    EXPECT_EQ(hub.Submit(plugin, "depth", ModStage::Overlay, 0, false, sample), HubStatus::Ok);
    EXPECT_FALSE(hub.NeedsWorldDepth());
    EXPECT_EQ(hub.Submit(plugin, "depth", ModStage::UnderHud, 0, true, sample), HubStatus::Ok);
    EXPECT_TRUE(hub.NeedsWorldDepth());
    EXPECT_EQ(hub.SnapshotLayers(ModStage::UnderHud)->size(), 1);
    EXPECT_TRUE(hub.SnapshotLayers(ModStage::UnderHud)->empty());
    EXPECT_FALSE(hub.NeedsWorldDepth());

    ModBufferDesc desc;
    desc.size = 128;
    desc.usage = 1;
    uint32_t id = 0;
    EXPECT_EQ(hub.CreateBuffer(plugin, desc, id), HubStatus::Ok);
    std::vector<ModOp> ops;
    hub.Drain(ops);
    ops.clear();
    EXPECT_EQ(hub.WriteBuffer(plugin, id, 4, {1, 2, 3, 4}), HubStatus::Ok);
    EXPECT_EQ(hub.WriteBuffer(plugin, id, 0, {5, 6, 7, 8, 9, 10, 11, 12}), HubStatus::Ok);
    EXPECT_EQ(hub.WriteBuffer(plugin, id, 6, {13, 14, 15, 16}), HubStatus::Ok);
    EXPECT_EQ(hub.ReadBuffer(plugin, id, 0, 8, 1), HubStatus::Ok);
    EXPECT_EQ(hub.WriteBuffer(plugin, id, 6, {17, 18, 19, 20}), HubStatus::Ok);
    hub.Drain(ops);
    EXPECT_EQ(ops.size(), 4);
    if (ops.size() == 4) {
        EXPECT_EQ(ops[0].offset, 0);
        EXPECT_EQ(ops[0].bytes->size(), 8);
        EXPECT_EQ((*ops[0].bytes)[0], 5);
        EXPECT_EQ(ops[1].offset, 6);
        EXPECT_EQ((*ops[1].bytes)[0], 13);
        EXPECT_EQ(ops[2].kind, ModOp::Kind::BufferRead);
        EXPECT_EQ(ops[3].offset, 6);
        EXPECT_EQ((*ops[3].bytes)[0], 17);
    }
    ops.clear();
    EXPECT_EQ(hub.WriteBatch(plugin, {{id, 0, {1, 2}}, {id, 127, {3, 4}}}), HubStatus::BadArguments);
    EXPECT_EQ(hub.Usage(plugin).pendingOps, 0);
    EXPECT_EQ(hub.WriteBatch("other", {{id, 0, {1, 2}}}), HubStatus::NotFound);
    EXPECT_EQ(hub.WriteBatch(plugin, {{id, 0, {1, 2}}, {id, 4, {3, 4}}}), HubStatus::Ok);
    EXPECT_EQ(hub.Usage(plugin).pendingOps, 2);
    EXPECT_EQ(hub.Usage(plugin).pendingUploadBytes, 4);
    EXPECT_EQ(hub.Usage("other").buffers, 0);
    hub.Drain(ops);
    ASSERT_EQ(ops.size(), 2);
    ops.clear();
    EXPECT_EQ(hub.ProfileEnable(plugin, true), HubStatus::Ok);
    auto profile = hub.Profile(plugin);
    EXPECT_NE(profile.epoch, 0);
    EXPECT_TRUE(hub.Profiling());
    profile.drawCommands = 3;
    profile.recordedLayers = 1;
    hub.RecordProfile(plugin, profile);
    EXPECT_EQ(hub.Profile(plugin).drawCommands, 3);
    EXPECT_EQ(hub.Profile("other").drawCommands, 0);
    EXPECT_EQ(hub.ProfileEnable(plugin, false), HubStatus::Ok);
    EXPECT_FALSE(hub.Profiling());
    hub.RecordProfile(plugin, profile);
    EXPECT_EQ(hub.Profile(plugin).drawCommands, 0);
    ModTextureDesc texture;
    texture.width = texture.height = 4;
    texture.usage = 1;
    uint32_t tex = 0;
    EXPECT_EQ(hub.CreateTexture(plugin, texture, tex), HubStatus::Ok);
    hub.Drain(ops);
    ops.clear();
    ModTextureWrite write;
    write.width = write.height = 2;
    write.data.assign(16, 1);
    EXPECT_EQ(hub.WriteTexture(plugin, tex, write), HubStatus::Ok);
    write.data.assign(16, 2);
    EXPECT_EQ(hub.WriteTexture(plugin, tex, write), HubStatus::Ok);
    write.x = 2;
    EXPECT_EQ(hub.WriteTexture(plugin, tex, write), HubStatus::Ok);
    hub.Drain(ops);
    EXPECT_EQ(ops.size(), 2);
    if (ops.size() == 2) {
        EXPECT_EQ(ops[0].textureWrite.data[0], 2);
        EXPECT_EQ(ops[1].textureWrite.x, 2);
    }
    EXPECT_EQ(hub.Submit(plugin, "c", ModStage::Overlay, 0, false, commands), HubStatus::Ok);
    hub.DropPlugin(plugin);
    EXPECT_FALSE(hub.AnyLayers());
    EXPECT_TRUE(hub.SnapshotLayers(ModStage::Overlay)->empty());
    hub.RendererDown();
}

TEST(ModGpuHubPolicy, PacksContiguousOwnedWrites) {
    using namespace perlin::gpu;
    std::array<uint8_t, 2> bytes{1, 2};
    const ModWriteView batch[] = {{1, 0, bytes}, {1, 2, bytes}, {1, 3, bytes}, {1, 8, bytes}, {2, 10, bytes}};
    std::vector<ModBufferPatch> result;
    ASSERT_TRUE(PackModWrites(batch, result));
    bytes[0] = 9;
    ASSERT_EQ(result.size(), 4);
    EXPECT_EQ(result.front().data, (std::vector<uint8_t>{1, 2, 1, 2}));
    EXPECT_EQ(result[1].offset, 3);
    EXPECT_EQ(result[2].offset, 8);
    EXPECT_EQ(result[3].id, 2);
    const ModWriteView invalid[] = {{1, 0, bytes}, {1, UINT64_MAX, bytes}};
    EXPECT_FALSE(PackModWrites(invalid, result));
    EXPECT_EQ(result.size(), 4);
}

TEST(ModGpuHubPolicy, OwnsSubmittedBytesAfterImportReturns) {
    using namespace perlin::gpu;
    auto& hub = ModGpuHub::Instance();
    hub.RendererUp({});
    stream::Writer writer;
    writer.add(stream::Cmd::Draw, stream::Draw{3, 1, 0, 0});
    const auto v = writer.finish();
    std::vector<uint8_t> bytes(v.begin(), v.end());
    ASSERT_EQ(hub.Submit("ownership", "x", ModStage::Overlay, 1, false, bytes), HubStatus::Ok);
    bytes.assign(bytes.size(), 0);
    EXPECT_EQ(hub.Submit("ownership", "x", ModStage::Overlay, 1, false, bytes), HubStatus::BadArguments);
    auto snapshot = hub.SnapshotLayers(ModStage::Overlay);
    ASSERT_EQ(snapshot->size(), 1);
    ASSERT_EQ(snapshot->front().stream->commands.size(), 1);
    stream::Draw d{};
    ASSERT_TRUE(snapshot->front().stream->commands.front().read(d));
    EXPECT_EQ(d.vertexCount, 3);
    hub.DropPlugin("ownership");
    hub.RendererDown();
}

TEST(ModGpuHubPolicy, TargetsAreOwnedAndCaptureSurvivesWireRetry) {
    using namespace perlin::gpu;
    auto& hub = ModGpuHub::Instance();
    hub.RendererDown();
    hub.RendererUp({});
    ModTextureDesc d;
    d.name = "preview";
    d.width = 3;
    d.height = 2;
    uint64_t handle = 0;
    ASSERT_EQ(hub.CreateTarget("owner", d, true, handle), HubStatus::Ok);
    std::vector<ModOp> ops;
    hub.Drain(ops);
    ASSERT_EQ(ops.size(), 2u);
    EXPECT_EQ(ops[0].id, handle);
    EXPECT_EQ(ops[1].id, handle + 1);
    EXPECT_TRUE(ops[0].clearColor);
    EXPECT_TRUE(ModFormatIsDepth(ops[1].texture.format));
    EXPECT_EQ(hub.Destroy("owner", ModResource::Texture, handle + 1), HubStatus::BadArguments);
    EXPECT_EQ(hub.DestroyTarget("other", handle), HubStatus::NotFound);
    std::vector<uint8_t> pixels;
    EXPECT_EQ(hub.CaptureTarget("other", handle, 28, pixels), HubStatus::NotFound);
    EXPECT_EQ(hub.CaptureTarget("owner", handle, 28, pixels), HubStatus::Unavailable);
    EXPECT_EQ(hub.CaptureTarget("owner", handle, 28, pixels), HubStatus::Unavailable);
    ops.clear();
    hub.Drain(ops);
    ASSERT_EQ(ops.size(), 1u);
    ASSERT_TRUE(ops.front().capture);
    hub.FinishCapture(ops.front().capture, std::vector<uint8_t>(24, 93));
    EXPECT_EQ(hub.CaptureTarget("owner", handle, 4, pixels), HubStatus::Ok);
    EXPECT_EQ(pixels.size(), 24u);
    pixels.clear();
    EXPECT_EQ(hub.CaptureTarget("owner", handle, 28, pixels), HubStatus::Ok);
    EXPECT_EQ(pixels, std::vector<uint8_t>(24, 93));
    EXPECT_EQ(hub.DestroyTarget("owner", handle), HubStatus::Ok);
    EXPECT_EQ(hub.DestroyTarget("owner", handle), HubStatus::NotFound);
    EXPECT_EQ(hub.CaptureTarget("owner", handle, 28, pixels), HubStatus::NotFound);
    ops.clear();
    hub.Drain(ops);
    ASSERT_EQ(ops.size(), 2u);
    EXPECT_EQ(ops[0].kind, ModOp::Kind::Destroy);
    EXPECT_EQ(ops[1].kind, ModOp::Kind::Destroy);
    d.width = 0;
    EXPECT_EQ(hub.CreateTarget("owner", d, false, handle), HubStatus::BadArguments);
    hub.RendererDown();
}
