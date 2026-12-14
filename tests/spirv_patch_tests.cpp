// Checks the multiview SPIR-V patcher (src/spirv_patch.cpp) in two ways:
// 1. On the GPU: draws our own shaders, which use X4's block names, into a two-layer image and
//    compares each layer with a plain draw from that eye. Skipped without a multiview GPU.
// 2. On X4's shaders: patches every captured module (observe.ps1 -Shaders) and runs spirv-val on
//    the result. Skipped without captures or spirv-val. Arguments: [capture directory] [spirv-val].
#include "../src/spirv_patch.hpp"
#include "multiview_gpu.hpp"
#include "multiview_fixture.hpp"
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>

namespace {
int failures = 0;
void expect(bool ok, const std::string& what) {
    if (!ok) { ++failures; std::printf("FAILED: %s\n", what.c_str()); }
}
Matrix translation(float x, float y, float z) { return {{1,0,0,0, 0,1,0,0, 0,0,1,0, x,y,z,1}}; }

// How many pixels are covered in exactly one of two layers.
size_t coverage_difference(const Gpu::Image& a, int layer_a, const Gpu::Image& b, int layer_b) {
    size_t different = 0;
    for (size_t i = 0; i < width*height; ++i)
        different += std::isnan(a[layer_a*width*height+i][3]) != std::isnan(b[layer_b*width*height+i][3]);
    return different;
}
void gpu_tests() {
    Gpu gpu;
    const float eye[2]{-0.032f, 0.032f};
    x4vr::SpirvPatchOptions options;
    options.eye_x[0] = eye[0]; options.eye_x[1] = eye[1]; options.bindless_half = table_size/2; options.nearest = 0.5f;
    auto centred = options; centred.eye_x[0] = centred.eye_x[1] = 0;
    const auto patch = [](const Words& words, const x4vr::SpirvPatchOptions& o) {
        auto r = x4vr::patch_spirv(words, o);
        expect(r.refused.empty(), "fixture refused: "+r.refused);
        return r;
    };
    const auto lit = patch(fragment, options);
    expect(lit.lights == 1 && lit.directions == 1 && lit.bindless == 1, "fragment fixture: wrong patch counts");
    // A turned, unevenly scaled quad about 2 m ahead.
    const float c = std::cos(0.5f), s = std::sin(0.5f);
    const Matrix quad{{0.9f*c,0,-0.9f*s,0, 0,0.4f,0,0, s,0,c,0, 0.1f,0.05f,2,1}};
    const auto combined = projection*quad;
    for (const bool camera : {true, false}) {
        const auto& vertex = camera ? vertex_with_camera : vertex_without_camera;
        const std::string name = camera ? "with camera block" : "without camera block";
        const auto moved = patch(vertex, options);
        expect(moved.world && moved.positions >= 1, name+": vertices not shifted");
        const auto stereo = gpu.draw(moved.words, lit.words, combined, quad);
        size_t covered = 0;
        float position_error = 0, direction_error = 0;
        bool table_ok = true;
        for (int layer = 0; layer < 2; ++layer) for (size_t i = 0; i < width*height; ++i) {
            const auto& pixel = stereo[layer*width*height+i];
            if (std::isnan(pixel[3])) continue;
            ++covered;
            position_error = std::fmax(position_error, std::fmax(std::fabs(pixel[0]), std::fabs(pixel[2])));
            const float ndc = (float(i%width)+0.5f)/float(width)*2-1;
            direction_error = std::fmax(direction_error, std::fabs(pixel[1]-ndc/sx));
            table_ok = table_ok && pixel[3] == float(2+layer*int(table_size/2));
        }
        expect(covered > 10000, name+": the quad is missing");
        expect(position_error < 2e-3f, name+": position from depth is off by "+std::to_string(position_error)+" m");
        expect(direction_error < 1e-4f, name+": starfield direction changed by "+std::to_string(direction_error));
        expect(table_ok, name+": wrong texture table entry");
        const auto apart = coverage_difference(stereo, 0, stereo, 1);
        expect(apart > 500, name+": both eyes see the same picture");
        size_t wrong[2]{};
        for (int e = 0; e < 2; ++e) { // reference: the camera really moved to the eye, as alternate-eye rendering does
            const auto reference = gpu.draw(vertex, fragment, projection*translation(-eye[e], 0, 0)*quad, quad);
            wrong[e] = coverage_difference(stereo, e, reference, 0);
            expect(wrong[e] <= 8, name+": eye "+std::to_string(e)+" differs from a moved camera in "+std::to_string(wrong[e])+" pixels");
        }
        std::printf("%s: eyes differ in %zu px, from a moved camera in %zu and %zu px, position error %.2g m\n",
                    name.c_str(), apart, wrong[0], wrong[1], position_error);
        const auto same = gpu.draw(patch(vertex, centred).words, patch(fragment, centred).words, combined, quad);
        expect(coverage_difference(same, 0, same, 1) == 0, name+": eyes differ with both at the centre");
        const Matrix flat{{0.5f,0,0,0, 0,0.5f,0,0, 0,0,1,0, 0.1f,0,0.5f,1}};
        const auto ui = gpu.draw(moved.words, lit.words, flat, flat);
        expect(coverage_difference(ui, 0, ui, 1) == 0, name+": an orthographic draw moved");
    }
    { // On foot X4's view matrix is not identity. A shader without the camera block still moves by P[0][0]:
      // the patch adds the block (the old guess from M_world moved the outline about half as far).
        // The camera turned 0.9 rad: the same quad in view, its world matrix turned the other way.
        const float ct = std::cos(0.9f), st = std::sin(0.9f);
        const Matrix turned_back{{ct,0,st,0, 0,1,0,0, -st,0,ct,0, 0,0,0,1}};
        const auto moved = patch(vertex_without_camera, options);
        expect(moved.cameras == 1, "no camera block added to a shader without one");
        const auto stereo = gpu.draw(moved.words, lit.words, combined, turned_back*quad);
        for (int e = 0; e < 2; ++e) {
            const auto reference = gpu.draw(vertex_without_camera, fragment, projection*translation(-eye[e], 0, 0)*quad, quad);
            const auto wrong = coverage_difference(stereo, e, reference, 0);
            expect(wrong <= 8, "turned view: eye "+std::to_string(e)+" differs from a moved camera in "+std::to_string(wrong)+" pixels");
        }
    }
    expect(patch(vertex_with_camera, options).cameras == 0, "a camera block was added to a shader that has one");
    const auto moved = patch(vertex_with_camera, options).words;
    const auto plain = gpu.draw(moved, lit.words, combined, quad), scaled = gpu.draw(moved, lit.words, combined, quad, 0.5f);
    expect(!coverage_difference(plain, 0, scaled, 0) && !coverage_difference(plain, 1, scaled, 1), "a shader that scales its depth gets another eye distance");
}

std::string in_quotes(const std::filesystem::path& p) { return '"'+p.string()+'"'; }
bool valid(const std::string& validator, const Words& words, const std::filesystem::path& scratch) {
    {
        std::ofstream out(scratch/"module.spv", std::ios::binary);
        out.write(reinterpret_cast<const char*>(words.data()), std::streamsize(words.size()*4));
    }
    auto command = in_quotes(validator)+" --target-env vulkan1.2 "+in_quotes(scratch/"module.spv");
    STARTUPINFOA startup{}; startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessA(nullptr, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process)) throw std::runtime_error("cannot run "+validator);
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hProcess); CloseHandle(process.hThread);
    return code == 0;
}
void corpus_tests(const std::filesystem::path& captures, const std::string& validator) {
    if (!std::filesystem::exists(captures)) { std::printf("X4 shaders skipped: no captures in %s\n", captures.string().c_str()); return; }
    const bool validate = std::filesystem::exists(validator);
    if (!validate) std::printf("spirv-val not found: patched X4 shaders are not validated\n");
    const auto scratch = std::filesystem::temp_directory_path()/("x4vr-spirv-"+std::to_string(GetCurrentProcessId()));
    std::filesystem::create_directories(scratch);
    x4vr::SpirvPatchOptions options; options.eye_x[0] = -0.032f; options.eye_x[1] = 0.032f;
    std::set<std::string> seen;
    std::map<std::string, int> refused;
    uint32_t world = 0, unchanged = 0, positions = 0, lights = 0, directions = 0, bindless = 0, invalid = 0, has_matrix = 0, motions = 0, motion_missed = 0, cameras = 0;
    Words broken;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(captures)) {
        if (entry.path().extension() != ".spv") continue;
        std::ifstream in(entry.path(), std::ios::binary);
        const std::string bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        if (bytes.size() % 4 || !seen.insert(bytes).second) continue; // captures repeat the same modules
        Words words(bytes.size()/4);
        std::memcpy(words.data(), bytes.data(), bytes.size());
        const auto r = x4vr::patch_spirv(words, options);
        if (!r.refused.empty()) {
            ++refused[r.refused];
            expect(r.words == words, "a refused module was changed");
            continue;
        }
        world += r.world; unchanged += r.words == words;
        positions += r.positions; lights += r.lights; directions += r.directions; bindless += r.bindless; motions += r.motions; motion_missed += r.motion_missed; cameras += r.cameras;
        if (r.world) expect(r.positions > 0, "a world shader was not shifted: "+entry.path().string());
        else has_matrix += bytes.find("M_worldviewprojection") != std::string::npos;
        if (r.world && broken.empty()) broken = r.words;
        if (validate && r.words != words && !valid(validator, r.words, scratch)) {
            ++invalid;
            expect(false, "spirv-val rejects patched "+entry.path().string());
        }
    }
    if (validate && !broken.empty()) { // the validator must notice a damaged module
        broken[3] = 10; // id bound below the ids in use
        std::printf("(one spirv-val error is expected here)\n");
        expect(!valid(validator, broken, scratch), "spirv-val accepts a damaged module");
    }
    std::filesystem::remove_all(scratch);
    // A few of X4's shaders declare the object block without projecting with it (8 of 823). Many more
    // means that the patcher no longer recognises the matrix.
    expect(has_matrix*20 <= seen.size(), std::to_string(has_matrix)+" shaders have M_worldviewprojection but are not shifted");
    // Every shader that reads last frame's matrix stores its product in one output (IO_mv) that moves with the eye.
    expect(!motion_missed, std::to_string(motion_missed)+" shaders read M_prevworldviewprojection, but their motion output was not found");
    std::printf("X4 shaders: %u motion vector outputs moved with the eye, %u camera blocks added\n", motions, cameras);
    std::printf("X4 shaders: %zu modules, %u world, %u need no patch, %u invalid; %u position, %u lighting, %u direction (left alone), %u texture places\n",
                seen.size(), world, unchanged, invalid, positions, lights, directions, bindless);
    for (const auto& [reason, count] : refused) std::printf("  refused: %d, %s\n", count, reason.c_str());
}
}

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    try {
        const Words junk{1, 2, 3};
        expect(!x4vr::patch_spirv(junk, {}).refused.empty() && x4vr::patch_spirv(junk, {}).words == junk, "junk was not refused");
        try { gpu_tests(); } catch (const NoGpu& reason) { std::printf("GPU tests skipped: %s\n", reason.what()); }
        corpus_tests(argc > 1 ? argv[1] : X4VR_CAPTURES, argc > 2 ? argv[2] : X4VR_SPIRV_VAL);
    } catch (const std::exception& error) { std::printf("FAILED: %s\n", error.what()); return 1; }
    if (failures) std::printf("%d check(s) failed\n", failures);
    else std::printf("all checks passed\n");
    return failures ? 1 : 0;
}
