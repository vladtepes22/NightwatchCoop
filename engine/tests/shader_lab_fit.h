// SPDX-License-Identifier: GPL-3.0-or-later
// bb-shader-lab: a converted shader state whose tables are another draw's (tools/recipe_catalog.py; BB_LAB_FIT=1).
// Part of tests/shader_lab.cpp.
//
// A recipe file keeps a permutation's specialization, but some of its records hold the flattened user data of the program's
// first draw instead of this permutation's own. Compiled from those the specialization comes out different, and
// the record would be left out. Here the descriptors in the flattened user data are set to what the
// specialization says. Used only when a catalog is made: RecompileBatch then compiles and compares the
// result as any other state, so a fit that misses is still left out.
// Not fitted, because the specialization does not tell all a module takes from the descriptor: atomic images (their
// format), integer images that were not integer before (signed or not), written buffers without a descriptor (whether
// they are coherent).
#pragma once

namespace LabFit {

template <class Sharp>
bool Put(std::vector<u32>& flat, const SharpFetch<Sharp>& fetch, const Sharp& sharp, u32 dwords) {
    std::array<u32, sizeof(Sharp) / 4> words;
    std::memcpy(words.data(), &sharp, sizeof(sharp));
    for (u32 i = 0; i < dwords; ++i) {
        if (!(fetch.load_mask >> i & 1)) continue; // built into the code: the compare decides
        if (fetch.offsets[i] >= flat.size()) return false;
        flat[fetch.offsets[i]] = words[i];
    }
    return true;
}

/// Sets the V#'s or T#'s format to one the specialization reads the same way.
template <class Sharp>
bool SetFormat(Sharp& sharp, const auto& wanted) {
    if (wanted(sharp)) return true;
    const u32 formats = sizeof(Sharp) == 16 ? 16 : 64;
    for (u32 number = 0; number < (sizeof(Sharp) == 16 ? 8u : 16u); ++number) {
        for (u32 data = 1; data < formats; ++data) {
            Sharp tried = sharp;
            tried.data_format = data;
            tried.num_format = number;
            if (wanted(tried)) {
                sharp = tried;
                return true;
            }
        }
    }
    return false;
}

template <class Sharp>
bool SetSwizzle(Sharp& sharp, const AmdGpu::CompMapping& wanted) {
    if (sharp.DstSelect() == wanted) return true;
    for (u32 raw = 0; raw < 4096; ++raw) {
        sharp.dst_sel_x = raw & 7;
        sharp.dst_sel_y = raw >> 3 & 7;
        sharp.dst_sel_z = raw >> 6 & 7;
        sharp.dst_sel_w = raw >> 9 & 7;
        if (sharp.DstSelect() == wanted) return true;
    }
    return false;
}

inline bool FitBuffer(const Info& info, const BufferResource& desc, const BufferSpecialization& spec, bool bound,
                      std::vector<u32>& flat) {
    const auto now = desc.GetSharp(info);
    if (!bound) {
        return !now || Put(flat, desc.sharp_fetch, AmdGpu::Buffer::Null(), 4);
    }
    if (!now && desc.is_written) return false;
    AmdGpu::Buffer sharp = now;
    if (!now) sharp = AmdGpu::Buffer::Placeholder(1024);
    sharp.stride = spec.stride;
    sharp.swizzle_enable = spec.swizzle_enable;
    if (spec.swizzle_enable) {
        sharp.index_stride = spec.index_stride;
        sharp.element_size = spec.element_size;
    }
    if (spec.is_formatted) {
        const auto same = [&](const AmdGpu::Buffer& b) {
            return u32(b.GetDataFmt()) == spec.data_format && u32(b.GetNumberFmt()) == spec.num_format &&
                   b.GetNumberConversion() == spec.num_conversion;
        };
        if (!SetFormat(sharp, same) || !SetSwizzle(sharp, spec.dst_select)) return false;
    }
    return Put(flat, desc.sharp_fetch, sharp, 4);
}

inline bool FitImage(const Info& info, const ImageResource& desc, const ImageSpecialization& spec, bool bound,
                     std::vector<u32>& flat) {
    const auto now = desc.GetSharp(info);
    const u32 dwords = desc.is_r128 ? 4 : 8;
    if (!bound) {
        return !now || Put(flat, desc.sharp_fetch, AmdGpu::Image::Null(desc.is_depth), dwords);
    }
    const auto same_format = [&](const AmdGpu::Image& image) {
        return AmdGpu::IsInteger(image.GetNumberFmt()) == spec.is_integer &&
               image.GetNumberConversion() == spec.num_conversion && !AmdGpu::IsFmask(image.GetDataFmt()) &&
               (spec.is_storage || (image.GetNumberFmt() == AmdGpu::NumberFormat::Srgb) == spec.is_srgb);
    };
    const bool fits = now && same_format(now);
    if (!fits && (desc.is_atomic || spec.is_integer)) return false;
    // An unbound image reads as Image::Null: 8_8_8_8 UNORM, or a 32 bit float depth image.
    AmdGpu::Image sharp = now;
    if (!now) sharp.base_address = 0x100;
    if (!SetFormat(sharp, same_format)) return false;
    if (spec.is_storage && !SetSwizzle(sharp, spec.dst_select)) return false;
    if (desc.mip_fallback_mode == MipStorageFallbackMode::DynamicIndex) {
        if (!spec.num_bindings || spec.num_bindings > 16) return false;
        sharp.base_level = 0;
        sharp.last_level = spec.num_bindings - 1;
    }
    const auto same_type = [&](const AmdGpu::Image& image) {
        return image.GetViewType(desc.is_array) == spec.type && image.IsCube() == spec.is_cube;
    };
    for (u32 type = 8; type < 16 && !same_type(sharp); ++type) sharp.type = type;
    return same_type(sharp) && Put(flat, desc.sharp_fetch, sharp, dwords);
}

/// Whether `cap` (the state in `file`) now compiles to the resources of `spec`: changed in memory and in the file.
inline bool Fit(const fs::path& file, LoadedCapture& cap, const StageSpecialization& spec, const Profile& profile,
                Pools& pools) {
    ShaderParams params = cap.Params();
    Info info(HwStage(cap.header.hw_stage), SwStage(cap.header.sw_stage), params);
    RuntimeInfo runtime_info = cap.Runtime();
    const auto program = TranslateProgram(cap.code, pools, info, runtime_info, profile);
    const StageSpecialization now(info, runtime_info, profile, spec.start);
    if (now.buffers.size() != spec.buffers.size() || now.images.size() != spec.images.size() ||
        now.samplers.size() != spec.samplers.size() || !info.fmasks.empty()) {
        return false;
    }
    auto flat = cap.flat;
    flat.resize(std::max(flat.size(), info.flattened_ud_buf.size()));
    bool changed = false;
    u32 binding = 0;
    for (size_t i = 0; i < spec.buffers.size(); ++i, ++binding) {
        if (info.buffers[i].IsSpecial()) continue;
        const bool bound = spec.bitset[binding];
        if (bound == now.bitset[binding] && (!bound || now.buffers[i] == spec.buffers[i])) continue;
        if (!FitBuffer(info, info.buffers[i], spec.buffers[i], bound, flat)) return false;
        changed = true;
    }
    for (size_t i = 0; i < spec.images.size(); ++i, ++binding) {
        const bool bound = spec.bitset[binding];
        if (bound == now.bitset[binding] && (!bound || now.images[i] == spec.images[i])) continue;
        if (!FitImage(info, info.images[i], spec.images[i], bound, flat)) return false;
        changed = true;
    }
    for (size_t i = 0; i < spec.samplers.size(); ++i) {
        if (now.samplers[i] == spec.samplers[i]) continue;
        auto sampler = info.samplers[i].GetSharp(info);
        sampler.force_unnormalized.Assign(spec.samplers[i].force_unnormalized);
        sampler.force_degamma.Assign(spec.samplers[i].force_degamma);
        if (!Put(flat, info.samplers[i].sharp_fetch, sampler, 4)) return false;
        changed = true;
    }
    if (!changed) return false;
    const auto bytes = ReadAll(file);
    const size_t at = sizeof(cap.header) + cap.header.runtime_info_size +
                      size_t(cap.header.user_data_count + cap.header.code_dwords + cap.header.fetch_dwords) * 4;
    const size_t rest = at + size_t(cap.header.flat_dwords) * 4;
    if (rest > bytes.size()) return false;
    cap.flat = flat;
    cap.header.flat_dwords = u32(flat.size());
    Info::lab_flat = cap.flat.data();
    Info::lab_flat_size = cap.flat.size();
    std::vector<char> out(bytes.begin(), bytes.begin() + at);
    std::memcpy(out.data(), &cap.header, sizeof(cap.header));
    out.insert(out.end(), reinterpret_cast<const char*>(flat.data()), reinterpret_cast<const char*>(flat.data() + flat.size()));
    out.insert(out.end(), bytes.begin() + rest, bytes.end());
    return WriteAtomically(file, out.data(), out.size());
}

} // namespace LabFit
