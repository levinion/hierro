#include "hierro/hierro.hpp"
#include "hierro/render/app/render_resolution.hpp"
#include "check.hpp"
#include <algorithm>
#include <limits>
#include <string>
#include <vector>

namespace {

struct GpuConceptPush {
  uint32_t value = 0;
};

struct GpuConceptOversizedPush {
  float values[33];
};

struct alignas(16) GpuConceptUniform {
  float values[4];
};

static_assert(hierro::GpuTrivialData<GpuConceptPush>);
static_assert(hierro::GpuPushConstant<GpuConceptPush>);
static_assert(!hierro::GpuPushConstant<GpuConceptOversizedPush>);
static_assert(hierro::GpuUniform<GpuConceptUniform>);

struct FillImagePush {
  uint32_t out_img = 0;
  uint32_t pad0 = 0;
  uint32_t width = 1;
  uint32_t height = 1;
};

hierro::Status run() {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
  auto& graph = renderer->graph();
  auto color = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  auto other = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  auto result = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  std::vector<std::string> order;
  auto record = [&](std::string name) {
    return [&, name](hierro::RenderContext&) -> hierro::Status {
      order.push_back(name);
      return hierro::Ok();
    };
  };
  auto& first = graph.add_pass("first").write(color).on_execute(record("first"));
  graph.add_pass("overwrite").write(color).preserve().on_execute(record("overwrite"));
  auto& independent = graph.add_pass("independent").write(other).on_execute(record("independent"));
  graph.add_pass("consume").read(color).write(result).on_execute(record("consume"));
  first.after(independent);

  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  test::check(
    order == std::vector<std::string>({ "independent", "first", "overwrite", "consume" }),
    "topological order respects explicit edges and RAW/WAW hazards"
  );
  order.clear();
  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  test::check(
    order == std::vector<std::string>({ "independent", "first", "overwrite", "consume" }),
    "schedule is stable across frames"
  );

  auto& tail = graph.add_pass("tail").on_execute(record("tail"));
  order.clear();
  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  test::check(
    order == std::vector<std::string>({ "independent", "first", "overwrite", "consume", "tail" }),
    "adding a pass after the first frame rebuilds the schedule"
  );

  independent.after(tail);
  order.clear();
  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  test::check(
    order == std::vector<std::string>({ "tail", "independent", "first", "overwrite", "consume" }),
    "adding a non-cyclic dependency rebuilds and reorders the schedule"
  );

  independent.after(first);
  order.clear();
  auto cycle = renderer->render_frame();
  test::check(
    !cycle && cycle.error().code == hierro::Code::InvalidArgument,
    "dependency cycle rejected"
  );
  test::check(order.empty(), "cycle rejected before callbacks");
  if (!cycle) {
    const auto& message = cycle.error().message;
    test::check(
      message.contains("pass 'first'") && message.contains("pass 'independent'"),
      "pass cycle diagnostic names every pass in the cycle"
    );
    test::check(
      message.contains("explicit:") && message.contains(".after("),
      "pass cycle diagnostic includes the explicit edge reason"
    );
  }

  HIERRO_ASSIGN_OR_RETURN(auto second, hierro::Renderer::init_headless({ 8, 8 }));
  auto& reordered = second->graph();
  auto source = reordered.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  auto output = reordered.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  auto& reader =
    reordered.add_pass("reader").read(source).write(output).on_execute(record("reader"));
  auto& writer = reordered.add_pass("writer").write(source).on_execute(record("writer"));
  reader.after(writer);
  HIERRO_RETURN_IF_ERROR(second->render_frame());
  test::check(
    order == std::vector<std::string>({ "writer", "reader" }),
    "explicit producer may follow its consumer in declaration order"
  );

  hierro::Pass foreign("foreign");
  reader.after(foreign);
  auto invalid = second->render_frame();
  test::check(
    !invalid && invalid.error().code == hierro::Code::InvalidArgument,
    "foreign pass dependency rejected"
  );
  return hierro::Ok();
}

hierro::Status run_debug_images() {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
  auto& graph = renderer->graph();
  const auto zeta = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  const auto alpha = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  graph.set_debug_name(zeta, "zeta");
  graph.set_debug_name(alpha, "alpha");
  const auto images = graph.debug_images();
  test::check(
    images.size() == 2 && images[0].name == "alpha" && images[0].id == alpha
      && images[1].name == "zeta" && images[1].id == zeta,
    "RenderGraph exposes named images in lexicographic order"
  );

  auto& pass = graph.add_pass("debug_pass").write(alpha).on_execute(
    [](hierro::RenderContext&) -> hierro::Status { return hierro::Ok(); }
  );
  const auto id = pass.id();
  test::check(id != hierro::PassId{}, "RenderGraph assigns PassId values");
  test::check(graph.pass(id) == &pass, "RenderGraph resolves a PassId to its pass");
  test::check(
    graph.pass(hierro::PassId{}) == nullptr,
    "invalid PassId has no pass"
  );
  const hierro::RenderGraph& const_graph = graph;
  test::check(const_graph.pass(id) == &pass, "const RenderGraph resolves a PassId");
  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  const auto infos = graph.pass_infos();
  const auto found = std::find_if(infos.begin(), infos.end(), [id](const auto& info) {
    return info.id == id;
  });
  test::check(found != infos.end(), "PassInfo carries the stable PassId");
  return hierro::Ok();
}

hierro::Status run_storage_target_scaled() {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
  auto& graph = renderer->graph();
  auto storage = graph.add_storage_target_scaled(hierro::Format::eR8G8B8A8Unorm, 16);
  auto& pass = graph.add_pass("storage_scaled");
  pass.write(storage);
  HIERRO_RETURN_IF_ERROR(pass.attach_compute_pipeline("shaders/fill_image.spv"));
  pass.on_execute([storage](hierro::RenderContext& ctx) -> hierro::Status {
    HIERRO_ASSIGN_OR_RETURN(auto output, ctx.storage(storage));
    const auto extent = ctx.extent();
    ctx.push_data(FillImagePush { output, 0, extent.width, extent.height });
    return ctx.dispatch_2d(extent.width, extent.height, 8, 8);
  });
  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  HIERRO_ASSIGN_OR_RETURN(auto pixels, renderer->readback<uint8_t>(storage));
  test::check(
    pixels.size() == size_t(1) * 1 * 4,
    "add_storage_target_scaled clamps a tiny target to at least 1x1"
  );

  HIERRO_ASSIGN_OR_RETURN(auto larger, hierro::Renderer::init_headless({ 64, 48 }));
  auto& larger_graph = larger->graph();
  auto larger_storage = larger_graph.add_storage_target_scaled(hierro::Format::eR8G8B8A8Unorm, 2);
  auto& larger_pass = larger_graph.add_pass("storage_scaled_large");
  larger_pass.write(larger_storage);
  HIERRO_RETURN_IF_ERROR(larger_pass.attach_compute_pipeline("shaders/fill_image.spv"));
  larger_pass.on_execute([larger_storage](hierro::RenderContext& ctx) -> hierro::Status {
    HIERRO_ASSIGN_OR_RETURN(auto output, ctx.storage(larger_storage));
    const auto extent = ctx.extent();
    ctx.push_data(FillImagePush { output, 0, extent.width, extent.height });
    return ctx.dispatch_2d(extent.width, extent.height, 8, 8);
  });
  HIERRO_RETURN_IF_ERROR(larger->render_frame());
  HIERRO_ASSIGN_OR_RETURN(auto larger_pixels, larger->readback<uint8_t>(larger_storage));
  test::check(
    larger_pixels.size() == size_t(32) * 24 * 4,
    "add_storage_target_scaled divides the target extent by the divisor"
  );
  return hierro::Ok();
}

hierro::Status run_copy_pass() {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
  auto& graph = renderer->graph();
  const auto source = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  const auto destination = graph.add_storage_target(hierro::Format::eR8G8B8A8Unorm);
  graph.add_pass("copy_source")
    .write_color(
      hierro::ColorAttachment { source, hierro::LoadOp::eClear, { 1.f, 0.25f, 0.f, 1.f } }
    );
  graph.add_copy_pass("hardware_copy", source, destination);
  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  HIERRO_ASSIGN_OR_RETURN(auto source_pixels, renderer->readback<uint8_t>(source));
  HIERRO_ASSIGN_OR_RETURN(auto destination_pixels, renderer->readback<uint8_t>(destination));
  test::check(
    source_pixels.size() >= 4 && source_pixels[0] > 200 && source_pixels[1] < 100,
    "copy source color target is initialized"
  );
  test::check(
    source_pixels == destination_pixels,
    "add_copy_pass copies a color target with transfer layouts"
  );
  return hierro::Ok();
}

hierro::Status run_multiple_depth_targets() {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
  auto& graph = renderer->graph();
  auto depth0 = graph.add_depth_target();
  auto depth1 = graph.add_depth_target();
  graph.add_pass("two_depth_targets").write(depth0, depth1);
  auto status = renderer->render_frame();
  test::check(
    !status && status.error().code == hierro::Code::InvalidArgument,
    "pass writing multiple depth targets is rejected"
  );
  return hierro::Ok();
}

hierro::Status run_attachment_load_ops() {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
  auto& graph = renderer->graph();
  auto cleared = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  auto loaded = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);

  graph.add_pass("seed").write_color(
    hierro::ColorAttachment { loaded, hierro::LoadOp::eClear, { 0.f, 1.f, 0.f, 1.f } }
  );
  graph.add_pass("mix")
    .write_color(
      hierro::ColorAttachment { cleared, hierro::LoadOp::eClear, { 1.f, 0.f, 0.f, 1.f } }
    )
    .write_color(hierro::ColorAttachment { loaded, hierro::LoadOp::eLoad, { 0.f, 0.f, 0.f, 1.f } });

  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  HIERRO_ASSIGN_OR_RETURN(auto clear_pixels, renderer->readback<uint8_t>(cleared));
  HIERRO_ASSIGN_OR_RETURN(auto load_pixels, renderer->readback<uint8_t>(loaded));

  bool clear_ok = clear_pixels.size() == 8 * 8 * 4;
  for (size_t i = 0; clear_ok && i < clear_pixels.size(); i += 4) {
    clear_ok = clear_pixels[i] == 255 && clear_pixels[i + 1] == 0 && clear_pixels[i + 2] == 0
      && clear_pixels[i + 3] == 255;
  }
  bool load_ok = load_pixels.size() == 8 * 8 * 4;
  for (size_t i = 0; load_ok && i < load_pixels.size(); i += 4) {
    load_ok = load_pixels[i] == 0 && load_pixels[i + 1] == 255 && load_pixels[i + 2] == 0
      && load_pixels[i + 3] == 255;
  }
  test::check(clear_ok, "per-attachment eClear uses its own clear color");
  test::check(load_ok, "per-attachment eLoad preserves initialized content");
  return hierro::Ok();
}

hierro::Status run_fixed_depth_extent() {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
  auto& graph = renderer->graph();
  auto color = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm, { 64, 64 });
  auto depth = graph.add_depth_target(hierro::Format::eD32Sfloat, { 64, 64 });
  graph.add_pass("fixed_extent")
    .write_color(hierro::ColorAttachment { color, hierro::LoadOp::eClear, { 0.f, 0.f, 1.f, 1.f } })
    .write_depth(hierro::DepthAttachment { depth, hierro::LoadOp::eClear, 0.5f, 0 });

  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  HIERRO_ASSIGN_OR_RETURN(auto first, renderer->readback<uint8_t>(color));
  test::check(first.size() == 64 * 64 * 4, "fixed targets render at their requested extent");

  HIERRO_RETURN_IF_ERROR(renderer->resize_headless({ 32, 32 }));
  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  HIERRO_ASSIGN_OR_RETURN(auto second, renderer->readback<uint8_t>(color));
  test::check(
    second.size() == 64 * 64 * 4,
    "fixed-size depth target keeps its extent across headless resize"
  );
  return hierro::Ok();
}

hierro::Status run_culling_keeps_load_producer() {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
  auto& graph = renderer->graph();
  auto overlay = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  auto output = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  std::vector<std::string> order;
  auto record = [&](std::string name) {
    return [&, name](hierro::RenderContext&) -> hierro::Status {
      order.push_back(name);
      return hierro::Ok();
    };
  };
  graph.add_pass("underlay")
    .write_color(
      hierro::ColorAttachment { overlay, hierro::LoadOp::eClear, { 1.f, 0.f, 0.f, 1.f } }
    )
    .on_execute(record("underlay"));
  graph.add_pass("overlay")
    .write_color(hierro::ColorAttachment { overlay, hierro::LoadOp::eLoad, { 0.f, 0.f, 0.f, 1.f } })
    .write_color(hierro::ColorAttachment { output, hierro::LoadOp::eClear, { 0.f, 0.f, 0.f, 1.f } })
    .on_execute(record("overlay"));
  graph.export_image(output);

  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  test::check(
    order == std::vector<std::string>({ "underlay", "overlay" }),
    "dead culling keeps the producer of an eLoad attachment"
  );
  return hierro::Ok();
}

hierro::Status run_dead_pass_culling() {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
  auto& graph = renderer->graph();
  auto exported = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  auto unexported = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  std::vector<std::string> order;
  auto record = [&](std::string name) {
    return [&, name](hierro::RenderContext&) -> hierro::Status {
      order.push_back(name);
      return hierro::Ok();
    };
  };
  auto& dead = graph.add_pass("dead").write(unexported).on_execute(record("dead"));
  auto& used = graph.add_pass("used").write(exported).on_execute(record("used"));
  test::check(dead.enabled(), "passes are enabled by default");
  graph.export_image(exported);

  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  test::check(
    order == std::vector<std::string>({ "used" }),
    "dead passes without a root path are culled"
  );
  bool dead_culled = false;
  bool used_culled = true;
  const auto pass_infos = graph.pass_infos();
  for (const auto& info : pass_infos) {
    if (info.name == "dead") {
      dead_culled = info.culled;
    }
    if (info.name == "used") {
      used_culled = info.culled;
    }
  }
  test::check(dead_culled && !used_culled, "pass_infos reports dead-pass culling");
  test::check(
    !pass_infos.empty() && pass_infos.front().name == "used",
    "pass_infos lists scheduled passes before inactive passes"
  );
  test::check(
    !pass_infos.empty() && !pass_infos.front().writes.empty(),
    "pass_infos exposes images written by scheduled passes"
  );
  graph.add_diagnostic("test diagnostic");
  test::check(
    graph.diagnostics().size() == 1 && graph.diagnostics().front() == "test diagnostic",
    "render graph diagnostics are observable"
  );

  used.set_enabled(false);
  test::check(!used.enabled(), "set_enabled(false) is observable");
  order.clear();
  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  test::check(
    order == std::vector<std::string>({ "dead" }),
    "disabled exported writer is skipped and no longer roots culling"
  );
  return hierro::Ok();
}

hierro::Status run_access_invalidation(bool add_write) {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
  auto& graph = renderer->graph();
  auto target = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  std::vector<std::string> order;
  auto record = [&](std::string name) {
    return [&, name](hierro::RenderContext&) -> hierro::Status {
      order.push_back(name);
      return hierro::Ok();
    };
  };
  graph.add_pass("seed").write(target).on_execute(record("seed"));
  auto& early = graph.add_pass("early").on_execute(record("early"));
  auto& middle = graph.add_pass("middle").on_execute(record("middle"));
  auto& late = graph.add_pass("late").on_execute(record("late"));
  early.after(late);
  if (add_write) {
    early.read(target);
  } else {
    middle.write(target);
  }

  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  test::check(
    order == std::vector<std::string>({ "seed", "middle", "late", "early" }),
    "initial access schedule is cached"
  );
  // The new RAW/WAR hazard early -> middle must change the cached order.
  if (add_write) {
    middle.write(target);
  } else {
    early.read(target);
  }
  order.clear();
  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  const auto expected = std::vector<std::string>({ "seed", "late", "early", "middle" });
  test::check(
    order == expected,
    add_write ? "write() after the first frame rebuilds the schedule"
              : "read() after the first frame rebuilds the schedule"
  );
  order.clear();
  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  test::check(order == expected, "rebuilt access schedule remains stable");
  return hierro::Ok();
}

hierro::Status run_named_blackboard() {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
  auto& graph = renderer->graph();
  auto fixed = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm, { 24, 16 });
  auto dynamic = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  graph.set_debug_name(fixed, "scene.color");
  auto images = graph.debug_images();
  test::check(
    std::any_of(images.begin(), images.end(), [fixed](const auto& entry) {
      return entry.id == fixed && entry.name == "scene.color";
    }),
    "set_debug_name assigns an inspector name"
  );
  graph.set_debug_name(fixed, "scene.color.renamed");
  images = graph.debug_images();
  test::check(
    std::any_of(images.begin(), images.end(), [fixed](const auto& entry) {
      return entry.id == fixed && entry.name == "scene.color.renamed";
    }),
    "set_debug_name replaces an inspector name"
  );
  test::check(
    graph.image_extent(fixed) == hierro::Extent2D { 24, 16 },
    "fixed image extent is exposed"
  );
  test::check(!graph.image_extent(dynamic).has_value(), "dynamic image extent is not exposed");
  test::check(
    !graph.image_extent(hierro::ImageId::swapchain()).has_value(),
    "swapchain extent is not exposed"
  );
  test::check(
    !graph.image_extent(hierro::ImageId{}).has_value(),
    "invalid image extent is null"
  );

  const hierro::BufferId buffer { 42 };
  graph.set_debug_name(buffer, "scene.buffer");
  graph.set_debug_name(hierro::BufferId{}, "ignored");
  return hierro::Ok();
}

hierro::Status run_scaled_targets() {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 64, 64 }));
  auto& graph = renderer->graph();
  auto half = graph.add_color_target_scaled(hierro::Format::eR8G8B8A8Unorm, 2);
  auto eighth = graph.add_color_target_scaled(hierro::Format::eR8G8B8A8Unorm, 8);
  graph.add_pass("half_clear")
    .write_color(hierro::ColorAttachment { half, hierro::LoadOp::eClear, { 1.f, 0.f, 0.f, 1.f } });
  graph.add_pass("eighth_clear")
    .write_color(
      hierro::ColorAttachment { eighth, hierro::LoadOp::eClear, { 0.f, 1.f, 0.f, 1.f } }
    );

  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  HIERRO_ASSIGN_OR_RETURN(auto half_readback, renderer->readback_image(half));
  HIERRO_ASSIGN_OR_RETURN(auto eighth_readback, renderer->readback_image(eighth));
  test::check(
    half_readback.width == 32 && half_readback.height == 32,
    "scaled target divides the dynamic extent"
  );
  test::check(
    eighth_readback.width == 8 && eighth_readback.height == 8,
    "scaled target supports larger divisors"
  );

  HIERRO_RETURN_IF_ERROR(renderer->resize_headless({ 8, 8 }));
  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  HIERRO_ASSIGN_OR_RETURN(auto min_readback, renderer->readback_image(eighth));
  test::check(
    min_readback.width == 1 && min_readback.height == 1,
    "scaled targets clamp to at least one pixel"
  );
  return hierro::Ok();
}

hierro::Status run_msaa_target_and_resolve() {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 32, 32 }));
  auto& graph = renderer->graph();
  const auto requested = hierro::SampleCount::e4;
  auto msaa = graph.add_color_target(hierro::Format::eR16G16B16A16F, requested);
  auto resolved = graph.add_color_target(hierro::Format::eR16G16B16A16F);
  auto depth = graph.add_depth_target(hierro::Format::eD32Sfloat, requested);
  const auto actual = renderer->clamp_sample_count(requested);
  test::check(
    graph.image_samples(msaa) == actual,
    "MSAA color target exposes the hardware-clamped sample count"
  );
  test::check(
    graph.image_samples(depth) == actual,
    "MSAA depth target exposes the hardware-clamped sample count"
  );
  auto& pass =
    graph.add_pass("msaa_resolve")
      .write_color(
        hierro::ColorAttachment { msaa, hierro::LoadOp::eClear, { 0.f, 0.f, 0.f, 1.f }, resolved }
      )
      .write(depth);
  pass.clear_depth(1.f);
  hierro::SampleCount observed_samples = hierro::SampleCount::e1;
  pass.on_execute([&](hierro::RenderContext& ctx) -> hierro::Status {
    observed_samples = ctx.target_samples();
    return hierro::Ok();
  });
  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  test::check(
    observed_samples == actual,
    "RenderContext::target_samples reports the primary attachment sample count"
  );
  return hierro::Ok();
}

hierro::Status run_auxiliary_pipeline() {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
  auto& graph = renderer->graph();
  auto color = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  auto& pass = graph.add_pass("pipeline_variants").write(color);
  HIERRO_RETURN_IF_ERROR(pass.attach_pipeline("shaders/geometry.spv"));
  auto* original = pass.pipeline;
  HIERRO_ASSIGN_OR_RETURN(
    auto* alternate,
    pass.create_pipeline(
      "shaders/geometry.spv",
      hierro::GraphicsPipelineState { .cull_mode = hierro::CullMode::eBack }
    )
  );
  test::check(alternate != nullptr, "Pass::create_pipeline creates an auxiliary pipeline");
  test::check(pass.pipeline == original, "Pass::create_pipeline preserves the attached pipeline");
  return hierro::Ok();
}

hierro::Status run_dynamic_read() {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
  auto& graph = renderer->graph();
  auto source = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  auto output = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  graph.export_image(output);
  std::vector<std::string> order;
  auto record = [&](std::string name) {
    return [&, name](hierro::RenderContext&) -> hierro::Status {
      order.push_back(name);
      return hierro::Ok();
    };
  };
  graph.add_pass("preview_writer").write(source).on_execute(record("writer"));
  auto& reader = graph.add_pass("preview_reader").write(output).on_execute(record("reader"));

  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  test::check(
    order == std::vector<std::string>({ "reader" }),
    "unused preview source is culled before a dynamic read is requested"
  );

  order.clear();
  reader.set_dynamic_read(source);
  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  test::check(
    order == std::vector<std::string>({ "writer", "reader" }),
    "dynamic read keeps its producer and invalidates the schedule"
  );

  order.clear();
  reader.set_dynamic_read(hierro::ImageId{});
  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  test::check(
    order == std::vector<std::string>({ "reader" }),
    "clearing a dynamic read removes the dependency again"
  );
  return hierro::Ok();
}

hierro::Status run_resource_cycle_diagnostics() {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
  auto& graph = renderer->graph();
  const auto ab = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  const auto ac = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  const auto bc = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  graph.set_debug_name(ab, "cycle.image_ab");
  graph.set_debug_name(ac, "cycle.image_ac");
  graph.set_debug_name(bc, "cycle.image_bc");

  auto& a = graph.add_pass("cycle_a").write(ab).write(ac);
  graph.add_pass("cycle_c").read(ac).write(bc);
  auto& b = graph.add_pass("cycle_b").read(ab).read(bc);
  a.after(b);

  auto status = renderer->render_frame();
  test::check(
    !status && status.error().code == hierro::Code::InvalidArgument,
    "resource dependency cycle rejected"
  );
  if (!status) {
    const auto& message = status.error().message;
    test::check(
      message.contains("pass 'cycle_a'") && message.contains("pass 'cycle_b'")
        && message.contains("pass 'cycle_c'"),
      "resource cycle diagnostic names every pass in the cycle"
    );
    test::check(
      message.contains("cycle.image_ab") && message.contains("image '"),
      "resource cycle diagnostic names the conflicting image"
    );
    test::check(
      message.contains("reversed by explicit path"),
      "resource cycle diagnostic explains the reversed implicit edge"
    );
  }
  return hierro::Ok();
}

hierro::Status run_phase_ordering() {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
  auto& graph = renderer->graph();
  const auto target = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  graph.export_image(target);
  std::vector<std::string> order;
  auto record = [&](std::string name) {
    return [&, name](hierro::RenderContext&) -> hierro::Status {
      order.push_back(name);
      return hierro::Ok();
    };
  };

  auto& high = graph.add_pass("phase_900").write(target).on_execute(record("900"));
  high.set_phase(900);
  test::check(high.phase() == 900, "Pass reports its declarative phase");
  auto& low = graph.add_pass("phase_400").write(target).on_execute(record("400"));
  low.set_phase(400);

  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  test::check(
    order == std::vector<std::string>({ "400", "900" }),
    "phase ordering schedules ascending phases despite reverse registration order"
  );
  return hierro::Ok();
}

hierro::Status run_phase_explicit_ordering() {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
  auto& graph = renderer->graph();
  const auto target = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  graph.export_image(target);
  std::vector<std::string> order;
  auto record = [&](std::string name) {
    return [&, name](hierro::RenderContext&) -> hierro::Status {
      order.push_back(name);
      return hierro::Ok();
    };
  };

  auto& high = graph.add_pass("explicit_900").write(target).on_execute(record("900"));
  high.set_phase(900);
  auto& low = graph.add_pass("explicit_400").write(target).on_execute(record("400"));
  low.set_phase(400);
  low.after(high);

  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  test::check(
    order == std::vector<std::string>({ "900", "400" }),
    "explicit .after ordering wins over ascending phases"
  );
  return hierro::Ok();
}

hierro::Status run_transient_aliasing() {
  constexpr uint32_t W = 16;
  constexpr uint32_t H = 16;
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ W, H }));
  auto& graph = renderer->graph();
  const auto target_a = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm, { W, H });
  const auto helper_x = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm, { W, H });
  const auto target_b = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm, { W, H });
  const auto output = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm, { W, H });
  graph.export_image(output);
  const auto noop = [](hierro::RenderContext&) -> hierro::Status { return hierro::Ok(); };

  graph.add_pass("alias_seed_a")
    .write_color(
      hierro::ColorAttachment { target_a, hierro::LoadOp::eClear, { 1.f, 0.f, 0.f, 1.f } }
    )
    .on_execute(noop);
  graph.add_copy_pass("alias_copy_a_x", target_a, helper_x);
  graph.add_pass("alias_seed_b")
    .read(helper_x)
    .write_color(
      hierro::ColorAttachment { target_b, hierro::LoadOp::eClear, { 0.f, 0.f, 1.f, 1.f } }
    )
    .on_execute(noop);
  graph.add_copy_pass("alias_copy_b_c", target_b, output);

  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  HIERRO_ASSIGN_OR_RETURN(auto pixels, renderer->readback<uint8_t>(output));
  bool blue = pixels.size() == size_t(W) * H * 4;
  for (size_t i = 0; blue && i < pixels.size(); i += 4) {
    blue = pixels[i] == 0 && pixels[i + 1] == 0 && pixels[i + 2] == 255
      && pixels[i + 3] == 255;
  }
  test::check(blue, "aliased transient chain produces the expected final pixels");
  const size_t individual_bytes = size_t(W) * H * 4 * 3; // targetA, helperX, targetB
  test::check(
    graph.aliased_image_count() >= 2,
    "non-overlapping transient targets are bound to aliased memory"
  );
  test::check(
    graph.transient_memory_bytes() > 0 && graph.transient_memory_bytes() < individual_bytes,
    "transient image aliasing reduces peak image memory"
  );
  return hierro::Ok();
}

hierro::Status run_preserve_not_aliased() {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
  auto& graph = renderer->graph();
  const auto history = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm, { 8, 8 });
  const auto output = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm, { 8, 8 });
  graph.export_image(output);
  const auto noop = [](hierro::RenderContext&) -> hierro::Status { return hierro::Ok(); };

  auto& history_pass = graph.add_pass("preserve_history")
                         .write_color(
                           hierro::ColorAttachment {
                             history, hierro::LoadOp::eClear, { 0.f, 1.f, 0.f, 1.f },
                           }
                         );
  history_pass.preserve().on_execute(noop);
  graph.add_pass("preserve_output")
    .read(history)
    .write_color(
      hierro::ColorAttachment { output, hierro::LoadOp::eClear, { 1.f, 0.f, 0.f, 1.f } }
    )
    .on_execute(noop);

  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  test::check(
    graph.aliased_image_count() == 0,
    "preserve and cross-frame feedback targets are never aliased"
  );
  return hierro::Ok();
}

hierro::Status run_frame_plan_cache() {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
  auto& graph = renderer->graph();
  const auto source = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm, { 8, 8 });
  const auto preview = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm, { 8, 8 });
  const auto output = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm, { 8, 8 });
  graph.export_image(output);
  const auto noop = [](hierro::RenderContext&) -> hierro::Status { return hierro::Ok(); };

  graph.add_pass("cache_writer")
    .write_color(
      hierro::ColorAttachment { source, hierro::LoadOp::eClear, { 1.f, 0.f, 0.f, 1.f } }
    )
    .on_execute(noop);
  graph.add_pass("cache_preview_writer")
    .write_color(
      hierro::ColorAttachment { preview, hierro::LoadOp::eClear, { 0.f, 1.f, 0.f, 1.f } }
    )
    .on_execute(noop);
  auto& reader = graph.add_pass("cache_reader")
                   .read(source)
                   .write_color(
                     hierro::ColorAttachment {
                       output, hierro::LoadOp::eClear, { 0.f, 0.f, 1.f, 1.f },
                     }
                   );
  reader.on_execute(noop);

  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  test::check(
    graph.plan_compile_count() == 1 && !graph.last_frame_used_cached_plan(),
    "first frame compiles the startup FramePlan"
  );
  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  test::check(
    graph.plan_compile_count() == 2 && !graph.last_frame_used_cached_plan(),
    "layout-settled warm-up frame recompiles the FramePlan"
  );
  const uint64_t steady_compiles = graph.plan_compile_count();
  bool steady_hits = true;
  for (int frame = 0; frame < 3; ++frame) {
    HIERRO_RETURN_IF_ERROR(renderer->render_frame());
    steady_hits = steady_hits && graph.last_frame_used_cached_plan()
      && graph.plan_compile_count() == steady_compiles;
  }
  test::check(steady_hits, "steady-state frames replay the cached FramePlan");

  const uint64_t before_dynamic = graph.plan_compile_count();
  reader.set_dynamic_read(preview);
  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  test::check(
    !graph.last_frame_used_cached_plan() && graph.plan_compile_count() == before_dynamic + 1,
    "set_dynamic_read invalidates the FramePlan cache"
  );

  const uint64_t before_resize = graph.plan_compile_count();
  HIERRO_RETURN_IF_ERROR(renderer->resize_headless({ 16, 16 }));
  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  test::check(
    !graph.last_frame_used_cached_plan() && graph.plan_compile_count() == before_resize + 1,
    "headless resize invalidates the FramePlan cache"
  );

  const uint64_t before_add = graph.plan_compile_count();
  const auto added = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  graph.add_pass("cache_added")
    .write_color(
      hierro::ColorAttachment { added, hierro::LoadOp::eClear, { 0.f, 0.f, 0.f, 1.f } }
    )
    .on_execute(noop);
  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  test::check(
    !graph.last_frame_used_cached_plan() && graph.plan_compile_count() == before_add + 1,
    "adding a target and pass invalidates the FramePlan cache"
  );
  return hierro::Ok();
}

hierro::Status run_pass_toggle_across_frames() {
  constexpr uint32_t W = 16;
  constexpr uint32_t H = 16;
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ W, H }));
  auto& graph = renderer->graph();
  const auto scratch = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm, { W, H });
  const auto output = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm, { W, H });
  graph.export_image(output);
  const auto noop = [](hierro::RenderContext&) -> hierro::Status { return hierro::Ok(); };
  graph.add_pass("toggle_scratch")
    .write_color(
      hierro::ColorAttachment { scratch, hierro::LoadOp::eClear, { 0.f, 1.f, 0.f, 1.f } }
    )
    .on_execute(noop);
  auto& output_pass = graph.add_pass("toggle_output")
                        .write_color(
                          hierro::ColorAttachment {
                            output, hierro::LoadOp::eClear, { 1.f, 0.f, 0.f, 1.f },
                          }
                        );
  output_pass.on_execute(noop);
  const auto check_red = [&]() -> hierro::Status {
    HIERRO_ASSIGN_OR_RETURN(auto pixels, renderer->readback<uint8_t>(output));
    bool red = pixels.size() == size_t(W) * H * 4;
    for (size_t i = 0; red && i < pixels.size(); i += 4) {
      red = pixels[i] == 255 && pixels[i + 1] == 0 && pixels[i + 2] == 0
        && pixels[i + 3] == 255;
    }
    test::check(red, "toggled pass renders the expected output without corruption");
    return hierro::Ok();
  };

  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  HIERRO_RETURN_IF_ERROR(check_red());
  output_pass.set_enabled(false);
  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  output_pass.set_enabled(true);
  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  HIERRO_RETURN_IF_ERROR(check_red());
  return hierro::Ok();
}

hierro::Status run_barrier_plan_precision() {
  constexpr uint64_t kColorOutputStage = 0x00000400ULL;
  constexpr uint64_t kComputeStage = 0x00000800ULL;
  constexpr uint64_t kGraphicsBufferStage = 0x0000008AULL;
  constexpr uint64_t kShaderReadAccess = 0x00000020ULL;
  constexpr uint64_t kGraphicsBufferReadAccess = 0x00000021ULL;
  constexpr uint64_t kShaderWriteAccess = 0x00000040ULL;
  constexpr uint64_t kColorWriteAccess = 0x00000100ULL;
  constexpr uint64_t kAllCommandsStage = 0x00010000ULL;
  constexpr uint64_t kMemoryWriteAccess = 0x00010000ULL;
  constexpr uint32_t kShaderReadLayout = 5;
  const auto noop = [](hierro::RenderContext&) -> hierro::Status { return hierro::Ok(); };

  {
    HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 16, 16 }));
    auto& graph = renderer->graph();
    const auto target = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm, { 16, 16 });
    const auto first_out = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm, { 16, 16 });
    const auto compute_out = graph.add_storage_target(hierro::Format::eR8G8B8A8Unorm);

    graph.add_pass("barrier_writer")
      .write_color(hierro::ColorAttachment { target, hierro::LoadOp::eClear, { 1.f, 0.f, 0.f, 1.f } })
      .on_execute(noop);
    graph.add_pass("barrier_reader_first")
      .read(target)
      .write_color(hierro::ColorAttachment { first_out, hierro::LoadOp::eClear, { 0.f, 0.f, 0.f, 1.f } })
      .on_execute(noop);
    graph.add_pass("barrier_reader_second")
      .compute()
      .read(target)
      .write(compute_out)
      .on_execute(noop);
    HIERRO_RETURN_IF_ERROR(renderer->render_frame());

    const auto barriers = graph.last_compiled_barriers();
    const auto is_rar = [&](const hierro::RenderGraph::FramePlanBarrierInfo& barrier) {
      return barrier.pass == "barrier_reader_second"
        && barrier.kind == hierro::RenderGraph::FramePlanBarrierInfo::Kind::eImage
        && barrier.src_stage_mask == kColorOutputStage
        && barrier.src_access_mask == kColorWriteAccess
        && barrier.dst_stage_mask == kComputeStage
        && barrier.dst_access_mask == kShaderReadAccess;
    };
    test::check(
      std::ranges::any_of(barriers, is_rar)
        && !std::ranges::any_of(barriers, [&](const auto& barrier) {
          return barrier.pass == "barrier_reader_second"
            && barrier.kind == hierro::RenderGraph::FramePlanBarrierInfo::Kind::eImage
            && barrier.src_stage_mask == kAllCommandsStage
            && barrier.src_access_mask == kMemoryWriteAccess;
        }),
      "cross-stage read-after-read uses the last writer's exact stage and write access"
    );
  }

  {
    HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 16, 16 }));
    auto& graph = renderer->graph();
    hierro::BufferDesc desc;
    desc.size = 64;
    desc.usage = hierro::BufferUsage::eStorage;
    desc.host_visible = false;
    HIERRO_ASSIGN_OR_RETURN(auto buffer, hierro::Buffer::create(*renderer, desc));
    const auto id = graph.add_buffer("barrier_buffer", *buffer);
    const auto out = graph.add_storage_target(hierro::Format::eR8G8B8A8Unorm);

    graph.add_pass("barrier_buffer_writer").compute().write_buffer(id).on_execute(noop);
    graph.add_pass("barrier_buffer_reader_first").compute().read_buffer(id).write(out).on_execute(noop);
    graph.add_pass("barrier_buffer_reader_second").read_buffer(id).on_execute(noop);
    HIERRO_RETURN_IF_ERROR(renderer->render_frame());

    const auto barriers = graph.last_compiled_barriers();
    test::check(
      std::ranges::any_of(barriers, [&](const auto& barrier) {
        return barrier.pass == "barrier_buffer_reader_second"
          && barrier.kind == hierro::RenderGraph::FramePlanBarrierInfo::Kind::eBuffer
          && barrier.src_stage_mask == kComputeStage
          && barrier.src_access_mask == kShaderWriteAccess
          && barrier.dst_stage_mask == kGraphicsBufferStage
          && barrier.dst_access_mask == kGraphicsBufferReadAccess;
      }),
      "cross-stage buffer read-after-read uses the last writer's exact stage and write access"
    );
  }

  {
    HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
    std::vector<uint8_t> pixels(8u * 8u * 4u, 255u);
    hierro::TextureDesc desc {
      8,
      8,
      hierro::Format::eR8G8B8A8Unorm,
      pixels.data(),
    };
    HIERRO_ASSIGN_OR_RETURN(auto texture, renderer->resources().create_texture("imported_rar", desc));
    const auto imported = renderer->graph().add_texture(
      "imported_rar",
      *renderer->resources().get(texture)
    );
    auto& graph = renderer->graph();
    const auto first_out = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm, { 8, 8 });
    const auto second_out = graph.add_storage_target(hierro::Format::eR8G8B8A8Unorm);
    graph.add_pass("imported_reader_first")
      .read(imported)
      .write_color(hierro::ColorAttachment { first_out, hierro::LoadOp::eClear, { 0.f, 0.f, 0.f, 1.f } })
      .on_execute(noop);
    graph.add_pass("imported_reader_second")
      .compute()
      .read(imported)
      .write(second_out)
      .on_execute(noop);
    HIERRO_RETURN_IF_ERROR(renderer->render_frame());

    const auto barriers = graph.last_compiled_barriers();
    test::check(
      !std::ranges::any_of(barriers, [&](const auto& barrier) {
        return barrier.pass == "imported_reader_second"
          && barrier.kind == hierro::RenderGraph::FramePlanBarrierInfo::Kind::eImage
          && barrier.old_layout == kShaderReadLayout
          && barrier.new_layout == kShaderReadLayout;
      }),
      "an imported never-written texture needs no barrier for a later read scope"
    );
  }
  return hierro::Ok();
}

hierro::Status run_alias_plan_edge_cases() {
  constexpr uint32_t W = 16;
  constexpr uint32_t H = 16;
  const auto noop = [](hierro::RenderContext&) -> hierro::Status { return hierro::Ok(); };

  {
    HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ W, H }));
    auto& graph = renderer->graph();
    const auto a = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm, { W, H });
    const auto b = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm, { W, H });
    const auto out_a = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm, { W, H });
    const auto out_b = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm, { W, H });
    graph.export_image(out_a);
    graph.export_image(out_b);
    graph.add_pass("alias_recompile_a")
      .write_color(hierro::ColorAttachment { a, hierro::LoadOp::eClear, { 1.f, 0.f, 0.f, 1.f } })
      .on_execute(noop);
    graph.add_copy_pass("alias_recompile_copy_a", a, out_a);
    graph.add_pass("alias_recompile_b")
      .write_color(hierro::ColorAttachment { b, hierro::LoadOp::eClear, { 0.f, 0.f, 1.f, 1.f } })
      .on_execute(noop);
    graph.add_copy_pass("alias_recompile_copy_b", b, out_b);

    HIERRO_RETURN_IF_ERROR(renderer->render_frame());
    test::check(
      graph.aliased_image_count() >= 2,
      "aliasing test creates a shared image slot"
    );
    const auto memory_barrier_count = [&]() {
      size_t count = 0;
      for (const auto& barrier : graph.last_compiled_barriers()) {
        count += barrier.kind == hierro::RenderGraph::FramePlanBarrierInfo::Kind::eMemory ? 1u : 0u;
      }
      return count;
    };
    const size_t first_count = memory_barrier_count();
    test::check(first_count > 0, "aliased images record predecessor memory barriers");

    HIERRO_RETURN_IF_ERROR(renderer->render_frame());
    constexpr uint64_t kColorWriteAccess = 0x00000100ULL;
    size_t scoped_count = 0;
    bool all_scoped_to_writer = true;
    for (const auto& barrier : graph.last_compiled_barriers()) {
      if (barrier.kind != hierro::RenderGraph::FramePlanBarrierInfo::Kind::eMemory) {
        continue;
      }
      ++scoped_count;
      all_scoped_to_writer = all_scoped_to_writer
        && barrier.src_access_mask == kColorWriteAccess;
    }
    test::check(
      scoped_count == first_count && all_scoped_to_writer,
      "aliased memory barriers use the previous slot owner's write access"
    );

    const auto compiled_before = graph.plan_compile_count();
    graph.add_pass("alias_recompile_trailing").on_execute(noop);
    HIERRO_RETURN_IF_ERROR(renderer->render_frame());
    test::check(
      graph.plan_compile_count() > compiled_before
        && memory_barrier_count() == first_count,
      "frame-plan recompilation does not accumulate duplicate memory barriers"
    );
  }

  {
    HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ W, H }));
    auto& graph = renderer->graph();
    const auto single = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm, { W, H });
    const auto output = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm, { W, H });
    graph.export_image(output);
    graph.add_pass("single_slot_writer")
      .write_color(hierro::ColorAttachment { single, hierro::LoadOp::eClear, { 0.f, 1.f, 0.f, 1.f } })
      .on_execute(noop);
    graph.add_pass("single_slot_consumer")
      .read(single)
      .write_color(hierro::ColorAttachment { output, hierro::LoadOp::eClear, { 0.f, 0.f, 0.f, 1.f } })
      .on_execute(noop);

    HIERRO_RETURN_IF_ERROR(renderer->render_frame());
    test::check(
      graph.aliased_image_count() == 0 && graph.transient_memory_bytes() == 0,
      "a single transient image slot stays dedicated instead of aliasing itself"
    );
  }
  return hierro::Ok();
}

hierro::Status run_render_extent() {
  {
    const auto native = hierro::parse_render_resolution("native");
    const auto upper_native = hierro::parse_render_resolution("NATIVE");
    const auto hd = hierro::parse_render_resolution("1920x1080");
    const auto upper_x = hierro::parse_render_resolution(" 1280X720 ");
    test::check(
      native.valid && !native.extent.has_value() && upper_native.valid
        && !upper_native.extent.has_value(),
      "render resolution parser accepts native case-insensitively"
    );
    test::check(
      hd.valid && hd.extent == hierro::Extent2D { 1920, 1080 }
        && upper_x.valid && upper_x.extent == hierro::Extent2D { 1280, 720 },
      "render resolution parser accepts WxH with x or X separators"
    );
    bool invalid_rejected = true;
    for (const std::string_view value : {
           std::string_view {},
           std::string_view { "0x720" },
           std::string_view { "1920x0" },
           std::string_view { "1920*1080" },
           std::string_view { "1920x1080x2" },
           std::string_view { "abcx1080" },
           std::string_view { "-1x720" },
           std::string_view { "1920x" },
         }) {
      invalid_rejected = invalid_rejected && !hierro::parse_render_resolution(value).valid;
    }
    test::check(invalid_rejected, "render resolution parser rejects malformed values");
  }

  {
    HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 1920, 1080 }));
    auto& graph = renderer->graph();
    graph.set_render_extent(hierro::Extent2D { 1280, 720 });
    test::check(
      graph.render_extent() == hierro::Extent2D { 1280, 720 }
        && graph.explicit_render_extent() == hierro::Extent2D { 1280, 720 },
      "explicit render extent overrides the native display extent"
    );
    const auto color = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
    const auto depth = graph.add_depth_target(hierro::Format::eD32Sfloat);
    const auto storage = graph.add_storage_target(hierro::Format::eR8G8B8A8Unorm);
    const auto scaled_color =
      graph.add_color_target_scaled(hierro::Format::eR8G8B8A8Unorm, 2);
    const auto scaled_storage =
      graph.add_storage_target_scaled(hierro::Format::eR8G8B8A8Unorm, 4);
    const auto fixed = graph.add_color_target(
      hierro::Format::eR8G8B8A8Unorm,
      hierro::Extent2D { 96, 54 }
    );
    hierro::Extent2D color_extent {};
    hierro::Extent2D depth_extent {};
    hierro::Extent2D scaled_extent {};
    hierro::Extent2D fixed_extent {};
    const auto noop = [](hierro::RenderContext&) -> hierro::Status { return hierro::Ok(); };
    graph.add_pass("render_extent_color")
      .write_color(hierro::ColorAttachment {
        color,
        hierro::LoadOp::eClear,
        { 0.f, 0.f, 0.f, 1.f },
      })
      .on_execute([&](hierro::RenderContext& ctx) -> hierro::Status {
        color_extent = ctx.extent();
        return hierro::Ok();
      });
    graph.add_pass("render_extent_depth")
      .write_depth(hierro::DepthAttachment { depth, hierro::LoadOp::eClear, 1.f, 0 })
      .on_execute([&](hierro::RenderContext& ctx) -> hierro::Status {
        depth_extent = ctx.extent();
        return hierro::Ok();
      });
    graph.add_pass("render_extent_storage")
      .compute()
      .write(storage, scaled_storage)
      .on_execute(noop);
    graph.add_pass("render_extent_scaled")
      .write_color(hierro::ColorAttachment {
        scaled_color,
        hierro::LoadOp::eClear,
        { 0.f, 0.f, 0.f, 1.f },
      })
      .on_execute([&](hierro::RenderContext& ctx) -> hierro::Status {
        scaled_extent = ctx.extent();
        return hierro::Ok();
      });
    graph.add_pass("render_extent_fixed")
      .write_color(hierro::ColorAttachment {
        fixed,
        hierro::LoadOp::eClear,
        { 0.f, 0.f, 0.f, 1.f },
      })
      .on_execute([&](hierro::RenderContext& ctx) -> hierro::Status {
        fixed_extent = ctx.extent();
        return hierro::Ok();
      });

    HIERRO_RETURN_IF_ERROR(renderer->render_frame());
    test::check(
      color_extent == hierro::Extent2D { 1280, 720 }
        && depth_extent == hierro::Extent2D { 1280, 720 },
      "dynamic color and depth targets use the explicit internal render extent"
    );
    test::check(
      scaled_extent == hierro::Extent2D { 640, 360 }
        && fixed_extent == hierro::Extent2D { 96, 54 },
      "scaled targets follow the render extent while fixed targets stay fixed"
    );
    HIERRO_ASSIGN_OR_RETURN(auto color_image, renderer->readback_image(color));
    HIERRO_ASSIGN_OR_RETURN(auto storage_image, renderer->readback_image(storage));
    HIERRO_ASSIGN_OR_RETURN(auto scaled_image, renderer->readback_image(scaled_color));
    HIERRO_ASSIGN_OR_RETURN(auto scaled_storage_image, renderer->readback_image(scaled_storage));
    test::check(
      color_image.width == 1280 && color_image.height == 720
        && storage_image.width == 1280 && storage_image.height == 720,
      "unscaled dynamic size and storage targets allocate at the explicit extent"
    );
    test::check(
      scaled_image.width == 640 && scaled_image.height == 360
        && scaled_storage_image.width == 320 && scaled_storage_image.height == 180,
      "scaled color and storage targets divide the explicit extent"
    );
  }

  {
    HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 1600, 900 }));
    auto& graph = renderer->graph();
    graph.set_render_extent(hierro::Extent2D { 0, 0 });
    test::check(
      !graph.explicit_render_extent().has_value()
        && graph.render_extent() == hierro::Extent2D { 1600, 900 },
      "zero render extent is treated as native display resolution"
    );
    graph.set_render_extent(hierro::Extent2D { 800, 450 });
    const auto a = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
    const auto b = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
    const auto out_a = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
    const auto out_b = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
    graph.export_image(out_a);
    graph.export_image(out_b);
    hierro::Extent2D pass_extent {};
    const auto noop = [](hierro::RenderContext&) -> hierro::Status { return hierro::Ok(); };
    graph.add_pass("render_extent_resize_a")
      .write_color(
        hierro::ColorAttachment { a, hierro::LoadOp::eClear, { 1.f, 0.f, 0.f, 1.f } }
      )
      .on_execute([&](hierro::RenderContext& ctx) -> hierro::Status {
        pass_extent = ctx.extent();
        return hierro::Ok();
      });
    graph.add_copy_pass("render_extent_copy_a", a, out_a);
    graph.add_pass("render_extent_resize_b")
      .write_color(
        hierro::ColorAttachment { b, hierro::LoadOp::eClear, { 0.f, 0.f, 1.f, 1.f } }
      )
      .on_execute(noop);
    graph.add_copy_pass("render_extent_copy_b", b, out_b);

    for (uint32_t frame = 0; frame < 3; ++frame) {
      HIERRO_RETURN_IF_ERROR(renderer->render_frame());
    }
    test::check(
      graph.aliased_image_count() >= 2 && pass_extent == hierro::Extent2D { 800, 450 },
      "dynamic alias targets follow the explicit render extent"
    );
    const uint64_t compiled_before_noop = graph.plan_compile_count();
    graph.set_render_extent(hierro::Extent2D { 800, 450 });
    test::check(
      graph.plan_compile_count() == compiled_before_noop,
      "setting the same render extent does not invalidate work"
    );
    HIERRO_RETURN_IF_ERROR(renderer->render_frame());
    test::check(
      graph.last_frame_used_cached_plan(),
      "setting the same render extent preserves the cached frame plan"
    );

    const uint64_t compiled_before_change = graph.plan_compile_count();
    graph.set_render_extent(hierro::Extent2D { 640, 360 });
    HIERRO_RETURN_IF_ERROR(renderer->render_frame());
    test::check(
      !graph.last_frame_used_cached_plan()
        && graph.plan_compile_count() > compiled_before_change
        && pass_extent == hierro::Extent2D { 640, 360 }
        && graph.aliased_image_count() >= 2,
      "changing render extent reallocates alias-backed targets and recompiles the plan"
    );
    HIERRO_ASSIGN_OR_RETURN(auto resized_output, renderer->readback_image(out_a));
    test::check(
      resized_output.width == 640 && resized_output.height == 360,
      "runtime render extent change resizes exported targets"
    );

    graph.set_render_extent(std::nullopt);
    test::check(
      !graph.explicit_render_extent().has_value()
        && graph.render_extent() == hierro::Extent2D { 1600, 900 },
      "clearing the explicit render extent restores native display resolution"
    );
    HIERRO_RETURN_IF_ERROR(renderer->render_frame());
    test::check(
      pass_extent == hierro::Extent2D { 1600, 900 },
      "native resolution is restored on the next frame"
    );
  }

  {
    HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 1600, 900 }));
    auto& graph = renderer->graph();
    test::check(
      graph.render_scale() == 1.0f && graph.render_extent() == hierro::Extent2D { 1600, 900 },
      "render scale defaults to 100 percent"
    );
    graph.set_render_scale(0.5f);
    test::check(
      graph.render_scale() == 0.5f && !graph.explicit_render_extent().has_value()
        && graph.render_extent() == hierro::Extent2D { 800, 450 },
      "render scale computes the internal render extent"
    );
    graph.set_render_scale(0.75f);
    test::check(
      graph.render_extent() == hierro::Extent2D { 1200, 675 },
      "render scale supports fractional scales"
    );
    graph.set_render_scale(0.1f);
    test::check(
      graph.render_scale() == 0.25f && graph.render_extent() == hierro::Extent2D { 400, 225 },
      "render scale clamps values below 0.25"
    );
    graph.set_render_scale(3.0f);
    test::check(
      graph.render_scale() == 2.0f && graph.render_extent() == hierro::Extent2D { 3200, 1800 },
      "render scale clamps values above 2.0"
    );
    graph.set_render_scale(0.0f);
    graph.set_render_scale(-0.5f);
    graph.set_render_scale(std::numeric_limits<float>::quiet_NaN());
    graph.set_render_scale(std::numeric_limits<float>::infinity());
    test::check(
      graph.render_scale() == 2.0f && graph.render_extent() == hierro::Extent2D { 3200, 1800 },
      "invalid render scales are ignored"
    );
    graph.set_render_extent(hierro::Extent2D { 800, 450 });
    test::check(
      graph.render_scale() == 1.0f
        && graph.explicit_render_extent() == hierro::Extent2D { 800, 450 }
        && graph.render_extent() == hierro::Extent2D { 800, 450 },
      "explicit render extent resets render scale to 100 percent"
    );
    graph.set_render_scale(0.5f);
    test::check(
      graph.render_scale() == 0.5f && !graph.explicit_render_extent().has_value()
        && graph.render_extent() == hierro::Extent2D { 800, 450 },
      "render scale clears the explicit render extent"
    );
    graph.set_render_extent(std::nullopt);
    test::check(
      graph.render_scale() == 1.0f && graph.render_extent() == hierro::Extent2D { 1600, 900 },
      "resetting native render extent resets render scale"
    );

    graph.set_render_scale(0.5f);
    const auto color = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
    graph.add_pass("render_scale_target")
      .write_color(hierro::ColorAttachment {
        color,
        hierro::LoadOp::eClear,
        { 0.25f, 0.5f, 0.75f, 1.f },
      });
    HIERRO_RETURN_IF_ERROR(renderer->render_frame());
    HIERRO_ASSIGN_OR_RETURN(auto scaled_half, renderer->readback_image(color));
    test::check(
      scaled_half.width == 800 && scaled_half.height == 450,
      "render scale resizes dynamic targets on execute"
    );
    const uint64_t compiled_before = graph.plan_compile_count();
    graph.set_render_scale(0.75f);
    HIERRO_RETURN_IF_ERROR(renderer->render_frame());
    HIERRO_ASSIGN_OR_RETURN(auto scaled_three_quarters, renderer->readback_image(color));
    test::check(
      graph.plan_compile_count() > compiled_before && scaled_three_quarters.width == 1200
        && scaled_three_quarters.height == 675,
      "changing render scale invalidates and recompiles the frame plan"
    );
  }
  return hierro::Ok();
}

} // namespace

int suite_graph() {
  HIERRO_EXIT_IF_ERROR(run_auxiliary_pipeline());
  HIERRO_EXIT_IF_ERROR(run());
  HIERRO_EXIT_IF_ERROR(run_debug_images());
  HIERRO_EXIT_IF_ERROR(run_storage_target_scaled());
  HIERRO_EXIT_IF_ERROR(run_copy_pass());
  HIERRO_EXIT_IF_ERROR(run_named_blackboard());
  HIERRO_EXIT_IF_ERROR(run_scaled_targets());
  HIERRO_EXIT_IF_ERROR(run_msaa_target_and_resolve());
  HIERRO_EXIT_IF_ERROR(run_access_invalidation(false));
  HIERRO_EXIT_IF_ERROR(run_access_invalidation(true));
  HIERRO_EXIT_IF_ERROR(run_multiple_depth_targets());
  HIERRO_EXIT_IF_ERROR(run_attachment_load_ops());
  HIERRO_EXIT_IF_ERROR(run_fixed_depth_extent());
  HIERRO_EXIT_IF_ERROR(run_culling_keeps_load_producer());
  HIERRO_EXIT_IF_ERROR(run_dead_pass_culling());
  HIERRO_EXIT_IF_ERROR(run_dynamic_read());
  HIERRO_EXIT_IF_ERROR(run_resource_cycle_diagnostics());
  HIERRO_EXIT_IF_ERROR(run_phase_ordering());
  HIERRO_EXIT_IF_ERROR(run_phase_explicit_ordering());
  HIERRO_EXIT_IF_ERROR(run_render_extent());
  HIERRO_EXIT_IF_ERROR(run_barrier_plan_precision());
  HIERRO_EXIT_IF_ERROR(run_alias_plan_edge_cases());
  HIERRO_EXIT_IF_ERROR(run_transient_aliasing());
  HIERRO_EXIT_IF_ERROR(run_preserve_not_aliased());
  HIERRO_EXIT_IF_ERROR(run_frame_plan_cache());
  HIERRO_EXIT_IF_ERROR(run_pass_toggle_across_frames());
  return 0;
}
