#include "util/Log.hpp"
#include "client/systems/multiplayer/bedrock/handlers/HandlerSupport.hpp"

namespace perlin {
    using namespace proto;
    using namespace handlers;

    void bedrock::Handlers::Bind(GameSession& game) {
        InstallPersistentChunkResolver();
        BindServerUi(game);
        BindWorldExtra(game);
        BindProtocolExtras(game);
        BindIgnored(game);
        game.dispatcher.OnFailure([](uint32_t id, const char* name, size_t size) {
            Log("net", "failed to decode {} (id {}, {} bytes)", name, id, size);
        });
        game.bedrockSession.BindSessionPackets();
        BindWorldState(game);
        BindLevel(game);
        BindLocalPlayer(game);
        BindEntityLifecycle(game);
        BindEntityState(game);
        BindPlayerRule(game);

        if (PERLIN_ENV("PERLIN_TRACE")) {
            Trace<StartGamePacket>(game);
            Trace<UpdateAbilitiesPacket>(game);
            Trace<TextPacket>(game);
            Trace<CommandOutputPacket>(game);
            Trace<MovePlayerPacket>(game);
        }

        game.On<LevelChunkPacket>([&game](const LevelChunkPacket& p) {
            game.chunkPipeline.HandleLevelChunk(p);
        });
        game.On<SubchunkPacket>([&game](const SubchunkPacket& p) {
            game.chunkPipeline.HandleSubChunk(p);
        });
        game.On<ClientCacheMissResponsePacket>([&game](const ClientCacheMissResponsePacket& p) {
            game.chunkPipeline.HandleCacheMiss(p);
        });
        BindInventory(game);
        BindContainer(game);
        BindEquipment(game);
        BindHud(game);
    }

}
