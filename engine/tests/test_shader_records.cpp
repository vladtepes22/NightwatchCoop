// SPDX-License-Identifier: GPL-3.0-or-later
// Which stored shader a draw may take (StageSpecialization::operator==, PipelineCache::GetProgram), for records the
// shader catalog brings (docs/pipeline_compiles.md, "Records from BB Vulkan"): what a compile reads from the
// draw must keep two modules apart. And the renumbering of pipeline keys when a catalog joins a cache. No GPU.
#undef NDEBUG
#include <cassert>
#include <cstdio>
#include <cstring>

#include "shader_lab_keys.h"
#include "shader_recompiler/info.h"
#include "shader_recompiler/specialization.h"

using namespace Shader;

namespace {

struct Draw {
    AmdGpu::Buffer vertex{}, constants{};
    AmdGpu::Image image = AmdGpu::Image::Null(false);
    Backend::Bindings start{};
    RuntimeInfo runtime{};

    Draw() {
        vertex.base_address = 0x1000;
        vertex.stride = 16;
        vertex.num_records = 64;
        vertex.dst_sel_x = 4;
        vertex.dst_sel_y = 5;
        vertex.dst_sel_z = 6;
        vertex.dst_sel_w = 7;
        vertex.data_format = u32(AmdGpu::DataFormat::Format8_8_8_8);
        vertex.num_format = u32(AmdGpu::NumberFormat::Uint);
        constants = AmdGpu::Buffer::Placeholder(256);
        image.base_address = 0x10;
        runtime.Initialize(HwStage::Vertex, SwStage::Vertex);
    }
};

/// The specialization a draw looks its module up with.
struct Lookup {
    std::array<u32, 16> user_data{};
    alignas(16) std::array<u32, 8> table{};
    Info info{};
    StageSpecialization spec;

    explicit Lookup(const Draw& draw) {
        std::memcpy(table.data(), &draw.vertex, 16);
        const u32* address = table.data();
        std::memcpy(&user_data[2], &address, 8);
        info.hw_stage = HwStage::Vertex;
        info.sw_stage = SwStage::Vertex;
        info.has_fetch_shader = true;
        info.user_data = user_data;
        info.flattened_ud_buf.resize(12);
        std::memcpy(info.flattened_ud_buf.data(), &draw.constants, 16);
        std::memcpy(info.flattened_ud_buf.data() + 4, &draw.image, 32);
        auto& buffer = info.buffers.emplace_back();
        buffer.sharp_fetch.load_mask = 0xF;
        for (u16 i = 0; i < 4; ++i) buffer.sharp_fetch.offsets[i] = i;
        auto& image = info.images.emplace_back();
        image.sharp_fetch.load_mask = 0xFF;
        for (u16 i = 0; i < 8; ++i) image.sharp_fetch.offsets[i] = 4 + i;
        Gcn::FetchShaderData fetch{};
        fetch.attributes.push_back({.semantic = 0, .dest_vgpr = 4, .num_elements = 4, .sgpr_base = 2, .dword_offset = 0});
        Gcn::fetch_override = &fetch;
        spec = StageSpecialization(info, draw.runtime, Profile{}, draw.start);
        Gcn::fetch_override = nullptr;
    }
};

bool SameModule(const Draw& stored, const Draw& drawn) {
    const Lookup a(stored), b(drawn);
    return a.spec == b.spec;
}

template <class Change>
void Apart(const char* what, Change&& change) {
    Draw other;
    change(other);
    if (SameModule(Draw{}, other) || SameModule(other, Draw{})) {
        std::printf("FAIL: a module made with another %s would be drawn with\n", what);
        std::exit(1);
    }
}

} // namespace

int main() {
    assert(SameModule(Draw{}, Draw{}));
    // The number class of these is the same as UINT's; the module converts the values it reads.
    Apart("vertex conversion (USCALED)", [](Draw& d) { d.vertex.num_format = u32(AmdGpu::NumberFormat::Uscaled); });
    Apart("vertex conversion (UNORM32)", [](Draw& d) {
        d.vertex.num_format = u32(AmdGpu::NumberFormat::Unorm);
        d.vertex.data_format = u32(AmdGpu::DataFormat::Format32_32_32_32);
    });
    Apart("vertex number class", [](Draw& d) { d.vertex.num_format = u32(AmdGpu::NumberFormat::Sint); });
    Apart("vertex swizzle", [](Draw& d) { d.vertex.dst_sel_w = 1; });
    Apart("vertex buffer (none)", [](Draw& d) { d.vertex = AmdGpu::Buffer::Null(); });
    Apart("buffer stride", [](Draw& d) { d.constants.stride = 16; });
    Apart("buffer swizzling", [](Draw& d) { d.constants.swizzle_enable = 1; });
    Apart("image type", [](Draw& d) { d.image.type = u64(AmdGpu::ImageType::Color3D); });
    Apart("image format", [](Draw& d) { d.image.num_format = u64(AmdGpu::NumberFormat::Uint); });
    Apart("image colour space", [](Draw& d) { d.image.num_format = u64(AmdGpu::NumberFormat::Srgb); });
    Apart("first binding", [](Draw& d) { d.start.unified = 3; });
    Apart("first buffer", [](Draw& d) { d.start.buffer = 3; });
    Apart("first user data dword", [](Draw& d) { d.start.user_data = 3; });
    Apart("clip plane mask", [](Draw& d) { d.runtime.hw.vs.user_clip_plane_mask = 1; });
    Apart("motion flag", [](Draw& d) { d.runtime.hw.vs.motion_vectors = 1; });
    Apart("vertex output", [](Draw& d) { d.runtime.hw.vs.outputs[0][0] = Output::ClipDist0; });
    // What the compile does not read may differ: the module is shared.
    Draw moved;
    moved.vertex.base_address = 0x20000;
    moved.vertex.num_records = 9;
    moved.constants.base_address = 0x30000;
    assert(SameModule(Draw{}, moved));

    // 1 becomes 2 and 2 becomes 3: a stage of 1 must not end at 3. 0 is an empty stage.
    std::array<u64, 4> hashes{1, 0, 2, 7};
    LabKeys::RenameStages(hashes, {{1, 2}, {2, 3}, {0, 9}});
    assert((hashes == std::array<u64, 4>{2, 0, 3, 7}));
    std::puts("Shader records: PASS");
}
