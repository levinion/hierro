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

ConstantBuffer<UniformBuffer> ubo;

struct VSOutput {
  float4 pos : SV_Position;
  float3 color;
  float2 tex_coord;
};

Sampler2D texture;

[shader("vertex")]
VSOutput vertMain(VSInput input) {
  VSOutput output;
  output.pos =
    mul(ubo.proj, mul(ubo.view, mul(ubo.model, float4(input.pos, 1.0))));
  output.color = input.color;
  output.tex_coord = input.tex_coord;
  return output;
}

[shader("fragment")]
float4 fragMain(VSOutput input) : SV_Target {
  return texture.Sample(input.tex_coord);
  // return float4(input.tex_coord, 0.0, 1.0);
}

