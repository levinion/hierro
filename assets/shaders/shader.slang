struct VSInput {
  float3 pos;
  float3 color;
  float2 tex_coord;
}

struct UniformBuffer {
  float4x4 model;
  float4x4 view;
  float4x4 proj;
};

struct PushData {
  uint texture_index;
  uint sampler_index;
  UniformBuffer* ubo;
};

[[vk::push_constant]]
PushData push;

struct VSOutput {
  float4 pos : SV_Position;
  float3 color;
  float2 tex_coord;
};

[shader("vertex")]
VSOutput vertMain(VSInput input) {
  VSOutput output;
  UniformBuffer ubo = *push.ubo;
  output.pos =
    mul(ubo.proj, mul(ubo.view, mul(ubo.model, float4(input.pos, 1.0))));
  output.color = input.color;
  output.tex_coord = input.tex_coord;
  return output;
}

[shader("fragment")]
float4 fragMain(VSOutput input) : SV_Target {
  Texture2D texture = (DescriptorHandle<Texture2D>)push.texture_index;
  SamplerState sampler = (DescriptorHandle<SamplerState>)push.sampler_index;
  return texture.Sample(sampler, input.tex_coord);
}

