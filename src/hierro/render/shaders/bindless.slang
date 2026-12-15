#pragma once

// Unified descriptor access for both binding models. The heap backend maps
// these set-0 bindings onto VK_EXT_descriptor_heap ranges at pipeline creation.
[[vk::binding(0, 0)]] Texture2D<float4> hierro_sampled_images[];
[[vk::binding(0, 0)]] TextureCube<float4> hierro_sampled_cubes[];
[[vk::binding(1, 0)]] RWTexture2D<float4> hierro_storage_images[];
[[vk::binding(2, 0)]] SamplerState hierro_samplers[];

Texture2D<float4> hierro_texture(uint idx) {
  return hierro_sampled_images[NonUniformResourceIndex(idx)];
}
TextureCube<float4> hierro_texture_cube(uint idx) {
  return hierro_sampled_cubes[NonUniformResourceIndex(idx)];
}
RWTexture2D<float4> hierro_storage_image(uint idx) {
  return hierro_storage_images[NonUniformResourceIndex(idx)];
}
SamplerState hierro_sampler(uint idx) {
  return hierro_samplers[NonUniformResourceIndex(idx)];
}
