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

} // namespace

int main() {
  EXIT_IF_ERROR(run());
  return test::report();
}
