#include "hierro/hierro.hpp"
#include "check.hpp"
#include <algorithm>
#include <string>
#include <vector>

namespace {

struct FillImagePush {
  uint32_t out_img = 0;
  uint32_t pad0 = 0;
  uint32_t width = 1;
  uint32_t height = 1;
};

hierro::Status run() {
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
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

  RETURN_IF_ERROR(renderer->render_frame());
  test::check(
    order == std::vector<std::string>({ "independent", "first", "overwrite", "consume" }),
    "topological order respects explicit edges and RAW/WAW hazards"
  );
  order.clear();
  RETURN_IF_ERROR(renderer->render_frame());
  test::check(
    order == std::vector<std::string>({ "independent", "first", "overwrite", "consume" }),
    "schedule is stable across frames"
  );

  auto& tail = graph.add_pass("tail").on_execute(record("tail"));
  order.clear();
  RETURN_IF_ERROR(renderer->render_frame());
  test::check(
    order == std::vector<std::string>({ "independent", "first", "overwrite", "consume", "tail" }),
    "adding a pass after the first frame rebuilds the schedule"
  );

  independent.after(tail);
  order.clear();
  RETURN_IF_ERROR(renderer->render_frame());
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

  ASSIGN_OR_RETURN(auto second, hierro::Renderer::init_headless({ 8, 8 }));
  auto& reordered = second->graph();
  auto source = reordered.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  auto output = reordered.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  auto& reader =
    reordered.add_pass("reader").read(source).write(output).on_execute(record("reader"));
  auto& writer = reordered.add_pass("writer").write(source).on_execute(record("writer"));
  reader.after(writer);
  RETURN_IF_ERROR(second->render_frame());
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
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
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
  RETURN_IF_ERROR(renderer->render_frame());
  const auto infos = graph.pass_infos();
  const auto found = std::find_if(infos.begin(), infos.end(), [id](const auto& info) {
    return info.id == id;
  });
  test::check(found != infos.end(), "PassInfo carries the stable PassId");
  return hierro::Ok();
}

hierro::Status run_storage_target_scaled() {
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
  auto& graph = renderer->graph();
  auto storage = graph.add_storage_target_scaled(hierro::Format::eR8G8B8A8Unorm, 16);
  auto& pass = graph.add_pass("storage_scaled");
  pass.write(storage);
  RETURN_IF_ERROR(pass.attach_compute_pipeline("shaders/fill_image.spv"));
  pass.on_execute([storage](hierro::RenderContext& ctx) -> hierro::Status {
    ASSIGN_OR_RETURN(auto output, ctx.storage(storage));
    const auto extent = ctx.extent();
    ctx.push_data(FillImagePush { output, 0, extent.width, extent.height });
    return ctx.dispatch_2d(extent.width, extent.height, 8, 8);
  });
  RETURN_IF_ERROR(renderer->render_frame());
  ASSIGN_OR_RETURN(auto pixels, renderer->readback<uint8_t>(storage));
  test::check(
    pixels.size() == size_t(1) * 1 * 4,
    "add_storage_target_scaled clamps a tiny target to at least 1x1"
  );

  ASSIGN_OR_RETURN(auto larger, hierro::Renderer::init_headless({ 64, 48 }));
  auto& larger_graph = larger->graph();
  auto larger_storage = larger_graph.add_storage_target_scaled(hierro::Format::eR8G8B8A8Unorm, 2);
  auto& larger_pass = larger_graph.add_pass("storage_scaled_large");
  larger_pass.write(larger_storage);
  RETURN_IF_ERROR(larger_pass.attach_compute_pipeline("shaders/fill_image.spv"));
  larger_pass.on_execute([larger_storage](hierro::RenderContext& ctx) -> hierro::Status {
    ASSIGN_OR_RETURN(auto output, ctx.storage(larger_storage));
    const auto extent = ctx.extent();
    ctx.push_data(FillImagePush { output, 0, extent.width, extent.height });
    return ctx.dispatch_2d(extent.width, extent.height, 8, 8);
  });
  RETURN_IF_ERROR(larger->render_frame());
  ASSIGN_OR_RETURN(auto larger_pixels, larger->readback<uint8_t>(larger_storage));
  test::check(
    larger_pixels.size() == size_t(32) * 24 * 4,
    "add_storage_target_scaled divides the target extent by the divisor"
  );
  return hierro::Ok();
}

hierro::Status run_copy_pass() {
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
  auto& graph = renderer->graph();
  const auto source = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  const auto destination = graph.add_storage_target(hierro::Format::eR8G8B8A8Unorm);
  graph.add_pass("copy_source")
    .write_color(
      hierro::ColorAttachment { source, hierro::LoadOp::eClear, { 1.f, 0.25f, 0.f, 1.f } }
    );
  graph.add_copy_pass("hardware_copy", source, destination);
  RETURN_IF_ERROR(renderer->render_frame());
  ASSIGN_OR_RETURN(auto source_pixels, renderer->readback<uint8_t>(source));
  ASSIGN_OR_RETURN(auto destination_pixels, renderer->readback<uint8_t>(destination));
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
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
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
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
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

  RETURN_IF_ERROR(renderer->render_frame());
  ASSIGN_OR_RETURN(auto clear_pixels, renderer->readback<uint8_t>(cleared));
  ASSIGN_OR_RETURN(auto load_pixels, renderer->readback<uint8_t>(loaded));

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
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
  auto& graph = renderer->graph();
  auto color = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm, { 64, 64 });
  auto depth = graph.add_depth_target(hierro::Format::eD32Sfloat, { 64, 64 });
  graph.add_pass("fixed_extent")
    .write_color(hierro::ColorAttachment { color, hierro::LoadOp::eClear, { 0.f, 0.f, 1.f, 1.f } })
    .write_depth(hierro::DepthAttachment { depth, hierro::LoadOp::eClear, 0.5f, 0 });

  RETURN_IF_ERROR(renderer->render_frame());
  ASSIGN_OR_RETURN(auto first, renderer->readback<uint8_t>(color));
  test::check(first.size() == 64 * 64 * 4, "fixed targets render at their requested extent");

  RETURN_IF_ERROR(renderer->resize_headless({ 32, 32 }));
  RETURN_IF_ERROR(renderer->render_frame());
  ASSIGN_OR_RETURN(auto second, renderer->readback<uint8_t>(color));
  test::check(
    second.size() == 64 * 64 * 4,
    "fixed-size depth target keeps its extent across headless resize"
  );
  return hierro::Ok();
}

hierro::Status run_culling_keeps_load_producer() {
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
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

  RETURN_IF_ERROR(renderer->render_frame());
  test::check(
    order == std::vector<std::string>({ "underlay", "overlay" }),
    "dead culling keeps the producer of an eLoad attachment"
  );
  return hierro::Ok();
}

hierro::Status run_dead_pass_culling() {
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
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

  RETURN_IF_ERROR(renderer->render_frame());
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
  RETURN_IF_ERROR(renderer->render_frame());
  test::check(
    order == std::vector<std::string>({ "dead" }),
    "disabled exported writer is skipped and no longer roots culling"
  );
  return hierro::Ok();
}

hierro::Status run_access_invalidation(bool add_write) {
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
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

  RETURN_IF_ERROR(renderer->render_frame());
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
  RETURN_IF_ERROR(renderer->render_frame());
  const auto expected = std::vector<std::string>({ "seed", "late", "early", "middle" });
  test::check(
    order == expected,
    add_write ? "write() after the first frame rebuilds the schedule"
              : "read() after the first frame rebuilds the schedule"
  );
  order.clear();
  RETURN_IF_ERROR(renderer->render_frame());
  test::check(order == expected, "rebuilt access schedule remains stable");
  return hierro::Ok();
}

hierro::Status run_named_blackboard() {
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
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
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 64, 64 }));
  auto& graph = renderer->graph();
  auto half = graph.add_color_target_scaled(hierro::Format::eR8G8B8A8Unorm, 2);
  auto eighth = graph.add_color_target_scaled(hierro::Format::eR8G8B8A8Unorm, 8);
  graph.add_pass("half_clear")
    .write_color(hierro::ColorAttachment { half, hierro::LoadOp::eClear, { 1.f, 0.f, 0.f, 1.f } });
  graph.add_pass("eighth_clear")
    .write_color(
      hierro::ColorAttachment { eighth, hierro::LoadOp::eClear, { 0.f, 1.f, 0.f, 1.f } }
    );

  RETURN_IF_ERROR(renderer->render_frame());
  ASSIGN_OR_RETURN(auto half_readback, renderer->readback_image(half));
  ASSIGN_OR_RETURN(auto eighth_readback, renderer->readback_image(eighth));
  test::check(
    half_readback.width == 32 && half_readback.height == 32,
    "scaled target divides the dynamic extent"
  );
  test::check(
    eighth_readback.width == 8 && eighth_readback.height == 8,
    "scaled target supports larger divisors"
  );

  RETURN_IF_ERROR(renderer->resize_headless({ 8, 8 }));
  RETURN_IF_ERROR(renderer->render_frame());
  ASSIGN_OR_RETURN(auto min_readback, renderer->readback_image(eighth));
  test::check(
    min_readback.width == 1 && min_readback.height == 1,
    "scaled targets clamp to at least one pixel"
  );
  return hierro::Ok();
}

hierro::Status run_msaa_target_and_resolve() {
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 32, 32 }));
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
  RETURN_IF_ERROR(renderer->render_frame());
  test::check(
    observed_samples == actual,
    "RenderContext::target_samples reports the primary attachment sample count"
  );
  return hierro::Ok();
}

hierro::Status run_auxiliary_pipeline() {
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
  auto& graph = renderer->graph();
  auto color = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  auto& pass = graph.add_pass("pipeline_variants").write(color);
  RETURN_IF_ERROR(pass.attach_pipeline("shaders/geometry.spv"));
  auto* original = pass.pipeline;
  ASSIGN_OR_RETURN(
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
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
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

  RETURN_IF_ERROR(renderer->render_frame());
  test::check(
    order == std::vector<std::string>({ "reader" }),
    "unused preview source is culled before a dynamic read is requested"
  );

  order.clear();
  reader.set_dynamic_read(source);
  RETURN_IF_ERROR(renderer->render_frame());
  test::check(
    order == std::vector<std::string>({ "writer", "reader" }),
    "dynamic read keeps its producer and invalidates the schedule"
  );

  order.clear();
  reader.set_dynamic_read(hierro::ImageId{});
  RETURN_IF_ERROR(renderer->render_frame());
  test::check(
    order == std::vector<std::string>({ "reader" }),
    "clearing a dynamic read removes the dependency again"
  );
  return hierro::Ok();
}

hierro::Status run_resource_cycle_diagnostics() {
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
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
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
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

  RETURN_IF_ERROR(renderer->render_frame());
  test::check(
    order == std::vector<std::string>({ "400", "900" }),
    "phase ordering schedules ascending phases despite reverse registration order"
  );
  return hierro::Ok();
}

hierro::Status run_phase_explicit_ordering() {
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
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

  RETURN_IF_ERROR(renderer->render_frame());
  test::check(
    order == std::vector<std::string>({ "900", "400" }),
    "explicit .after ordering wins over ascending phases"
  );
  return hierro::Ok();
}

hierro::Status run_transient_aliasing() {
  constexpr uint32_t W = 16;
  constexpr uint32_t H = 16;
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ W, H }));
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

  RETURN_IF_ERROR(renderer->render_frame());
  ASSIGN_OR_RETURN(auto pixels, renderer->readback<uint8_t>(output));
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
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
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

  RETURN_IF_ERROR(renderer->render_frame());
  test::check(
    graph.aliased_image_count() == 0,
    "preserve and cross-frame feedback targets are never aliased"
  );
  return hierro::Ok();
}

hierro::Status run_frame_plan_cache() {
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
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

  RETURN_IF_ERROR(renderer->render_frame());
  test::check(
    graph.plan_compile_count() == 1 && !graph.last_frame_used_cached_plan(),
    "first frame compiles the startup FramePlan"
  );
  RETURN_IF_ERROR(renderer->render_frame());
  test::check(
    graph.plan_compile_count() == 2 && !graph.last_frame_used_cached_plan(),
    "layout-settled warm-up frame recompiles the FramePlan"
  );
  const uint64_t steady_compiles = graph.plan_compile_count();
  bool steady_hits = true;
  for (int frame = 0; frame < 3; ++frame) {
    RETURN_IF_ERROR(renderer->render_frame());
    steady_hits = steady_hits && graph.last_frame_used_cached_plan()
      && graph.plan_compile_count() == steady_compiles;
  }
  test::check(steady_hits, "steady-state frames replay the cached FramePlan");

  const uint64_t before_dynamic = graph.plan_compile_count();
  reader.set_dynamic_read(preview);
  RETURN_IF_ERROR(renderer->render_frame());
  test::check(
    !graph.last_frame_used_cached_plan() && graph.plan_compile_count() == before_dynamic + 1,
    "set_dynamic_read invalidates the FramePlan cache"
  );

  const uint64_t before_resize = graph.plan_compile_count();
  RETURN_IF_ERROR(renderer->resize_headless({ 16, 16 }));
  RETURN_IF_ERROR(renderer->render_frame());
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
  RETURN_IF_ERROR(renderer->render_frame());
  test::check(
    !graph.last_frame_used_cached_plan() && graph.plan_compile_count() == before_add + 1,
    "adding a target and pass invalidates the FramePlan cache"
  );
  return hierro::Ok();
}

hierro::Status run_pass_toggle_across_frames() {
  constexpr uint32_t W = 16;
  constexpr uint32_t H = 16;
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ W, H }));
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
    ASSIGN_OR_RETURN(auto pixels, renderer->readback<uint8_t>(output));
    bool red = pixels.size() == size_t(W) * H * 4;
    for (size_t i = 0; red && i < pixels.size(); i += 4) {
      red = pixels[i] == 255 && pixels[i + 1] == 0 && pixels[i + 2] == 0
        && pixels[i + 3] == 255;
    }
    test::check(red, "toggled pass renders the expected output without corruption");
    return hierro::Ok();
  };

  RETURN_IF_ERROR(renderer->render_frame());
  RETURN_IF_ERROR(check_red());
  output_pass.set_enabled(false);
  RETURN_IF_ERROR(renderer->render_frame());
  output_pass.set_enabled(true);
  RETURN_IF_ERROR(renderer->render_frame());
  RETURN_IF_ERROR(check_red());
  return hierro::Ok();
}

} // namespace

int suite_graph() {
  EXIT_IF_ERROR(run_auxiliary_pipeline());
  EXIT_IF_ERROR(run());
  EXIT_IF_ERROR(run_debug_images());
  EXIT_IF_ERROR(run_storage_target_scaled());
  EXIT_IF_ERROR(run_copy_pass());
  EXIT_IF_ERROR(run_named_blackboard());
  EXIT_IF_ERROR(run_scaled_targets());
  EXIT_IF_ERROR(run_msaa_target_and_resolve());
  EXIT_IF_ERROR(run_access_invalidation(false));
  EXIT_IF_ERROR(run_access_invalidation(true));
  EXIT_IF_ERROR(run_multiple_depth_targets());
  EXIT_IF_ERROR(run_attachment_load_ops());
  EXIT_IF_ERROR(run_fixed_depth_extent());
  EXIT_IF_ERROR(run_culling_keeps_load_producer());
  EXIT_IF_ERROR(run_dead_pass_culling());
  EXIT_IF_ERROR(run_dynamic_read());
  EXIT_IF_ERROR(run_resource_cycle_diagnostics());
  EXIT_IF_ERROR(run_phase_ordering());
  EXIT_IF_ERROR(run_phase_explicit_ordering());
  EXIT_IF_ERROR(run_transient_aliasing());
  EXIT_IF_ERROR(run_preserve_not_aliased());
  EXIT_IF_ERROR(run_frame_plan_cache());
  EXIT_IF_ERROR(run_pass_toggle_across_frames());
  return 0;
}
