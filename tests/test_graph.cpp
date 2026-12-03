#include "hierro/renderer/renderer.hpp"
#include "hierro/renderer/render_graph.hpp"
#include "hierro/status.hpp"
#include "check.hpp"
#include <string>
#include <vector>

namespace {

hierro::Status run() {
  ASSIGN_OR_RETURN(auto canvas, hierro::Canvas::create(hierro::CanvasSpec::headless(8, 8)));
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init(*canvas));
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

  ASSIGN_OR_RETURN(auto second, hierro::Renderer::init(*canvas));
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

hierro::Status run_multiple_depth_targets() {
  ASSIGN_OR_RETURN(auto canvas, hierro::Canvas::create(hierro::CanvasSpec::headless(8, 8)));
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init(*canvas));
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

hierro::Status run_access_invalidation(bool add_write) {
  ASSIGN_OR_RETURN(auto canvas, hierro::Canvas::create(hierro::CanvasSpec::headless(8, 8)));
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init(*canvas));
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

} // namespace

int main() {
  EXIT_IF_ERROR(run());
  EXIT_IF_ERROR(run_access_invalidation(false));
  EXIT_IF_ERROR(run_access_invalidation(true));
  EXIT_IF_ERROR(run_multiple_depth_targets());
  return test::report();
}
