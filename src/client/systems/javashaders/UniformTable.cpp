#include "client/systems/javashaders/UniformMath.hpp"
#include "client/systems/javashaders/UniformTable.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <ctime>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <set>

namespace perlin::jshader {
    namespace {
        void CopyMat(const float* in, float* out) {
            std::memcpy(out, in, 16 * sizeof(float));
        }

        void Invert(const float* m, float* out) {
            double a[16], inv[16];
            for (int i = 0; i < 16; i++)
                a[i] = m[i];
            inv[0] = a[5] * a[10] * a[15] - a[5] * a[11] * a[14] - a[9] * a[6] * a[15] + a[9] * a[7] * a[14] +
                     a[13] * a[6] * a[11] - a[13] * a[7] * a[10];
            inv[4] = -a[4] * a[10] * a[15] + a[4] * a[11] * a[14] + a[8] * a[6] * a[15] -
                     a[8] * a[7] * a[14] - a[12] * a[6] * a[11] + a[12] * a[7] * a[10];
            inv[8] = a[4] * a[9] * a[15] - a[4] * a[11] * a[13] - a[8] * a[5] * a[15] + a[8] * a[7] * a[13] +
                     a[12] * a[5] * a[11] - a[12] * a[7] * a[9];
            inv[12] = -a[4] * a[9] * a[14] + a[4] * a[10] * a[13] + a[8] * a[5] * a[14] -
                      a[8] * a[6] * a[13] - a[12] * a[5] * a[10] + a[12] * a[6] * a[9];
            inv[1] = -a[1] * a[10] * a[15] + a[1] * a[11] * a[14] + a[9] * a[2] * a[15] -
                     a[9] * a[3] * a[14] - a[13] * a[2] * a[11] + a[13] * a[3] * a[10];
            inv[5] = a[0] * a[10] * a[15] - a[0] * a[11] * a[14] - a[8] * a[2] * a[15] + a[8] * a[3] * a[14] +
                     a[12] * a[2] * a[11] - a[12] * a[3] * a[10];
            inv[9] = -a[0] * a[9] * a[15] + a[0] * a[11] * a[13] + a[8] * a[1] * a[15] - a[8] * a[3] * a[13] -
                     a[12] * a[1] * a[11] + a[12] * a[3] * a[9];
            inv[13] = a[0] * a[9] * a[14] - a[0] * a[10] * a[13] - a[8] * a[1] * a[14] + a[8] * a[2] * a[13] +
                      a[12] * a[1] * a[10] - a[12] * a[2] * a[9];
            inv[2] = a[1] * a[6] * a[15] - a[1] * a[7] * a[14] - a[5] * a[2] * a[15] + a[5] * a[3] * a[14] +
                     a[13] * a[2] * a[7] - a[13] * a[3] * a[6];
            inv[6] = -a[0] * a[6] * a[15] + a[0] * a[7] * a[14] + a[4] * a[2] * a[15] - a[4] * a[3] * a[14] -
                     a[12] * a[2] * a[7] + a[12] * a[3] * a[6];
            inv[10] = a[0] * a[5] * a[15] - a[0] * a[7] * a[13] - a[4] * a[1] * a[15] + a[4] * a[3] * a[13] +
                      a[12] * a[1] * a[7] - a[12] * a[3] * a[5];
            inv[14] = -a[0] * a[5] * a[14] + a[0] * a[6] * a[13] + a[4] * a[1] * a[14] - a[4] * a[2] * a[13] -
                      a[12] * a[1] * a[6] + a[12] * a[2] * a[5];
            inv[3] = -a[1] * a[6] * a[11] + a[1] * a[7] * a[10] + a[5] * a[2] * a[11] - a[5] * a[3] * a[10] -
                     a[9] * a[2] * a[7] + a[9] * a[3] * a[6];
            inv[7] = a[0] * a[6] * a[11] - a[0] * a[7] * a[10] - a[4] * a[2] * a[11] + a[4] * a[3] * a[10] +
                     a[8] * a[2] * a[7] - a[8] * a[3] * a[6];
            inv[11] = -a[0] * a[5] * a[11] + a[0] * a[7] * a[9] + a[4] * a[1] * a[11] - a[4] * a[3] * a[9] -
                      a[8] * a[1] * a[7] + a[8] * a[3] * a[5];
            inv[15] = a[0] * a[5] * a[10] - a[0] * a[6] * a[9] - a[4] * a[1] * a[10] + a[4] * a[2] * a[9] +
                      a[8] * a[1] * a[6] - a[8] * a[2] * a[5];
            double det = a[0] * inv[0] + a[1] * inv[4] + a[2] * inv[8] + a[3] * inv[12];
            if (std::fabs(det) < 1e-30) {
                static const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
                CopyMat(identity, out);
                return;
            }
            det = 1.0 / det;
            for (int i = 0; i < 16; i++)
                out[i] = static_cast<float>(inv[i] * det);
        }

    }
    UniformTable::UniformTable() {
        using C = const Context&;
        auto F = [](C c) -> const FrameState& {
            return *c.frame;
        };
        auto D = [](C c) -> const PackDrawState& {
            return *c.draw;
        };

        Add("perlinDynamicLights", 32, [=](C c, float* o) {
            std::memcpy(o, F(c).dynamicLights, 32 * sizeof(float));
        });
        Add("perlinDynamicMode", 1, [=](C c, float* o) {
            o[0] = static_cast<float>(F(c).dynamicMode);
        });
        Add("perlinDynamicCount", 1, [=](C c, float* o) {
            o[0] = static_cast<float>(F(c).dynamicCount);
        });
        Add("gbufferModelView", 16, [=](C c, float* o) {
            CopyMat(F(c).modelView, o);
        });
        Add("gbufferModelViewInverse", 16, [=](C c, float* o) {
            Invert(F(c).modelView, o);
        });
        Add("gbufferProjection", 16, [=](C c, float* o) {
            CopyMat(F(c).projection, o);
        });
        Add("gbufferProjectionInverse", 16, [=](C c, float* o) {
            Invert(F(c).projection, o);
        });
        Add("gbufferPreviousModelView", 16, [=](C c, float* o) {
            CopyMat(F(c).prevModelView, o);
        });
        Add("gbufferPreviousProjection", 16, [=](C c, float* o) {
            CopyMat(F(c).prevProjection, o);
        });
        Add("shadowModelView", 16, [=](C c, float* o) {
            CopyMat(F(c).shadowModelView, o);
        });
        Add("shadowModelViewInverse", 16, [=](C c, float* o) {
            Invert(F(c).shadowModelView, o);
        });
        Add("shadowProjection", 16, [=](C c, float* o) {
            CopyMat(F(c).shadowProjection, o);
        });
        Add("shadowProjectionInverse", 16, [=](C c, float* o) {
            Invert(F(c).shadowProjection, o);
        });

        Add("iris_ModelViewMat", 16, [=](C c, float* o) {
            CopyMat(D(c).modelView, o);
        });
        Add("iris_ModelViewMatInverse", 16, [=](C c, float* o) {
            Invert(D(c).modelView, o);
        });
        Add("modelViewMatrix", 16, [=](C c, float* o) {
            CopyMat(D(c).modelView, o);
        });
        Add("projectionMatrix", 16, [=](C c, float* o) {
            CopyMat(D(c).projection, o);
        });
        Add("modelViewMatrixInverse", 16, [=](C c, float* o) {
            Invert(D(c).modelView, o);
        });
        Add("projectionMatrixInverse", 16, [=](C c, float* o) {
            Invert(D(c).projection, o);
        });
        Add("textureMatrix", 16, [=](C c, float* o) {
            CopyMat(D(c).textureMatrix0, o);
        });
        Add("normalMatrix", 9, [=](C c, float* o) {
            std::memcpy(o, D(c).normalMatrix, 9 * sizeof(float));
        });
        Add("gbufferPreviousModelViewInverse", 16, [=](C c, float* o) {
            Invert(F(c).prevModelView, o);
        });
        Add("gbufferPreviousProjectionInverse", 16, [=](C c, float* o) {
            Invert(F(c).prevProjection, o);
        });
        Add("redPrimary", 2, [=](C, float* o) {
            o[0] = 0.64f;
            o[1] = 0.33f;
        });
        Add("greenPrimary", 2, [=](C, float* o) {
            o[0] = 0.30f;
            o[1] = 0.60f;
        });
        Add("bluePrimary", 2, [=](C, float* o) {
            o[0] = 0.15f;
            o[1] = 0.06f;
        });
        Add("whitePoint", 2, [=](C, float* o) {
            o[0] = 0.3127f;
            o[1] = 0.3290f;
        });
        Add("maxLuminance", 1, [=](C, float* o) {
            o[0] = 80.0f;
        });
        Add("maxFrameLuminance", 1, [=](C, float* o) {
            o[0] = 80.0f;
        });
        Add("minLuminance", 1, [=](C, float* o) {
            o[0] = 0.0f;
        });
        Add("iris_ProjMat", 16, [=](C c, float* o) {
            CopyMat(D(c).projection, o);
        });
        Add("iris_ProjMatInverse", 16, [=](C c, float* o) {
            Invert(D(c).projection, o);
        });
        Add("iris_TextureMat", 32, [=](C c, float* o) {
            CopyMat(D(c).textureMatrix0, o);
            CopyMat(D(c).textureMatrix1, o + 16);
        });
        Add("iris_NormalMat", 9, [=](C c, float* o) {
            std::memcpy(o, D(c).normalMatrix, 9 * sizeof(float));
        });
        Add("iris_FogColor", 4, [=](C c, float* o) {
            std::memcpy(o, D(c).fogColor, 4 * sizeof(float));
        });
        Add("iris_FogDensity", 1, [=](C c, float* o) {
            o[0] = D(c).fogDensity;
        });
        Add("iris_FogStart", 1, [=](C c, float* o) {
            o[0] = D(c).fogStart;
        });
        Add("iris_FogEnd", 1, [=](C c, float* o) {
            o[0] = D(c).fogEnd;
        });
        Add("iris_FogScale", 1, [=](C c, float* o) {
            const float span = D(c).fogEnd - D(c).fogStart;
            o[0] = span > 0 ? 1.0f / span : 0.0f;
        });
        Add("iris_ColorModulator", 4, [=](C c, float* o) {
            std::memcpy(o, D(c).colorModulator, 4 * sizeof(float));
        });
        Add("iris_ViewHeight", 1, [=](C c, float* o) {
            o[0] = static_cast<float>(D(c).viewHeight);
        });

        Add("cameraPosition", 3, [=](C c, float* o) {
            for (int i = 0; i < 3; i++)
                o[i] = static_cast<float>(F(c).cameraPosition[i]);
        });
        Add("previousCameraPosition", 3, [=](C c, float* o) {
            for (int i = 0; i < 3; i++)
                o[i] = static_cast<float>(F(c).previousCameraPosition[i]);
        });
        Add("eyePosition", 3, [=](C c, float* o) {
            for (int i = 0; i < 3; i++)
                o[i] = static_cast<float>(F(c).cameraPosition[i] - F(c).relativeEyePosition[i]);
        });
        Add("sunPosition", 3, [=](C c, float* o) {
            std::memcpy(o, F(c).sunPosition, 12);
        });
        Add("moonPosition", 3, [=](C c, float* o) {
            std::memcpy(o, F(c).moonPosition, 12);
        });
        Add("shadowLightPosition", 3, [=](C c, float* o) {
            std::memcpy(o, F(c).shadowLightPosition, 12);
        });
        Add("upPosition", 3, [=](C c, float* o) {
            std::memcpy(o, F(c).upPosition, 12);
        });
        Add("skyColor", 3, [=](C c, float* o) {
            std::memcpy(o, F(c).skyColor, 12);
        });
        Add("fogColor", 3, [=](C c, float* o) {
            std::memcpy(o, F(c).fogColor, 12);
        });
        Add("entityColor", 4, [=](C c, float* o) {
            std::memcpy(o, D(c).overrideEntity ? D(c).entityColor : F(c).entityColor, 16);
        });
        Add("lightningBoltPosition", 4, [=](C c, float* o) {
            std::memcpy(o, F(c).lightningBoltPosition, 16);
        });
        Add("velocity", 3, [=](C c, float* o) {
            std::memcpy(o, F(c).velocity, 12);
        });
        Add("playerLookVector", 3, [=](C c, float* o) {
            std::memcpy(o, F(c).playerLookVector, 12);
        });

        Add("sunAngle", 1, [=](C c, float* o) {
            o[0] = F(c).sunAngle;
        });
        Add("shadowAngle", 1, [=](C c, float* o) {
            o[0] = F(c).shadowAngle;
        });
        Add("fogDensity", 1, [=](C c, float* o) {
            o[0] = F(c).fogDensity;
        });
        Add("fogStart", 1, [=](C c, float* o) {
            o[0] = F(c).fogStart;
        });
        Add("fogEnd", 1, [=](C c, float* o) {
            o[0] = F(c).fogEnd;
        });
        Add("fogMode", 1, [=](C c, float* o) {
            o[0] = static_cast<float>(F(c).fogMode);
        });
        Add("fogShape", 1, [=](C c, float* o) {
            o[0] = static_cast<float>(F(c).fogShape);
        });
        Add("worldTime", 1, [=](C c, float* o) {
            o[0] = static_cast<float>(F(c).worldTime);
        });
        Add("worldDay", 1, [=](C c, float* o) {
            o[0] = static_cast<float>(F(c).worldDay);
        });
        Add("moonPhase", 1, [=](C c, float* o) {
            o[0] = static_cast<float>(F(c).moonPhase);
        });
        Add("frameCounter", 1, [=](C c, float* o) {
            o[0] = static_cast<float>(F(c).frameCounter);
        });
        Add("frameTime", 1, [=](C c, float* o) {
            o[0] = F(c).frameTime;
        });
        Add("frameTimeCounter", 1, [=](C c, float* o) {
            o[0] = F(c).frameTimeCounter;
        });
        Add("rainStrength", 1, [=](C c, float* o) {
            o[0] = F(c).rainStrength;
        });
        Add("wetness", 1, [=](C c, float* o) {
            o[0] = F(c).wetness;
        });
        Add("thunderStrength", 1, [=](C c, float* o) {
            o[0] = F(c).thunderStrength;
        });
        Add("viewWidth", 1, [=](C c, float* o) {
            o[0] = static_cast<float>(F(c).viewWidth);
        });
        Add("viewHeight", 1, [=](C c, float* o) {
            o[0] = static_cast<float>(F(c).viewHeight);
        });
        Add("aspectRatio", 1, [=](C c, float* o) {
            o[0] = F(c).viewHeight > 0
                       ? static_cast<float>(F(c).viewWidth) / static_cast<float>(F(c).viewHeight)
                       : 1.0f;
        });
        Add("near", 1, [=](C c, float* o) {
            o[0] = F(c).nearPlane;
        });
        Add("far", 1, [=](C c, float* o) {
            o[0] = F(c).farPlane;
        });
        Add("isEyeInWater", 1, [=](C c, float* o) {
            o[0] = static_cast<float>(F(c).isEyeInWater);
        });
        Add("eyeAltitude", 1, [=](C c, float* o) {
            o[0] = F(c).eyeAltitude;
        });
        Add("eyeBrightness", 2, [=](C c, float* o) {
            o[0] = static_cast<float>(F(c).eyeBrightness[0]);
            o[1] = static_cast<float>(F(c).eyeBrightness[1]);
        });
        Add("eyeBrightnessSmooth", 2, [=](C c, float* o) {
            o[0] = static_cast<float>(F(c).eyeBrightnessSmooth[0]);
            o[1] = static_cast<float>(F(c).eyeBrightnessSmooth[1]);
        });
        Add("blindness", 1, [=](C c, float* o) {
            o[0] = F(c).blindness;
        });
        Add("nightVision", 1, [=](C c, float* o) {
            o[0] = F(c).nightVision;
        });
        Add("screenBrightness", 1, [=](C c, float* o) {
            o[0] = F(c).screenBrightness;
        });
        Add("playerMood", 1, [=](C c, float* o) {
            o[0] = F(c).playerMood;
        });
        Add("heldItemId", 1, [=](C c, float* o) {
            o[0] = static_cast<float>(F(c).heldItemId);
        });
        Add("heldItemId2", 1, [=](C c, float* o) {
            o[0] = static_cast<float>(F(c).heldItemId2);
        });
        Add("heldBlockLightValue", 1, [=](C c, float* o) {
            o[0] = static_cast<float>(F(c).heldBlockLightValue);
        });
        Add("heldBlockLightValue2", 1, [=](C c, float* o) {
            o[0] = static_cast<float>(F(c).heldBlockLightValue2);
        });
        Add("hideGUI", 1, [=](C c, float* o) {
            o[0] = F(c).hideGUI ? 1.0f : 0.0f;
        });
        Add("centerDepthSmooth", 1, [=](C c, float* o) {
            o[0] = F(c).centerDepthSmooth;
        });
        Add("entityId", 1, [=](C c, float* o) {
            o[0] = static_cast<float>(D(c).overrideEntity ? D(c).entityId : F(c).entityId);
        });
        Add("blockEntityId", 1, [=](C c, float* o) {
            o[0] = static_cast<float>(D(c).overrideEntity ? D(c).blockEntityId : F(c).blockEntityId);
        });
        Add("currentRenderedItemId", 1, [=](C c, float* o) {
            o[0] = static_cast<float>(D(c).overrideEntity ? D(c).currentRenderedItemId
                                                          : F(c).currentRenderedItemId);
        });
        Add("renderStage", 1, [=](C c, float* o) {
            o[0] = static_cast<float>(D(c).renderStage);
        });
        Add("atlasSize", 2, [=](C c, float* o) {
            o[0] = static_cast<float>(F(c).atlasSize[0]);
            o[1] = static_cast<float>(F(c).atlasSize[1]);
        });

        Add("alphaTestRef", 1, [=](C c, float* o) {
            o[0] = D(c).alphaTestRef;
        });

        Add("bedrockLevel", 1, [=](C c, float* o) {
            o[0] = F(c).dimensionNether || F(c).dimensionEnd ? 0.0f : -64.0f;
        });
        Add("heightLimit", 1, [=](C c, float* o) {
            o[0] = F(c).dimensionNether || F(c).dimensionEnd ? 256.0f : 384.0f;
        });
        Add("logicalHeightLimit", 1, [=](C c, float* o) {
            o[0] = F(c).dimensionNether ? 128.0f : (F(c).dimensionEnd ? 256.0f : 384.0f);
        });
        Add("hasSkylight", 1, [=](C c, float* o) {
            o[0] = F(c).dimensionNether || F(c).dimensionEnd ? 0.0f : 1.0f;
        });
        Add("hasSkyLight", 1, [=](C c, float* o) {
            o[0] = F(c).dimensionId == 0 ? 1.0f : 0.0f;
        });
        Add("chunkOffset", 3, [=](C, float* o) {
            o[0] = o[1] = o[2] = 0.0f;
        });
        Add("iris_ChunkOffset", 3, [=](C c, float* o) {
            o[0] = o[1] = o[2] = 0.0f;
            if (!D(c).chunked)
                return;
            float inv[16];
            Invert(D(c).chunkBase, inv);
            const float* m = D(c).modelView;
            for (int r = 0; r < 3; r++)
                o[r] = inv[r] * m[12] + inv[4 + r] * m[13] + inv[8 + r] * m[14] + inv[12 + r] * m[15];
        });
        Add("iris_ChunkModelView", 16, [=](C c, float* o) {
            CopyMat(D(c).chunked ? D(c).chunkBase : D(c).modelView, o);
        });
        Add("iris_ChunkModelViewInverse", 16, [=](C c, float* o) {
            Invert(D(c).chunked ? D(c).chunkBase : D(c).modelView, o);
        });
        Add("hasCeiling", 1, [=](C c, float* o) {
            o[0] = F(c).dimensionNether ? 1.0f : 0.0f;
        });
        Add("ambientLight", 1, [=](C c, float* o) {
            o[0] = F(c).dimensionNether ? 0.1f : 0.0f;
        });
        Add("constantMood", 1, [=](C, float* o) {
            o[0] = 0.0f;
        });
        Add("currentColorSpace", 1, [=](C, float* o) {
            o[0] = 0.0f;
        });
        Add("currentSelectedBlockId", 1, [=](C, float* o) {
            o[0] = -1.0f;
        });
        Add("currentSelectedBlockPos", 3, [=](C, float* o) {
            o[0] = o[1] = o[2] = 0.0f;
        });
        Add("endFlashIntensity", 1, [=](C, float* o) {
            o[0] = 0.0f;
        });
        Add("endFlashPosition", 3, [=](C, float* o) {
            o[0] = 0.0f;
            o[1] = 1.0f;
            o[2] = 0.0f;
        });
        Add("dhFarPlane", 1, [=](C, float* o) {
            o[0] = 0.0f;
        });
        Add("dhNearPlane", 1, [=](C, float* o) {
            o[0] = 0.0f;
        });
        Add("dhRenderDistance", 1, [=](C, float* o) {
            o[0] = 0.0f;
        });
        Add("heldBlockLightColor", 3, [=](C, float* o) {
            o[0] = o[1] = o[2] = 1.0f;
        });
        Add("heldBlockLightColor2", 3, [=](C, float* o) {
            o[0] = o[1] = o[2] = 1.0f;
        });
        Add("maxBlindnessDarkness", 1, [=](C c, float* o) {
            o[0] = F(c).blindness;
        });
        Add("cloudTime", 1, [=](C c, float* o) {
            o[0] = F(c).cloudTime;
        });
        Add("terrainIconSize", 1, [=](C c, float* o) {
            o[0] = F(c).terrainIconSize;
        });
        Add("blendFunc", 4, [=](C c, float* o) {
            for (int i = 0; i < 4; i++)
                o[i] = static_cast<float>(F(c).blendFunc[i]);
        });
        Add("currentPlayerHealth", 1, [=](C c, float* o) {
            o[0] = F(c).playerHealth / std::max(1.0f, F(c).maxPlayerHealth);
        });
        Add("maxPlayerHealth", 1, [=](C c, float* o) {
            o[0] = F(c).maxPlayerHealth;
        });
        Add("currentPlayerHunger", 1, [=](C c, float* o) {
            o[0] = F(c).playerHunger / 20.0f;
        });
        Add("maxPlayerHunger", 1, [=](C c, float* o) {
            o[0] = 1.0f;
        });
        Add("currentPlayerAir", 1, [=](C c, float* o) {
            o[0] = F(c).playerAir / std::max(1.0f, F(c).maxPlayerAir);
        });
        Add("maxPlayerAir", 1, [=](C c, float* o) {
            o[0] = 1.0f;
        });
        Add("currentPlayerArmor", 1, [=](C c, float* o) {
            o[0] = std::clamp(F(c).armor / 20.0f, 0.0f, 1.0f);
        });
        Add("maxPlayerArmor", 1, [=](C c, float* o) {
            o[0] = 1.0f;
        });
        Add("is_sneaking", 1, [=](C c, float* o) {
            o[0] = F(c).isSneaking;
        });
        Add("is_sprinting", 1, [=](C c, float* o) {
            o[0] = F(c).isSprinting;
        });
        Add("is_hurt", 1, [=](C c, float* o) {
            o[0] = F(c).isHurt;
        });
        Add("is_invisible", 1, [=](C c, float* o) {
            o[0] = F(c).isInvisible;
        });
        Add("is_burning", 1, [=](C c, float* o) {
            o[0] = F(c).isBurning;
        });
        Add("is_on_ground", 1, [=](C c, float* o) {
            o[0] = F(c).isOnGround;
        });
        Add("is_spectator", 1, [=](C c, float* o) {
            o[0] = F(c).isSpectator;
        });
        Add("isSpectator", 1, [=](C c, float* o) {
            o[0] = F(c).isSpectator;
        });
        Add("isRightHanded", 1, [=](C c, float* o) {
            o[0] = F(c).isRightHanded;
        });
        Add("is_right_handed", 1, [=](C c, float* o) {
            o[0] = F(c).isRightHanded;
        });
        Add("cameraYaw", 1, [=](C c, float* o) {
            o[0] = F(c).cameraYaw;
        });
        Add("cameraPitch", 1, [=](C c, float* o) {
            o[0] = F(c).cameraPitch;
        });
        Add("isRiding", 1, [=](C c, float* o) {
            o[0] = F(c).isRiding ? 1.0f : 0.0f;
        });
        Add("feetInWater", 1, [=](C c, float* o) {
            o[0] = F(c).feetInWater ? 1.0f : 0.0f;
        });
        Add("inSwimmingAnimation", 1, [=](C c, float* o) {
            o[0] = F(c).inSwimmingAnimation ? 1.0f : 0.0f;
        });
        Add("firstPersonCamera", 1, [=](C c, float* o) {
            o[0] = F(c).firstPersonCamera ? 1.0f : 0.0f;
        });
        Add("vehicleInWater", 1, [=](C c, float* o) {
            o[0] = F(c).isRiding && F(c).feetInWater ? 1.0f : 0.0f;
        });
        Add("vehicleId", 1, [=](C, float* o) {
            o[0] = 0.0f;
        });
        Add("vehicleLookVector", 3, [=](C c, float* o) {
            std::memcpy(o, F(c).playerLookVector, 12);
        });
        Add("relativeVehiclePosition", 3, [=](C, float* o) {
            o[0] = o[1] = o[2] = 0.0f;
        });
        Add("previousEndFlashIntensity", 1, [=](C, float* o) {
            o[0] = 0.0f;
        });
        Add("textureFilteringMode", 1, [=](C, float* o) {
            o[0] = 0.0f;
        });
        Add("currentDate", 3, [=](C, float* o) {
            const std::time_t t = std::time(nullptr);
            std::tm tm{};
#ifdef _WIN32
            localtime_s(&tm, &t);
#else
            localtime_r(&t, &tm);
#endif
            o[0] = static_cast<float>(tm.tm_year + 1900);
            o[1] = static_cast<float>(tm.tm_mon + 1);
            o[2] = static_cast<float>(tm.tm_mday);
        });
        Add("currentTime", 3, [=](C, float* o) {
            const std::time_t t = std::time(nullptr);
            std::tm tm{};
#ifdef _WIN32
            localtime_s(&tm, &t);
#else
            localtime_r(&t, &tm);
#endif
            o[0] = static_cast<float>(tm.tm_hour);
            o[1] = static_cast<float>(tm.tm_min);
            o[2] = static_cast<float>(tm.tm_sec);
        });
        Add("currentYearTime", 2, [=](C, float* o) {
            const std::time_t t = std::time(nullptr);
            std::tm tm{};
#ifdef _WIN32
            localtime_s(&tm, &t);
#else
            localtime_r(&t, &tm);
#endif
            const int year = tm.tm_year + 1900;
            const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
            const int total = (leap ? 366 : 365) * 86400;
            const int elapsed = tm.tm_yday * 86400 + tm.tm_hour * 3600 + tm.tm_min * 60 + tm.tm_sec;
            o[0] = static_cast<float>(elapsed);
            o[1] = static_cast<float>(total - elapsed);
        });
        Add("dhProjection", 16, [=](C c, float* o) {
            CopyMat(F(c).projection, o);
        });
        Add("dhProjectionInverse", 16, [=](C c, float* o) {
            Invert(F(c).projection, o);
        });
        Add("dhPreviousProjection", 16, [=](C c, float* o) {
            CopyMat(F(c).prevProjection, o);
        });
        Add("modelOffset", 3, [=](C, float* o) {
            o[0] = o[1] = o[2] = 0.0f;
        });
        Add("terrainTextureSize", 2, [=](C c, float* o) {
            o[0] = static_cast<float>(F(c).atlasSize[0]);
            o[1] = static_cast<float>(F(c).atlasSize[1]);
        });
        Add("bossBattle", 1, [=](C, float* o) {
            o[0] = 0.0f;
        });
        Add("instanceId", 1, [=](C, float* o) {
            o[0] = 0.0f;
        });
        Add("spriteBounds", 4, [=](C, float* o) {
            o[0] = o[1] = 0.0f;
            o[2] = o[3] = 1.0f;
        });
        Add("vivecraftIsVR", 1, [=](C, float* o) {
            o[0] = 0.0f;
        });
        Add("vivecraftRenderpass", 1, [=](C, float* o) {
            o[0] = 0.0f;
        });
        for (const char* name : {"vivecraftRelativeMainHandPos", "vivecraftRelativeOffHandPos"})
            Add(name, 3, [=](C, float* o) {
                o[0] = o[1] = o[2] = 0.0f;
            });
        for (const char* name : {"vivecraftRelativeMainHandRot", "vivecraftRelativeOffHandRot"})
            Add(name, 9, [=](C, float* o) {
                for (int i = 0; i < 9; i++)
                    o[i] = i % 4 == 0 ? 1.0f : 0.0f;
            });
        Add("inSwamp", 1, [=](C c, float* o) {
            o[0] = F(c).inSwamp;
        });

        Add("darknessFactor", 1, [=](C c, float* o) {
            o[0] = F(c).darknessFactor;
        });
        Add("darknessLightFactor", 1, [=](C c, float* o) {
            o[0] = F(c).darknessLightFactor;
        });
        Add("heavyFog", 1, [=](C c, float* o) {
            o[0] = F(c).heavyFog;
        });
        Add("cloudHeight", 1, [=](C c, float* o) {
            o[0] = F(c).cloudHeight;
        });
        Add("isElytraFlying", 1, [=](C c, float* o) {
            o[0] = F(c).isElytraFlying ? 1.0f : 0.0f;
        });
        Add("isNether", 1, [=](C c, float* o) {
            o[0] = F(c).dimensionNether ? 1.0f : 0.0f;
        });
        Add("isEnd", 1, [=](C c, float* o) {
            o[0] = F(c).dimensionEnd ? 1.0f : 0.0f;
        });
        Add("relativeEyePosition", 3, [=](C c, float* o) {
            std::memcpy(o, F(c).relativeEyePosition, 12);
        });
        Add("playerBodyVector", 3, [=](C c, float* o) {
            std::memcpy(o, F(c).playerBodyVector, 12);
        });
        Add("cameraPositionInt", 3, [=](C c, float* o) {
            for (int i = 0; i < 3; i++)
                o[i] = static_cast<float>(std::floor(F(c).cameraPosition[i]));
        });
        Add("cameraPositionFract", 3, [=](C c, float* o) {
            for (int i = 0; i < 3; i++)
                o[i] = static_cast<float>(Fract(F(c).cameraPosition[i]));
        });
        Add("previousCameraPositionInt", 3, [=](C c, float* o) {
            for (int i = 0; i < 3; i++)
                o[i] = static_cast<float>(std::floor(F(c).previousCameraPosition[i]));
        });
        Add("previousCameraPositionFract", 3, [=](C c, float* o) {
            for (int i = 0; i < 3; i++)
                o[i] = static_cast<float>(Fract(F(c).previousCameraPosition[i]));
        });

        Add("temperature", 1, [=](C c, float* o) {
            o[0] = F(c).biomeTemperature;
        });
        Add("rainfall", 1, [=](C c, float* o) {
            o[0] = F(c).biomeRainfall;
        });
        Add("biome", 1, [=](C c, float* o) {
            o[0] = static_cast<float>(F(c).biome);
        });
        Add("biome_category", 1, [=](C c, float* o) {
            o[0] = static_cast<float>(F(c).biomeCategory);
        });
        Add("biome_precipitation", 1, [=](C c, float* o) {
            o[0] = static_cast<float>(F(c).biomePrecipitation);
        });
        Add("day", 1, [=](C c, float* o) {
            o[0] = static_cast<float>(F(c).worldDay);
        });
        Add("dayTime", 1, [=](C c, float* o) {
            o[0] = static_cast<float>(F(c).worldTime);
        });
        Add("dayMoment", 1, [=](C c, float* o) {
            const double a = Fract(static_cast<double>(F(c).worldTime % 24000) / 24000.0 - 0.25 + 1.0);
            o[0] = static_cast<float>(a);
        });
        Add("player_mood", 1, [=](C c, float* o) {
            o[0] = F(c).playerMood;
        });
        Add("dimension", 1, [=](C c, float* o) {
            o[0] = static_cast<float>(F(c).dimensionId);
        });
        Add("sunAngleDegrees", 1, [=](C c, float* o) {
            o[0] = F(c).sunAngle * 360.0f;
        });
        Add("jitter", 2, [=](C c, float* o) {
            o[0] = F(c).jitter[0];
            o[1] = F(c).jitter[1];
        });
    }

    UniformTable::~UniformTable() = default;

    void UniformTable::Add(const char* name, int components, Fn fn) {
        Entry e;
        e.fn = std::move(fn);
        e.components = components;
        entries[name] = std::move(e);
    }

    bool UniformTable::Known(const std::string& name) const {
        return entries.contains(name) || (custom && custom->Has(name));
    }

    bool UniformTable::Evaluate(const std::string& name, const Context& ctx, float* out,
                                int& components) const {
        const auto it = entries.find(name);
        if (it != entries.end()) {
            it->second.fn(ctx, out);
            components = it->second.components;
            return true;
        }
        if (custom && custom->Get(name, out, components))
            return true;
        return false;
    }

    bool UniformTable::Scalar(const std::string& name, const Context& ctx, double& out) const {
        float tmp[96] = {};
        int comps = 0;
        if (!Evaluate(name, ctx, tmp, comps))
            return false;
        out = tmp[0];
        return true;
    }

    int NaturalComponents(const UniformDecl& d) {
        return d.components;
    }

    UniformTable::RegisterBinding UniformTable::BindRegisters(const UniformDecl& d) const {
        const auto* entry = static_cast<const Entry*>(Lookup(d.name));
        if (!entry || d.regs <= 0 || d.regs > 256 || entry->components <= 0 || entry->components > d.regs * 4)
            return {entry, false};

        // Natural values occupy consecutive floats. Register arrays and matrix
        // columns are padded to four floats, and narrower declarations truncate.
        const int count = std::max(1, d.arrayCount);
        if (d.type == "mat4")
            return {entry,
                    d.components == 16 && d.regsPerElement == 4 && d.regs % 4 == 0 && d.regs / 4 == count};
        if (d.type.starts_with("mat") || d.regsPerElement != 1 || d.regs != count)
            return {entry, false};
        return {entry,
                d.components == 4 || (count == 1 && d.components >= entry->components && d.components < 4)};
    }

    void PackUniform(const UniformDecl& d, const float* natural, float* regs) {
        const int count = std::max(1, d.arrayCount);
        const bool matrix = d.type.starts_with("mat");
        std::memset(regs, 0, sizeof(float) * 4 * static_cast<size_t>(d.regs));
        for (int e = 0; e < count; e++) {
            const float* src = natural + e * d.components;
            float* dst = regs + e * d.regsPerElement * 4;
            if (!matrix) {
                for (int i = 0; i < d.components && i < 4; i++)
                    dst[i] = src[i];
            } else if (d.type == "mat4") {
                std::memcpy(dst, src, 16 * sizeof(float));
            } else {
                const int dim = d.type == "mat3" ? 3 : 2;
                for (int col = 0; col < dim; col++)
                    for (int row = 0; row < dim; row++)
                        dst[col * 4 + row] = src[col * dim + row];
            }
        }
    }
}
