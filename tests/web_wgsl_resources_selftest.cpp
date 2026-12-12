#include "WgslResources.hpp"
#include <cassert>
#include <iostream>
using namespace perlin::jshader;
int main() {
    std::string shader = R"(
@binding(2)
@group(1) var depth : texture_2d<f32>;
@group(1)
@binding(0) var color: texture_2d<f32>;
@group(1) @binding(1) var samp: sampler;
@group(1) @binding(6) var unused: texture_2d<f32>;
@group(1) @binding(4) var shadow: texture_depth_2d;
@group(1) @binding(5) var cmp: sampler_comparison;
fn read() -> vec4<f32> {
  let value = textureLoad(depth, vec2<i32>(0, 0), 0i);
  let f = textureSampleLevel(depth, samp, vec2<f32>(0.0, 0.0), 2.0);
  let n = textureSample(color, samp, vec2<f32>(textureLoad(depth, vec2<i32>(1, 2), 0i).x));
  let g = textureGather(0i, depth, samp, vec2<f32>(0.0));
  let s = textureSampleCompare(shadow, cmp, vec2<f32>(0.0), 0.0);
  return n + f + g + value + vec4<f32>(s);
})";
    std::string error;
    assert(AdaptWgslResources(shader, {2, 4}, error));
    assert(shader.find("@group(1) @binding(2) var depth: texture_depth_2d;") != std::string::npos);
    assert(shader.find("@group(1) @binding(0) var color: texture_2d<f32>;") != std::string::npos);
    assert(shader.find("vec4<f32>(textureLoad(depth, vec2<i32>(0, 0), 0i), 0.0, 0.0, 1.0)") !=
           std::string::npos);
    assert(shader.find("textureSampleLevel(depth, samp, vec2<f32>(0.0, 0.0), 0i)") != std::string::npos);
    assert(shader.find("textureSample(color, samp, vec2<f32>(vec4<f32>(textureLoad(depth") !=
           std::string::npos);
    assert(shader.find("textureGather(depth, samp, vec2<f32>(0.0))") != std::string::npos);
    assert(shader.find("textureSampleCompare(shadow, cmp,") != std::string::npos);
    assert(shader.find("var unused") == std::string::npos);
    std::string tint = R"(
@group(1u) @binding(2u) var depthtex0_iris_t : texture_2d<f32>;
@binding( 3u ) @group( 1u ) var depthtex0_iris_s : sampler;
@group(1u) @binding(4u) var shadowtex0_iris_t : texture_depth_2d;
@group(1u) @binding(5u) var shadowtex0_iris_s : sampler_comparison;
@group(1u) @binding(0u) var colortex0_iris_t : texture_2d<f32>;
@group(1u) @binding(1u) var colortex0_iris_s : sampler;
@group(1u) @binding(7u) var unused_sampler : sampler;
fn main_inner(uv: vec2<f32>) -> vec4<f32> {
    let d = textureSampleLevel(depthtex0_iris_t, depthtex0_iris_s, uv, 0.0f).x;
    let e = textureLoad(depthtex0_iris_t, vec2<i32>(), 0i).x;
    let s = textureSampleCompare(shadowtex0_iris_t, shadowtex0_iris_s, uv, d);
    return textureSample(colortex0_iris_t, colortex0_iris_s, uv) * (s + e);
})";
    assert(AdaptWgslResources(tint, {2, 4}, error));
    assert(tint.find("@group(1) @binding(2) var depthtex0_iris_t: texture_depth_2d;") != std::string::npos);
    assert(tint.find("@group(1) @binding(3) var depthtex0_iris_s : sampler;") != std::string::npos);
    assert(tint.find("textureSampleLevel(depthtex0_iris_t, depthtex0_iris_s, uv, 0i)") != std::string::npos);
    assert(tint.find("vec4<f32>(textureLoad(depthtex0_iris_t, vec2<i32>(), 0i), 0.0, 0.0, 1.0).x") !=
           std::string::npos);
    assert(tint.find("textureSampleCompare(shadowtex0_iris_t, shadowtex0_iris_s, uv, d)") !=
           std::string::npos);
    assert(tint.find("var colortex0_iris_t : texture_2d<f32>;") != std::string::npos);
    assert(tint.find("unused_sampler") == std::string::npos);
    std::string bad =
        "@group(1) @binding(2) var depth: texture_2d<f32>; fn f() { let v = textureGather(index, depth, samp, uv); }";
    assert(!AdaptWgslResources(bad, {2}, error));
    std::cout << "WGSL resource adaptation passed\n";
}
