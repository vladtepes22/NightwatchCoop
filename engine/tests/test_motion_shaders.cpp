// SPDX-License-Identifier: GPL-2.0-or-later
#include <cstdlib>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <setjmp.h>
#include <sirit/sirit.h>
#include <unordered_map>
#include <unordered_set>
#include "common/hash.h"
#include "common/serdes.h"
#include "shader_recompiler/backend/spirv/emit_spirv.h"
#include "shader_recompiler/ir/ir_emitter.h"
#include "video_core/renderer_vulkan/vk_pipeline_serialization.h"

static void CheckMetadata() {
    using namespace Shader;
    const auto load = [](bool motion, u32 version, bool vertex = true) {
        Info original{};
        original.hw_stage = vertex ? HwStage::Vertex : HwStage::Fragment;
        original.sw_stage = vertex ? SwStage::Vertex : SwStage::Fragment;
        original.pgm_hash = 0x123456;
        StageSpecialization spec{};
        spec.info = &original;
        spec.runtime_info.Initialize(original.hw_stage, original.sw_stage);
        if (vertex) {
            spec.runtime_info.hw.vs.motion_vectors = motion;
        } else {
            spec.runtime_info.hw.fs.motion_vectors = motion;
        }
        const auto hash = HashCombine(original.pgm_hash, u64{2});
        Serialization::Archive output;
        Serialization::Writer writer{output};
        writer.Write(u32{8}); // ShaderMetaVersion (vk_pipeline_serialization.cpp)
        writer.Write(version);
        writer.Write(hash);
        writer.Write(size_t{2});
        spec.Serialize(output);
        original.Serialize(output);
        Serialization::Archive input{output.TakeOff()};
        Info restored{};
        StageSpecialization restored_spec{};
        restored_spec.info = &restored;
        std::optional<Gcn::FetchShaderData> fetch;
        size_t index{};
        const bool loaded = Vulkan::LoadShaderMeta(input, restored, fetch, restored_spec, index, hash);
        if (loaded) {
            assert(index == 2 && restored.pgm_hash == original.pgm_hash);
            assert(restored_spec.runtime_info == spec.runtime_info);
            assert(restored_spec.info == &restored);
        }
        return loaded;
    };
    assert(!load(true, 7));
    assert(load(true, 11));
    assert(!load(true, 8)); // the four atomic exchanges
    MotionVectors::plain_stores = false;
    assert(load(true, 8));
    assert(!load(true, 11));
    MotionVectors::plain_stores = true;
    assert(load(false, 7));
    assert(!load(false, 8));
    assert(!load(false, 11));
    assert(!load(true, 99));
    // Pixel shaders of the motion target: each format takes only its own stored code.
    for (const bool packed : {true, false}) {
        MotionVectors::packed = packed;
        assert(load(true, 10, false) == packed);
        assert(load(true, 7, false) == !packed);
        assert(load(false, 7, false));
        assert(!load(false, 10, false));
    }
    MotionVectors::packed = true;
}

// The type of the motion output: two u32 packed, else four floats; and one packHalf2x16.
static void CheckMotionOutput(const std::vector<u32>& code, bool packed) {
    std::unordered_map<u32, std::pair<u32, u32>> vectors, pointers; // id -> (component, count) / (class, type)
    std::unordered_set<u32> uints, floats;
    u32 output = 0, output_type = 0, packs = 0;
    for (size_t i = 5; i < code.size(); i += code[i] >> 16) {
        const u32* w = &code[i];
        switch (static_cast<spv::Op>(w[0] & 0xffff)) {
        case spv::Op::OpDecorate:
            if (w[2] == u32(spv::Decoration::Location) && w[3] == Shader::MotionVectors::Output) output = w[1];
            break;
        case spv::Op::OpTypeInt: if (w[2] == 32 && w[3] == 0) uints.insert(w[1]); break;
        case spv::Op::OpTypeFloat: if (w[2] == 32) floats.insert(w[1]); break;
        case spv::Op::OpTypeVector: vectors[w[1]] = {w[2], w[3]}; break;
        case spv::Op::OpTypePointer: pointers[w[1]] = {w[2], w[3]}; break;
        case spv::Op::OpVariable: if (output && w[2] == output) output_type = w[1]; break;
        case spv::Op::OpExtInst: packs += w[4] == 58; break; // GLSL.std.450 PackHalf2x16
        default: break;
        }
    }
    assert(output && output_type);
    const auto [component, count] = vectors.at(pointers.at(output_type).second);
    assert(packed ? uints.contains(component) && count == 2 : floats.contains(component) && count == 4);
    assert(packs == (packed ? 1u : 0u));
}

static void CheckMotionInterface(const std::vector<u32>& code, bool vertex_motion, bool plain_stores) {
    using namespace Shader;
    std::unordered_map<u32, u32> sets, bindings, storage;
    std::unordered_set<u32> int64_types;
    std::unordered_set<u32> physical; // pointers into the parameter and position buffers
    unsigned atomic_stores = 0, plain = 0;
    for (size_t i = 5; i < code.size();) {
        const u32 count = code[i] >> 16;
        assert(count && count <= code.size() - i);
        const auto op = static_cast<spv::Op>(code[i] & 0xffff);
        if (op == spv::Op::OpTypeInt && code[i + 2] == 64) {
            int64_types.insert(code[i + 1]);
        }
        if (op == spv::Op::OpDecorate && count == 4) {
            if (code[i + 2] == u32(spv::Decoration::DescriptorSet)) {
                sets[code[i + 1]] = code[i + 3];
            }
            if (code[i + 2] == u32(spv::Decoration::Binding)) {
                bindings[code[i + 1]] = code[i + 3];
            }
        }
        if (op == spv::Op::OpVariable) {
            storage[code[i + 2]] = code[i + 3];
        }
        if (op == spv::Op::OpConstant && int64_types.contains(code[i + 1])) {
            assert(count == 5 && code[i + 4] == 0 && code[i + 3] <= 32);
        }
        atomic_stores += op == spv::Op::OpAtomicExchange;
        if (op == spv::Op::OpConvertUToPtr) {
            physical.insert(code[i + 2]);
        }
        plain += op == spv::Op::OpStore && physical.contains(code[i + 1]);
        i += count;
    }
    unsigned motion_descriptors = 0;
    for (const auto& [id, set] : sets) {
        if (set == MotionVectors::DescriptorSet) {
            ++motion_descriptors;
            assert(bindings.at(id) == MotionVectors::AddressBinding);
            assert(storage.at(id) == u32(spv::StorageClass::Uniform));
        }
    }
    assert(motion_descriptors == (vertex_motion ? 1u : 0u));
    assert(atomic_stores == (vertex_motion && !plain_stores ? 4u : 0u));
    assert(plain == (vertex_motion && plain_stores ? 1u : 0u));
    static_assert(sizeof(PushData) == 176); // 128 + Native+'s bb_hdr words (resource.h)
}

int main(int argc, char** argv) {
    using namespace Shader;
    CheckMetadata();
    const std::filesystem::path dir = argc > 1 ? argv[1] : ".";
    std::filesystem::create_directories(dir);
    for (bool vertex : {true, false}) {
        for (int variant = 0; variant < 3; ++variant) {
            const bool motion = variant != 0;
            // The third build has the older format or stores: BB_OBJECT_MOTION_PACKED=0, _PLAIN_STORES=0.
            MotionVectors::packed = MotionVectors::plain_stores = variant != 2;
            Info info{};
            info.hw_stage = vertex ? HwStage::Vertex : HwStage::Fragment;
            info.sw_stage = vertex ? SwStage::Vertex : SwStage::Fragment;
            RuntimeInfo runtime{};
            runtime.Initialize(info.hw_stage, info.sw_stage);
            if (vertex) {
                runtime.hw.vs.motion_vectors = motion;
            } else {
                runtime.hw.fs.motion_vectors = motion;
                runtime.hw.fs.color_buffers[0].num_format = AmdGpu::NumberFormat::Float;
            }
            Common::ObjectPool<IR::Inst> pool;
            IR::Block block(pool);
            IR::IREmitter ir(block);
            const auto output = vertex ? IR::Attribute::Position0 : IR::Attribute::RenderTarget0;
            for (u32 component = 0; component < 4; ++component) {
                info.stores.Set(output, component);
                if (!vertex && component < 2) {
                    info.loads.Set(IR::Attribute::FragCoord, component);
                    ir.SetAttribute(output, ir.GetAttribute(IR::Attribute::FragCoord, component), component);
                } else {
                    ir.SetAttribute(output, ir.Imm32(component == 3 ? 1.0f : 0.0f), component);
                }
            }
            ir.Epilogue();
            IR::Program program(info);
            program.blocks.push_back(&block);
            program.syntax_list.push_back({.data = {.block = &block},
                                           .type = IR::AbstractSyntaxNode::Type::Block});
            program.syntax_list.push_back({.type = IR::AbstractSyntaxNode::Type::Return});
            Profile profile{};
            profile.supported_spirv = 0x00010600;
            profile.support_int64 = true;
            Backend::Bindings bindings{};
            const auto code = Backend::SPIRV::EmitSPIRV(profile, runtime, program, bindings);
            CheckMotionInterface(code, vertex && motion, MotionVectors::plain_stores);
            if (!vertex && motion) {
                CheckMotionOutput(code, MotionVectors::packed);
            }
            const auto path = dir / (std::string(vertex ? "vertex" : "fragment") +
                                      (variant == 2 ? "-motion-before.spv" : motion ? "-motion.spv" : "-plain.spv"));
            std::ofstream out(path, std::ios::binary);
            out.write(reinterpret_cast<const char*>(code.data()), code.size() * sizeof(u32));
            if (!out) { return 1; }
        }
    }
}
