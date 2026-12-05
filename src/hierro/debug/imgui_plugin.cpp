#include "hierro/debug/imgui_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/input.hpp"
#include "hierro/core/time.hpp"
#include "hierro/core/debug_panel.hpp"
#include "hierro/debug/imgui_texture.hpp"
#include "hierro/core/surface_provider.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/render/texture.hpp"
#include "hierro/ui/ui_draw_list.hpp"
#include "hierro/ui/ui_render_plugin.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>
#include <imgui.h>
#include <utility>
#include <vector>

namespace hierro {
namespace {
  class ImGuiDebugUi final: public DebugUi {
  public:
    void text(std::string_view str) override {
      ImGui::TextUnformatted(std::string(str).c_str());
    }

    void text_muted(std::string_view str) override {
      ImGui::TextDisabled("%s", std::string(str).c_str());
    }

    void separator() override {
      ImGui::Separator();
    }

    bool checkbox(std::string_view label, bool& value) override {
      return ImGui::Checkbox(std::string(label).c_str(), &value);
    }

    bool slider_float(
      std::string_view label,
      float& value,
      float min_v,
      float max_v,
      std::string_view fmt
    ) override {
      return ImGui::SliderFloat(
        std::string(label).c_str(),
        &value,
        min_v,
        max_v,
        std::string(fmt).c_str()
      );
    }

    bool slider_int(std::string_view label, int& value, int min_v, int max_v) override {
      return ImGui::SliderInt(std::string(label).c_str(), &value, min_v, max_v);
    }

    bool drag_float(
      std::string_view label,
      float& value,
      float speed,
      float min_v,
      float max_v
    ) override {
      return ImGui::DragFloat(std::string(label).c_str(), &value, speed, min_v, max_v);
    }

    bool
    combo(std::string_view label, int& current, std::span<const std::string_view> items) override {
      std::vector<std::string> storage;
      std::vector<const char*> pointers;
      storage.reserve(items.size());
      pointers.reserve(items.size());
      for (const auto item : items) {
        storage.emplace_back(item);
        pointers.push_back(storage.back().c_str());
      }
      return ImGui::Combo(
        std::string(label).c_str(),
        &current,
        pointers.data(),
        int(pointers.size())
      );
    }

    bool button(std::string_view label) override {
      return ImGui::Button(std::string(label).c_str());
    }

    bool collapsing_header(std::string_view label, bool default_open) override {
      return ImGui::CollapsingHeader(
        std::string(label).c_str(),
        default_open ? ImGuiTreeNodeFlags_DefaultOpen : 0
      );
    }

    void push_id(std::string_view id) override {
      ImGui::PushID(id.data(), id.data() + id.size());
    }

    void pop_id() override {
      ImGui::PopID();
    }
  };
} // namespace

namespace {
  ImGuiKey to_imgui_key(Key key) {
    switch (key) {
      case Key::A:
        return ImGuiKey_A;
      case Key::B:
        return ImGuiKey_B;
      case Key::C:
        return ImGuiKey_C;
      case Key::D:
        return ImGuiKey_D;
      case Key::E:
        return ImGuiKey_E;
      case Key::F:
        return ImGuiKey_F;
      case Key::G:
        return ImGuiKey_G;
      case Key::H:
        return ImGuiKey_H;
      case Key::I:
        return ImGuiKey_I;
      case Key::J:
        return ImGuiKey_J;
      case Key::K:
        return ImGuiKey_K;
      case Key::L:
        return ImGuiKey_L;
      case Key::M:
        return ImGuiKey_M;
      case Key::N:
        return ImGuiKey_N;
      case Key::O:
        return ImGuiKey_O;
      case Key::P:
        return ImGuiKey_P;
      case Key::Q:
        return ImGuiKey_Q;
      case Key::R:
        return ImGuiKey_R;
      case Key::S:
        return ImGuiKey_S;
      case Key::T:
        return ImGuiKey_T;
      case Key::U:
        return ImGuiKey_U;
      case Key::V:
        return ImGuiKey_V;
      case Key::W:
        return ImGuiKey_W;
      case Key::X:
        return ImGuiKey_X;
      case Key::Y:
        return ImGuiKey_Y;
      case Key::Z:
        return ImGuiKey_Z;
      case Key::Num0:
        return ImGuiKey_0;
      case Key::Num1:
        return ImGuiKey_1;
      case Key::Num2:
        return ImGuiKey_2;
      case Key::Num3:
        return ImGuiKey_3;
      case Key::Num4:
        return ImGuiKey_4;
      case Key::Num5:
        return ImGuiKey_5;
      case Key::Num6:
        return ImGuiKey_6;
      case Key::Num7:
        return ImGuiKey_7;
      case Key::Num8:
        return ImGuiKey_8;
      case Key::Num9:
        return ImGuiKey_9;
      case Key::Space:
        return ImGuiKey_Space;
      case Key::Escape:
        return ImGuiKey_Escape;
      case Key::Enter:
        return ImGuiKey_Enter;
      case Key::Tab:
        return ImGuiKey_Tab;
      case Key::LeftShift:
        return ImGuiKey_LeftShift;
      case Key::RightShift:
        return ImGuiKey_RightShift;
      case Key::LeftControl:
        return ImGuiKey_LeftCtrl;
      case Key::RightControl:
        return ImGuiKey_RightCtrl;
      case Key::LeftAlt:
        return ImGuiKey_LeftAlt;
      case Key::RightAlt:
        return ImGuiKey_RightAlt;
      case Key::Up:
        return ImGuiKey_UpArrow;
      case Key::Down:
        return ImGuiKey_DownArrow;
      case Key::Left:
        return ImGuiKey_LeftArrow;
      case Key::Right:
        return ImGuiKey_RightArrow;
      case Key::F1:
        return ImGuiKey_F1;
      case Key::F2:
        return ImGuiKey_F2;
      case Key::F3:
        return ImGuiKey_F3;
      case Key::F4:
        return ImGuiKey_F4;
      case Key::F5:
        return ImGuiKey_F5;
      case Key::F6:
        return ImGuiKey_F6;
      case Key::F7:
        return ImGuiKey_F7;
      case Key::F8:
        return ImGuiKey_F8;
      case Key::F9:
        return ImGuiKey_F9;
      case Key::F10:
        return ImGuiKey_F10;
      case Key::F11:
        return ImGuiKey_F11;
      case Key::F12:
        return ImGuiKey_F12;
      case Key::Unknown:
      default:
        return ImGuiKey_None;
    }
  }

  struct ImGuiFont {
    SampledImage sampled {};
  };
} // namespace

struct ImGuiPlugin::Impl {
  ImGuiContext* context = nullptr;
  ImGuiFont font {};
  Extent2D extent {};
  glm::vec2 content_scale { 1.f, 1.f };
};

ImGuiPlugin::ImGuiPlugin() : impl_(std::make_unique<Impl>()) {}

ImGuiPlugin::~ImGuiPlugin() {
  if (this->impl_ && this->impl_->context) {
    ImGui::DestroyContext(this->impl_->context);
    this->impl_->context = nullptr;
  }
}

std::string_view ImGuiPlugin::name() const {
  return "imgui";
}

std::vector<PluginId> ImGuiPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>(), plugin_id<UiRenderPlugin>() };
}

std::vector<PluginId> ImGuiPlugin::after_plugins() const {
  return {
    plugin_id<InputPlugin>(),
    plugin_id<TimePlugin>(),
    plugin_id<UiRenderPlugin>(),
  };
}

hierro::Status ImGuiPlugin::build(App& app) {
  app.world().ensure_resource<DebugPanelRegistry>();
  app.world().ensure_resource<DebugOverlayState>();
  app.add_system(Stage::Startup, [this](World& world) -> hierro::Status {
    auto* render = world.try_resource<RenderDevice>();
    if (!render || this->impl_->context) {
      return hierro::Ok();
    }
    IMGUI_CHECKVERSION();
    this->impl_->context = ImGui::CreateContext();
    if (!this->impl_->context) {
      return hierro::Internal("ImGui::CreateContext failed");
    }
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.BackendPlatformName = "hierro";
    io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    auto* surface = world.try_resource<std::shared_ptr<SurfaceProvider>>();
    const float surface_scale = surface && *surface ? (*surface)->content_scale() : 1.f;
    const glm::vec2 content_scale(surface_scale);
    this->impl_->content_scale = content_scale;
    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();
    style.ScaleAllSizes(std::max(content_scale.y, 1.f));

    ImFontConfig font_config;
    font_config.SizePixels = 13.f * std::max(content_scale.y, 1.f);
    io.Fonts->AddFontDefault(&font_config);
    unsigned char* pixels = nullptr;
    int width = 0;
    int height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    if (!pixels || width <= 0 || height <= 0) {
      return hierro::Internal("ImGui font atlas generation failed");
    }
    hierro::TextureDesc texture_desc {
      static_cast<uint32_t>(width),
      static_cast<uint32_t>(height),
      hierro::Format::eR8G8B8A8Unorm,
      pixels,
    };
    ASSIGN_OR_RETURN(auto texture, hierro::Texture::create(render->get_renderer(), texture_desc));
    ASSIGN_OR_RETURN(
      auto font_handle,
      render->resources().add_texture("imgui_font", std::move(texture))
    );
    auto* font_texture = render->resources().get(font_handle);
    if (!font_texture) {
      return hierro::Internal("ImGui font texture handle did not resolve");
    }
    ASSIGN_OR_RETURN(auto font_handles, font_texture->handles());
    this->impl_->font.sampled = SampledImage { font_handles.texture, font_handles.sampler };
    io.Fonts->SetTexID(pack_sampled_image(this->impl_->font.sampled));
    return hierro::Ok();
  });

  app.add_system(Stage::Update, [this](World& world) -> hierro::Status {
    if (!this->impl_->context) {
      return hierro::Ok();
    }
    ImGuiIO& io = ImGui::GetIO();
    auto* surface = world.try_resource<std::shared_ptr<SurfaceProvider>>();
    auto* render = world.try_resource<RenderDevice>();
    auto* input = world.try_resource<Input>();
    const float surface_scale = surface && *surface ? (*surface)->content_scale() : 1.f;
    const glm::vec2 content_scale(surface_scale);
    this->impl_->content_scale = content_scale;

    Extent2D extent { 800, 600 };
    if (surface && *surface) {
      extent = (*surface)->extent();
    } else if (render) {
      extent = render->get_renderer().get_extent();
    }
    if (extent.width == 0 || extent.height == 0) {
      extent = { 800, 600 };
    }
    this->impl_->extent = extent;
    io.DisplaySize = ImVec2(float(extent.width), float(extent.height));
    io.DisplayFramebufferScale = ImVec2(1.f, 1.f);
    if (auto* time = world.try_resource<Time>(); time) {
      io.DeltaTime = std::max(time->delta_seconds, 0.0001f);
    } else {
      io.DeltaTime = 1.f / 60.f;
    }

    if (input) {
      const glm::vec2 mouse = input->mouse_position() * content_scale;
      io.AddMousePosEvent(mouse.x, mouse.y);
      io.AddMouseButtonEvent(0, input->pressed(MouseButton::Left));
      io.AddMouseButtonEvent(1, input->pressed(MouseButton::Right));
      io.AddMouseButtonEvent(2, input->pressed(MouseButton::Middle));
      const glm::vec2 scroll = input->scroll_delta();
      io.AddMouseWheelEvent(scroll.x, scroll.y);
      for (int key_value = static_cast<int>(Key::A); key_value <= static_cast<int>(Key::F12);
           ++key_value) {
        const auto key = static_cast<Key>(key_value);
        const ImGuiKey imgui_key = to_imgui_key(key);
        if (imgui_key != ImGuiKey_None) {
          io.AddKeyEvent(imgui_key, input->pressed(key));
        }
      }
      io.AddKeyEvent(
        ImGuiMod_Ctrl,
        input->pressed(Key::LeftControl) || input->pressed(Key::RightControl)
      );
      io.AddKeyEvent(
        ImGuiMod_Shift,
        input->pressed(Key::LeftShift) || input->pressed(Key::RightShift)
      );
      io.AddKeyEvent(ImGuiMod_Alt, input->pressed(Key::LeftAlt) || input->pressed(Key::RightAlt));
    }

    ImGui::NewFrame();
    if (auto* capture = world.try_resource<UiInputCapture>(); capture) {
      capture->want_mouse = io.WantCaptureMouse;
      capture->want_keyboard = io.WantCaptureKeyboard;
    }
    auto* overlay_state = world.try_resource<DebugOverlayState>();
    const bool overlay_visible = !overlay_state || overlay_state->visible;
    if (overlay_visible) {
      ImGui::SetNextWindowPos(ImVec2(16.f, 16.f), ImGuiCond_FirstUseEver);
      ImGui::SetNextWindowSize(ImVec2(380.f, 540.f), ImGuiCond_FirstUseEver);
      bool open = overlay_state ? overlay_state->visible : true;
      if (ImGui::Begin("Hierro Debug", &open)) {
        if (auto* registry = world.try_resource<DebugPanelRegistry>(); registry) {
          ImGuiDebugUi ui;
          for (const auto& panel : registry->panels()) {
            if (!panel.draw) {
              continue;
            }
            ImGui::PushID(panel.title.c_str());
            const auto flags = panel.default_open ? ImGuiTreeNodeFlags_DefaultOpen : 0;
            if (ImGui::CollapsingHeader(panel.title.c_str(), flags)) {
              panel.draw(world, ui);
            }
            ImGui::PopID();
          }
        }
      }
      ImGui::End();
      if (overlay_state) {
        overlay_state->visible = open;
      }
    }
    ImGui::Render();

    const ImDrawData* draw_data = ImGui::GetDrawData();
    if (!draw_data) {
      return hierro::Ok();
    }
    auto& queue = world.resource<UiDrawQueue>();
    for (int list_index = 0; list_index < draw_data->CmdListsCount; ++list_index) {
      const ImDrawList* source = draw_data->CmdLists[list_index];
      UiDrawList list;
      list.vertices.reserve(static_cast<size_t>(source->VtxBuffer.Size));
      for (const ImDrawVert& vertex : source->VtxBuffer) {
        list.vertices.push_back(
          UiVertex {
            glm::vec2(vertex.pos.x, vertex.pos.y),
            glm::vec2(vertex.uv.x, vertex.uv.y),
            vertex.col,
          }
        );
      }
      list.indices.reserve(static_cast<size_t>(source->IdxBuffer.Size));
      for (const ImDrawIdx index : source->IdxBuffer) {
        list.indices.push_back(static_cast<uint32_t>(index));
      }
      list.commands.reserve(static_cast<size_t>(source->CmdBuffer.Size));
      for (const ImDrawCmd& command : source->CmdBuffer) {
        if (command.UserCallback != nullptr || command.ElemCount == 0) {
          continue;
        }
        const float clip_x = command.ClipRect.x - draw_data->DisplayPos.x;
        const float clip_y = command.ClipRect.y - draw_data->DisplayPos.y;
        const float clip_w = command.ClipRect.z - command.ClipRect.x;
        const float clip_h = command.ClipRect.w - command.ClipRect.y;
        UiDrawCmd target;
        target.index_offset = command.IdxOffset;
        target.index_count = command.ElemCount;
        target.vertex_offset = static_cast<int32_t>(command.VtxOffset);
        target.scissor = UiRect {
          static_cast<int32_t>(std::floor(clip_x)),
          static_cast<int32_t>(std::floor(clip_y)),
          static_cast<uint32_t>(std::max(clip_w, 0.f)),
          static_cast<uint32_t>(std::max(clip_h, 0.f)),
        };
        const auto texture_id = command.GetTexID();
        target.texture =
          texture_id == 0 ? this->impl_->font.sampled : unpack_sampled_image(texture_id);
        list.commands.push_back(target);
      }
      queue.submit(ui_layer::kDebug, std::move(list));
    }
    return hierro::Ok();
  });
  return hierro::Ok();
}

} // namespace hierro
