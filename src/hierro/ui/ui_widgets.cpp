#include "hierro/ui/ui_widgets.hpp"
#include "hierro/ui/ui_widgets_internal.hpp"
#include <memory>
#include <utility>

namespace hierro {

UiScope::UiScope(UiPanelContext* context, bool active) : context_(context), active_(active) {}

bool UiScope::begin_section(std::string_view title, bool default_open) {
  if (!this->context_) {
    return false;
  }
  this->context_->push_id(title);
  return this->context_->collapsing_header(this->context_->id("section"), title, default_open);
}

void UiScope::end_section(bool open) {
  if (this->context_) {
    if (open) {
      this->context_->close_guide();
    }
    this->context_->pop_id();
  }
  (void)open;
}

void UiScope::text(std::string_view str) {
  if (this->context_) {
    this->context_->text(str);
  }
}

void UiScope::text_muted(std::string_view str) {
  if (this->context_) {
    this->context_->text_muted(str);
  }
}

void UiScope::separator() {
  if (this->context_) {
    this->context_->separator();
  }
}

bool UiScope::checkbox(std::string_view label, bool& value) {
  return this->context_ ? this->context_->checkbox(this->context_->id(label), label, value) : false;
}

bool UiScope::button(std::string_view label) {
  return this->context_ ? this->context_->button(this->context_->id(label), label) : false;
}

bool UiScope::slider(
  std::string_view label,
  float& value,
  float min_v,
  float max_v,
  std::string_view fmt
) {
  return this->context_
    ? this->context_->slider_float(this->context_->id(label), label, value, min_v, max_v, fmt)
    : false;
}

bool UiScope::slider(std::string_view label, int& value, int min_v, int max_v) {
  return this->context_
    ? this->context_->slider_int(this->context_->id(label), label, value, min_v, max_v)
    : false;
}

bool UiScope::text_input(std::string_view label, std::string& value, std::string_view placeholder) {
  return this->context_
    ? this->context_->text_input(this->context_->id(label), label, value, placeholder)
    : false;
}

bool UiScope::drag(std::string_view label, float& value, float speed, float min_v, float max_v) {
  return this->context_
    ? this->context_->drag_float(this->context_->id(label), label, value, speed, min_v, max_v)
    : false;
}

bool UiScope::combo(std::string_view label, int& current, std::span<const std::string_view> items) {
  return this->context_ ? this->context_->combo(this->context_->id(label), label, current, items)
                        : false;
}

void UiScope::progress_bar(float fraction, std::string_view label) {
  if (this->context_) {
    this->context_->progress_bar(fraction, label);
  }
}

void UiScope::graph_image(ImageId id, uint32_t width, uint32_t height) {
  if (this->context_) {
    this->context_->graph_image(id, width, height);
  }
}

bool UiScope::collapsing_header(std::string_view label, bool default_open) {
  return this->context_
    ? this->context_->collapsing_header(this->context_->id(label), label, default_open)
    : false;
}

void UiScope::push_id(std::string_view id) {
  if (this->context_) {
    this->context_->push_id(id);
  }
}

void UiScope::pop_id() {
  if (this->context_) {
    this->context_->pop_id();
  }
}

struct UiPanel::Impl {
  UiPanelContext context;

  Impl(World& world, UiWidgetState& state) : context(world, state) {}
};

UiPanel::UiPanel(World& world, UiWidgetState& state) :
  impl_(std::make_unique<Impl>(world, state)) {}

UiPanel::~UiPanel() = default;

UiScope UiPanel::begin_window(
  std::string_view title,
  glm::vec2 default_pos,
  glm::vec2 default_size,
  bool* visible
) {
  const bool active = !(visible && !*visible);
  this->impl_->context.begin_panel(title, default_pos, default_size, visible);
  return UiScope { &this->impl_->context, active };
}

void UiPanel::end_window() {
  this->impl_->context.end_panel();
}

} // namespace hierro
