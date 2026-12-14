#include "spirv_patch.hpp"
#include <algorithm>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>

// Opcode and enum numbers from the SPIR-V specification (unified1).
namespace x4vr {
namespace {
enum Op : uint32_t {
    OpExtension = 10, OpMemberName = 6, OpExtInstImport = 11, OpEntryPoint = 15, OpCapability = 17,
    OpTypeBool = 20, OpTypeInt = 21, OpTypeFloat = 22, OpTypeVector = 23, OpTypeMatrix = 24, OpTypeImage = 25,
    OpTypeSampledImage = 27, OpTypeArray = 28, OpTypeStruct = 30, OpTypePointer = 32, OpConstant = 43,
    OpFunction = 54, OpFunctionEnd = 56, OpFunctionCall = 57, OpVariable = 59, OpLoad = 61, OpStore = 62,
    OpAccessChain = 65, OpInBoundsAccessChain = 66, OpDecorate = 71, OpMemberDecorate = 72,
    OpCompositeConstruct = 80, OpCompositeExtract = 81, OpCompositeInsert = 82, OpConvertUToF = 112,
    OpIAdd = 128, OpFAdd = 129, OpFSub = 131, OpIMul = 132, OpFMul = 133, OpFDiv = 136,
    OpMatrixTimesVector = 145, OpDot = 148, OpSelect = 169, OpFOrdGreaterThan = 186, OpLogicalOr = 166, OpReturn = 253,
};
enum : uint32_t {
    capability_multiview = 4439, builtin_position = 0, builtin_view_index = 4440,
    decoration_builtin = 11, decoration_flat = 14, decoration_binding = 33, decoration_set = 34, decoration_nonuniform = 5300,
    decoration_block = 2, decoration_col_major = 5, decoration_matrix_stride = 7, decoration_offset = 35,
    storage_input = 1, storage_uniform = 2, storage_output = 3, model_vertex = 0, model_fragment = 4,
};
struct Refused : std::runtime_error { using runtime_error::runtime_error; };
struct Instruction { uint32_t op; std::vector<uint32_t> args; };

std::string literal(const std::vector<uint32_t>& args, size_t first) {
    std::string text;
    for (size_t i = first; i < args.size(); ++i) for (int byte = 0; byte < 4; ++byte) {
        const char c = char(args[i] >> (8*byte));
        if (!c) return text;
        text += c;
    }
    return text;
}
std::vector<uint32_t> words_of(const char* text) {
    std::vector<uint32_t> out(std::strlen(text)/4+1);
    std::memcpy(out.data(), text, std::strlen(text));
    return out;
}

class Patcher {
public:
    Patcher(const std::vector<uint32_t>& words, const SpirvPatchOptions& options) : words_(words), options_(options) {}
    SpirvPatch run() {
        parse();
        find_stages();
        SpirvPatch result;
        std::vector<Instruction> functions;
        uint32_t function = 0;
        for (size_t i = first_function_; i < code_.size(); ++i) {
            auto instruction = code_[i];
            auto& a = instruction.args;
            if (instruction.op == OpFunction) function = a.at(1);
            const auto stage = stage_of_.find(function);
            const bool graphics = stage != stage_of_.end();
            emit_ = &functions;
            if (graphics && (instruction.op == OpAccessChain || instruction.op == OpInBoundsAccessChain) && textures_.count(a.at(2))) {
                a.at(3) = view_entry(stage->second, a.at(3));
                ++result.bindless;
            }
            if (graphics && instruction.op == OpReturn && entry_.count(function) && entry_.at(function) == model_vertex && world()) {
                shift_position();
                ++result.positions;
                result.motions += uint32_t(motion_outputs_.size());
                result.cameras = cameras_;
            }
            if (graphics && instruction.op == OpMatrixTimesVector && inverse_loads_.count(a.at(2))) {
                if (is_direction(a.at(3))) ++result.directions; // starfield: the ray through a pixel has no eye offset
                else {
                    const auto fixed = a.at(1), raw = id();
                    a.at(1) = raw;
                    functions.push_back(instruction);
                    const auto f = type_float();
                    const auto w = value(OpCompositeExtract, f, {raw, 3});
                    const auto x = value(OpCompositeExtract, f, {raw, 0});
                    const auto moved = value(OpFAdd, f, {x, value(OpFMul, f, {eye_x(stage->second), w})});
                    functions.push_back({OpCompositeInsert, {a.at(0), fixed, moved, raw, 0}});
                    ++result.lights;
                    continue;
                }
            }
            functions.push_back(std::move(instruction));
        }
        result.world = world();
        result.motion_missed = uint32_t(previous_loads_.size() && motion_outputs_.empty());
        if (!result.bindless && !result.positions && !result.lights) { result.words = words_; return result; }
        result.words = assemble(functions);
        return result;
    }

private:
    const std::vector<uint32_t>& words_;
    const SpirvPatchOptions& options_;
    std::vector<Instruction> code_, added_, *emit_{};   // added_: types, constants and variables
    size_t first_function_{};
    uint32_t bound_{};
    std::map<uint32_t, Instruction> definitions_;       // result id -> type, constant or variable
    std::map<uint32_t, std::map<std::string, uint32_t>> members_; // struct -> member name -> index
    std::map<uint32_t, uint32_t> sets_, bindings_;
    std::set<uint32_t> nonuniform_, textures_, inverse_loads_;
    // Motion vectors: loads of last frame's M_prevworldviewprojection in the vertex stage, the products
    // made with them, and the output variables those products are stored in (X4 9.00: IO_mv).
    std::set<uint32_t> previous_loads_, previous_clips_, motion_outputs_;
    std::map<uint32_t, uint32_t> entry_, stage_of_;     // function -> execution model (entry points; everything they call)
    std::map<uint32_t, std::set<uint32_t>> calls_;
    std::map<uint32_t, std::vector<uint32_t>> vectors_; // OpCompositeConstruct results
    std::map<uint32_t, uint32_t> view_index_;           // execution model -> ViewIndex variable
    uint32_t position_variable_{}, position_member_ = UINT32_MAX;
    // X4 links a vertex and a fragment shader into one module, each with its own variables for the
    // same uniform blocks. New code reads the one the vertex shader uses, if it has one.
    std::set<uint32_t> blocks_;
    uint32_t camera_{}, object_{}, cameras_{};
    std::vector<Instruction> added_decorations_;
    bool uses_object_{}, uses_view_projection_{}, uses_projection_{}; // whole matrices the vertex stage loads

    bool world() const { return uses_object_ || uses_view_projection_ || uses_projection_; }
    uint32_t id() { return bound_++; }

    void parse() {
        if (words_.size() < 5 || words_[0] != 0x07230203) throw Refused("not SPIR-V");
        bound_ = words_[3];
        for (size_t at = 5; at < words_.size();) {
            const auto count = words_[at] >> 16, op = words_[at] & 0xffff;
            if (!count || at+count > words_.size()) throw Refused("truncated instruction");
            code_.push_back({op, {words_.begin()+at+1, words_.begin()+at+count}});
            at += count;
        }
        const auto is_function = [](const auto& i) { return i.op == OpFunction; };
        first_function_ = size_t(std::find_if(code_.begin(), code_.end(), is_function)-code_.begin());
        uint32_t position_struct = 0;
        for (size_t i = 0; i < first_function_; ++i) {
            const auto& [op, a] = code_[i];
            if (op == OpMemberName) members_[a.at(0)][literal(a, 2)] = a.at(1);
            else if (op == OpEntryPoint) {
                if (a.at(0) == model_vertex || a.at(0) == model_fragment) entry_[a.at(1)] = a.at(0);
            } else if (op == OpDecorate) {
                if (a.at(1) == decoration_set) sets_[a.at(0)] = a.at(2);
                else if (a.at(1) == decoration_binding) bindings_[a.at(0)] = a.at(2);
                else if (a.at(1) == decoration_nonuniform) nonuniform_.insert(a.at(0));
                else if (a.at(1) == decoration_builtin && a.at(2) == builtin_position) position_variable_ = a.at(0);
                else if (a.at(1) == decoration_builtin && a.at(2) == builtin_view_index) throw Refused("already uses ViewIndex");
            } else if (op == OpMemberDecorate) {
                if (a.at(2) == decoration_builtin && a.at(3) == builtin_position) { position_struct = a.at(0); position_member_ = a.at(1); }
            } else if (op >= OpTypeBool && op <= OpTypePointer) definitions_[a.at(0)] = code_[i];
            else if (op == OpConstant || op == OpVariable) definitions_[a.at(1)] = code_[i];
        }
        for (const auto& [variable, definition] : definitions_) {
            if (definition.op != OpVariable) continue;
            const auto pointed = definitions_.at(definition.args[0]).args.at(2);
            const auto storage = definition.args.at(2);
            if (storage == storage_output && position_struct && pointed == position_struct) position_variable_ = variable;
            if (storage == storage_uniform && has_member(pointed, "M_projection")) blocks_.insert(camera_ = variable);
            if (storage == storage_uniform && has_member(pointed, "M_worldviewprojection")) blocks_.insert(object_ = variable);
            if (storage == 0 && set(variable) == 0 && table_length(pointed) == options_.bindless_half*2) {
                const auto element = definitions_.at(definitions_.at(pointed).args.at(1)).op;
                if (element != OpTypeImage && element != OpTypeSampledImage) throw Refused("texture table holds something else");
                textures_.insert(variable);
            }
        }
    }
    uint32_t set(uint32_t variable) const { const auto found = sets_.find(variable); return found == sets_.end() ? UINT32_MAX : found->second; }
    bool has_member(uint32_t type, const char* name) const {
        const auto found = members_.find(type);
        return found != members_.end() && found->second.count(name);
    }
    uint32_t table_length(uint32_t type) const { // 0 = not an array
        const auto& t = definitions_.at(type);
        if (t.op != OpTypeArray) return 0;
        const auto length = definitions_.find(t.args.at(2));
        return length == definitions_.end() ? 0 : length->second.args.at(2);
    }
    uint32_t pointed_type(uint32_t variable) const { return definitions_.at(definitions_.at(variable).args[0]).args.at(2); }

    // Which shader stage each function runs in, and which of X4's matrices the vertex stage uses.
    void find_stages() {
        uint32_t function = 0;
        for (size_t i = first_function_; i < code_.size(); ++i) {
            const auto& [op, a] = code_[i];
            if (op == OpFunction) function = a.at(1);
            else if (op == OpFunctionCall) calls_[function].insert(a.at(2));
            else if (op == OpCompositeConstruct) vectors_[a.at(1)] = {a.begin()+2, a.end()};
        }
        for (const auto& [entry, model] : entry_) {
            std::vector<uint32_t> open{entry};
            while (!open.empty()) {
                const auto f = open.back(); open.pop_back();
                const auto [at, added] = stage_of_.emplace(f, model);
                if (!added) { if (at->second != model) throw Refused("a function is shared by two stages"); continue; }
                for (const auto called : calls_[f]) open.push_back(called);
            }
        }
        std::map<uint32_t, std::string> chains; // access chain to a whole block member -> its name
        function = 0;
        for (size_t i = first_function_; i < code_.size(); ++i) {
            const auto& [op, a] = code_[i];
            if (op == OpFunction) function = a.at(1);
            const auto stage = stage_of_.find(function);
            if (stage == stage_of_.end()) continue;
            if ((op == OpAccessChain || op == OpInBoundsAccessChain) && blocks_.count(a.at(2))) {
                if (stage->second == model_vertex) (has_member(pointed_type(a.at(2)), "M_projection") ? camera_ : object_) = a.at(2);
                const auto index = definitions_.find(a.at(3));
                if (index == definitions_.end()) throw Refused("uniform block member is not a constant");
                std::string name;
                for (const auto& [member, number] : members_.at(pointed_type(a.at(2)))) if (number == index->second.args.at(2)) name = member;
                if (a.size() == 4) chains[a.at(1)] = name;
                else if (name.rfind("M_invprojection", 0) == 0) throw Refused("reads single elements of the inverse projection");
            } else if (op == OpLoad && chains.count(a.at(2))) {
                const auto& name = chains.at(a.at(2));
                if (name == "M_invprojection" || name == "M_invprojection_uj") inverse_loads_.insert(a.at(1));
                if (stage->second == model_vertex) {
                    uses_object_ |= name == "M_worldviewprojection";
                    uses_view_projection_ |= name == "M_viewprojection";
                    uses_projection_ |= name == "M_projection";
                    if (name == "M_prevworldviewprojection") previous_loads_.insert(a.at(1));
                }
            } else if (stage->second == model_vertex && op == OpMatrixTimesVector && previous_loads_.count(a.at(2))) {
                previous_clips_.insert(a.at(1));
            } else if (stage->second == model_vertex && op == OpStore && previous_clips_.count(a.at(1)) && output_vec4(a.at(0))) {
                motion_outputs_.insert(a.at(0));
            } else if (!inverse_loads_.empty() && op != OpMatrixTimesVector) {
                // Ids and literals share the operand list, so this can refuse too much, never too little.
                if (op != OpAccessChain && op != OpInBoundsAccessChain && op != OpLoad && op != OpCompositeExtract)
                    for (size_t k = 2; k < a.size(); ++k) if (inverse_loads_.count(a[k])) throw Refused("unknown use of the inverse projection");
                if ((op == OpCompositeExtract && inverse_loads_.count(a.at(2))) || (op == OpStore && inverse_loads_.count(a.at(1))))
                    throw Refused("unknown use of the inverse projection");
            }
        }
        if (world() && !position_variable_) throw Refused("no Position output");
    }
    bool output_vec4(uint32_t variable) const { // an Output variable of four floats
        const auto found = definitions_.find(variable);
        if (found == definitions_.end() || found->second.op != OpVariable || found->second.args.at(2) != storage_output) return false;
        const auto& type = definitions_.at(pointed_type(variable));
        return type.op == OpTypeVector && type.args.at(2) == 4;
    }
    // X4 rebuilds positions from depth as M_invprojection * vec4(x, y, depth, 1). A constant depth
    // of 1 (the near plane) is only used to get the direction through a pixel.
    bool is_direction(uint32_t vector) const {
        const auto parts = vectors_.find(vector);
        if (parts == vectors_.end() || parts->second.size() != 4) return false;
        const auto z = definitions_.find(parts->second[2]);
        return z != definitions_.end() && z->second.op == OpConstant;
    }

    // --- new code ---
    uint32_t value(Op op, uint32_t type, std::initializer_list<uint32_t> operands) {
        const auto result = id();
        Instruction i{op, {type, result}};
        i.args.insert(i.args.end(), operands);
        emit_->push_back(std::move(i));
        return result;
    }
    uint32_t global(Op op, std::vector<uint32_t> operands, size_t result_at) { // reuses an equal type or constant: duplicates are invalid
        if (op != OpVariable) for (const auto& [existing, definition] : definitions_) {
            auto same = definition.args;
            if (definition.op != op) continue;
            same.erase(same.begin()+ptrdiff_t(result_at));
            if (same == operands) return existing;
        }
        const auto result = id();
        operands.insert(operands.begin()+ptrdiff_t(result_at), result);
        added_.push_back({op, operands});
        definitions_[result] = added_.back();
        return result;
    }
    uint32_t type_float() { return global(OpTypeFloat, {32}, 0); }
    uint32_t type_uint() { return global(OpTypeInt, {32, 0}, 0); }
    uint32_t type_vec3() { const auto f = type_float(); return global(OpTypeVector, {f, 3}, 0); }
    uint32_t pointer(uint32_t storage, uint32_t type) { return global(OpTypePointer, {storage, type}, 0); }
    uint32_t constant(uint32_t type, uint32_t bits) { return global(OpConstant, {type, bits}, 1); }
    uint32_t constant(float number) { uint32_t bits; std::memcpy(&bits, &number, 4); return constant(type_float(), bits); }
    uint32_t load_view_index(uint32_t model) {
        auto& variable = view_index_[model];
        if (!variable) variable = global(OpVariable, {pointer(storage_input, type_uint()), storage_input}, 1);
        return value(OpLoad, type_uint(), {variable});
    }
    uint32_t view_entry(uint32_t model, uint32_t index) { // index + ViewIndex * half, in the index's own type
        const auto type = type_of(index);
        const auto u = type_uint();
        auto offset = value(OpIMul, u, {load_view_index(model), constant(u, options_.bindless_half)});
        // OpIAdd accepts operands of either signedness; the result keeps the type X4's index has.
        const auto moved = value(OpIAdd, type, {index, offset});
        // ponytail: ViewIndex itself is not marked NonUniform. Each view's invocations run as their own
        // group on NVIDIA; mark it (needs the capability) if an AMD card mixes the eyes' textures.
        if (nonuniform_.count(index)) nonuniform_.insert(moved);
        return moved;
    }
    uint32_t type_of(uint32_t result) const {
        if (const auto found = definitions_.find(result); found != definitions_.end() && found->second.op == OpConstant) return integer(found->second.args[0]);
        for (size_t i = first_function_; i < code_.size(); ++i) {
            const auto& [op, a] = code_[i];
            if (a.size() < 2 || a[1] != result || op == OpStore) continue;
            const auto type = definitions_.find(a[0]);
            if (type != definitions_.end() && type->second.op == OpTypeInt) return integer(a[0]);
        }
        throw Refused("texture index has no known type");
    }
    uint32_t integer(uint32_t type) const {
        const auto& t = definitions_.at(type);
        if (t.op != OpTypeInt || t.args.at(1) != 32) throw Refused("texture index is not a 32-bit integer");
        return type;
    }
    uint32_t eye_x(uint32_t model) {
        const auto f = type_float();
        const auto view = value(OpConvertUToF, f, {load_view_index(model)});
        return value(OpFAdd, f, {constant(options_.eye_x[0]), value(OpFMul, f, {view, constant(options_.eye_x[1]-options_.eye_x[0])})});
    }
    uint32_t element(uint32_t block, const char* matrix, uint32_t column, uint32_t row) {
        const auto& names = members_.at(pointed_type(block));
        const auto member = names.find(matrix);
        if (member == names.end()) throw Refused(std::string("uniform block has no ")+matrix);
        const auto u = type_uint(), f = type_float();
        const auto chain = value(OpAccessChain, pointer(storage_uniform, f),
            {block, constant(u, member->second), constant(u, column), constant(u, row)});
        return value(OpLoad, f, {chain});
    }
    uint32_t row(uint32_t block, const char* matrix, uint32_t number) { // x, y, z of one row
        const auto x = element(block, matrix, 0, number), y = element(block, matrix, 1, number), z = element(block, matrix, 2, number);
        return value(OpCompositeConstruct, type_vec3(), {x, y, z});
    }
    uint32_t above(uint32_t number, float limit) { return value(OpFOrdGreaterThan, global(OpTypeBool, {}, 0), {number, constant(limit)}); }
    // A perspective matrix takes w from the position, an orthographic one (UI, 2D) has w = 1.
    uint32_t perspective(uint32_t block, const char* matrix) {
        const auto r = row(block, matrix, 3);
        return above(value(OpDot, type_float(), {r, r}), 1e-12f);
    }
    // A shader without X4's camera block (52 of 894 world shaders, the interaction outline among them)
    // gets one: X4's graphics pipeline layout has the camera at set 1, binding 0 for every stage, with
    // M_projection at offset 64. Deriving P[0][0] from M_worldviewprojection and M_world assumes an
    // identity view matrix, which X4 uses in the cockpit but not on foot: there the right eye's outline
    // moved about half as far as the chair (2026-12-14). 0: set 1, binding 0 is taken, or SPIR-V 1.4+
    // (where uniforms join the entry point interface).
    uint32_t add_camera_block() {
        if (words_[1] >= 0x00010400) return 0;
        for (const auto& [variable, set] : sets_) if (set == 1 && bindings_.count(variable) && bindings_.at(variable) == 0) return 0;
        const auto vec4 = global(OpTypeVector, {type_float(), 4}, 0), mat4 = global(OpTypeMatrix, {vec4, 4}, 0);
        const auto block = id(); // its own type: an equal struct elsewhere would carry other decorations
        added_.push_back({OpTypeStruct, {block, mat4}});
        definitions_[block] = added_.back();
        members_[block]["M_projection"] = 0;
        const auto variable = global(OpVariable, {pointer(storage_uniform, block), storage_uniform}, 1);
        added_decorations_ = {{OpDecorate, {block, decoration_block}}, {OpMemberDecorate, {block, 0, decoration_offset, 64}},
                              {OpMemberDecorate, {block, 0, decoration_col_major}}, {OpMemberDecorate, {block, 0, decoration_matrix_stride, 16}},
                              {OpDecorate, {variable, decoration_set, 1}}, {OpDecorate, {variable, decoration_binding, 0}}};
        ++cameras_;
        return variable;
    }
    // P * T(-eye) changes clip.x by -P[0][0] * eye for a point (w = 1) and nothing else. This does
    // not go through clip.z, because some of X4's shaders scale it afterwards (ALPHADEPTHSCALE).
    void shift_position() {
        const auto f = type_float(), u = type_uint();
        uint32_t is_perspective = 0;
        const auto also = [&](uint32_t test) {
            is_perspective = is_perspective ? value(OpLogicalOr, global(OpTypeBool, {}, 0), {is_perspective, test}) : test;
        };
        if (uses_object_) also(perspective(object_, "M_worldviewprojection"));
        if (uses_view_projection_) also(perspective(camera_, "M_viewprojection")); // instanced draws
        if (!is_perspective) also(perspective(camera_, "M_projection"));
        uint32_t scale;
        const auto camera = camera_ ? camera_ : add_camera_block();
        if (camera) scale = element(camera, "M_projection", 0, 0);
        else { // M_worldviewprojection = P * M_world, true while X4's view matrix is identity (cockpit, not on foot)
            const auto combined = row(object_, "M_worldviewprojection", 0), plain = row(object_, "M_world", 0);
            const auto length = value(OpDot, f, {plain, plain});
            const auto safe = value(OpSelect, f, {above(length, 0), length, constant(1.f)}); // X4's blocks are zero at first
            scale = value(OpFDiv, f, {value(OpDot, f, {combined, plain}), safe});
        }
        const auto used = value(OpSelect, f, {is_perspective, scale, constant(0.f)});
        const auto offset = value(OpFMul, f, {used, eye_x(model_vertex)});
        const auto p = pointer(storage_output, f);
        const auto component = [&](uint32_t c) {
            return position_member_ == UINT32_MAX ? value(OpAccessChain, p, {position_variable_, constant(u, c)})
                : value(OpAccessChain, p, {position_variable_, constant(u, position_member_), constant(u, c)});
        };
        const auto x = component(0), w = component(3); // in this order: the same ids as before motion vectors
        move_clip_x(x, w, offset);
        // Last frame's clip position (motion vectors). Last frame's eye sat as far beside its camera, so the
        // point moves by the same offset; left alone, the eye distance would read as sideways motion of every
        // pixel, opposite in the two eyes, and a temporal filter (DLSS, TAA) would fetch the wrong history.
        for (const auto motion : motion_outputs_)
            move_clip_x(value(OpAccessChain, p, {motion, constant(u, 0)}), value(OpAccessChain, p, {motion, constant(u, 3)}), offset);
    }
    // clip.x -= offset, through pointers to a clip position's x and w.
    void move_clip_x(uint32_t x, uint32_t w_pointer, uint32_t offset) {
        const auto f = type_float();
        if (options_.nearest > 0) { // w is the distance: nearer than nearest, the offset shrinks with w (a linear map, clipping stays right)
            // Behind the eye (w <= 0) the offset stays whole: big floor triangles reach behind the camera, and a
            // negative factor there pulled the near floor the wrong way (2026-12-13, on foot).
            const auto w = value(OpLoad, f, {w_pointer});
            const auto closer = value(OpSelect, f, {above(w, 0.f), value(OpFDiv, f, {w, constant(options_.nearest)}), constant(1.f)});
            const auto factor = value(OpSelect, f, {above(w, options_.nearest), constant(1.f), closer});
            offset = value(OpFMul, f, {offset, factor});
        }
        const auto moved = value(OpFSub, f, {value(OpLoad, f, {x}), offset});
        emit_->push_back({OpStore, {x, moved}});
    }

    std::vector<uint32_t> assemble(const std::vector<Instruction>& functions) {
        std::vector<uint32_t> out(words_.begin(), words_.begin()+5);
        out[3] = bound_;
        const auto write = [&](const Instruction& i) {
            out.push_back(uint32_t(i.args.size()+1) << 16 | i.op);
            out.insert(out.end(), i.args.begin(), i.args.end());
        };
        // Section order: capabilities, extensions, imports, memory model, entry points, ..., decorations, types.
        bool capability{}, extension{}, decorated{};
        const auto decorate = [&] {
            decorated = true;
            for (const auto& [model, variable] : view_index_) {
                write({OpDecorate, {variable, decoration_builtin, builtin_view_index}});
                if (model == model_fragment) write({OpDecorate, {variable, decoration_flat}}); // required there, forbidden in vertex shaders
            }
            for (const auto n : nonuniform_) if (n >= words_[3]) write({OpDecorate, {n, decoration_nonuniform}});
            for (const auto& i : added_decorations_) write(i);
        };
        for (size_t i = 0; i < first_function_; ++i) {
            auto instruction = code_[i];
            const auto op = instruction.op;
            if (op != OpCapability && !capability) { capability = true; write({OpCapability, {capability_multiview}}); }
            if (op != OpCapability && op != OpExtension && !extension) { extension = true; write({OpExtension, words_of("SPV_KHR_multiview")}); }
            if (op == OpEntryPoint) if (const auto v = view_index_.find(instruction.args[0]); v != view_index_.end()) instruction.args.push_back(v->second);
            if (!decorated && op >= OpTypeBool - 1 && op <= OpTypePointer) decorate(); // the first type (OpTypeVoid = 19)
            write(instruction);
        }
        for (const auto& i : added_) write(i);
        for (const auto& i : functions) write(i);
        return out;
    }
};
}

SpirvPatch patch_spirv(const std::vector<uint32_t>& words, const SpirvPatchOptions& options) {
    try { return Patcher(words, options).run(); }
    catch (const std::exception& error) { // Refused, or std::out_of_range from a malformed module
        SpirvPatch result;
        result.words = words;
        result.refused = error.what();
        return result;
    }
}
}
