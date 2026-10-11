// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// Real-time copy of the frozen engine's Bézier collision search (decision D37, B1.1).
//
// The frozen bounce-core search (src/core/bounce/engine/vca.cpp,
// step_ball_next_collision_bezier) builds std::vectors on every call (58 heap
// allocations per search, measured), so it cannot run on the audio thread.
// This is the same algorithm with fixed-size arrays in place of the vectors: the
// same floating-point operations in the same order, so the result is bit-identical.
// bounce-plugin-tests checks that against the frozen engine (tests/plugin/).
//
// Rules for this file:
// - no heap allocation, no locks, no exceptions, no I/O;
// - any change here must keep the differential test passing; never "improve" the
//   numerics on one side only (the engine is frozen, D31/D37).

#include "bounce/curve/bezier.hpp"
#include "bounce/engine/ballistic.hpp"
#include "bounce/engine/vca.hpp"

namespace bounce::plugin::rt {

// Same contract as bounce::core::engine::step_ball_next_collision_bezier.
// One difference that does not change the result: the engine always runs the
// per-segment s-parameter search and then discards it when the time search found a
// contact; this copy runs it only when the time search found nothing.
bounce::core::engine::BallCollisionStep step_ball_next_collision_bezier(
    const bounce::core::curve::CompiledPiecewiseBezier& curve,
    const bounce::core::engine::BallisticInit& init, double x_min, double x_max,
    int depart_segment = -1, double depart_s = 0.0) noexcept;

} // namespace bounce::plugin::rt
