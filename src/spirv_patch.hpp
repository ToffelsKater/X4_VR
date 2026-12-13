#pragma once
#include <cstdint>
#include <string>
#include <vector>

// Rewrites one of X4's SPIR-V modules so that a Vulkan multiview render pass draws view 0 for the
// left eye and view 1 for the right eye. Design and measured facts: docs/MULTIVIEW_PLAN.md.
namespace x4vr {
struct SpirvPatchOptions {
    float eye_x[2]{};                  // eye position along camera x, in metres, per view
    float nearest = 0;                   // nearer than this (metres) keeps this distance's eye offset; 0 = off
    uint32_t bindless_half = 26653;    // view 1 reads texture table entry index + bindless_half
};
struct SpirvPatch {
    std::vector<uint32_t> words;       // the patched module, or the input unchanged
    std::string refused;               // why the module could not be patched; empty = usable
    bool world = false;                // the vertex stage projects with one of X4's matrices
    uint32_t positions = 0, lights = 0, directions = 0, bindless = 0; // patched places (directions: left alone)
};
SpirvPatch patch_spirv(const std::vector<uint32_t>& words, const SpirvPatchOptions& options);
}
