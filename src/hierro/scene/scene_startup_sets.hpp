#pragma once

namespace hierro::scene_startup_sets {
struct ScreenSpace {}; // contact shadows, ssr, ssgi

struct Transparent {}; // transparent pbr, gizmos 3d

struct TransparentDraw {}; // transparent pbr draw stage before gizmos 3d

struct AntiAliasing {}; // taa

struct Effects {}; // effects 3d
} // namespace hierro::scene_startup_sets
