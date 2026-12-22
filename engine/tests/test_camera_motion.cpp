// SPDX-License-Identifier: GPL-2.0-or-later
#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstdio>
#include "motion_half.h"
#include "video_core/renderer_vulkan/motion_target.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/texture_cache/image.h"
#include "video_core/host_shaders/camera_motion_comp.h"
#include <vk_mem_alloc.h>

// The barriers of the motion target's three uses (motion_target.h).
static void CheckBarriers() {
    using namespace Vulkan::MotionTarget;
    using Stage=vk::PipelineStageFlagBits2;
    using Access=vk::AccessFlagBits2;
    using Layout=vk::ImageLayout;
    const auto read=Barrier({},Layout::eColorAttachmentOptimal,Layout::eGeneral,true);
    assert(read.srcStageMask==Stage::eColorAttachmentOutput && read.srcAccessMask==Access::eColorAttachmentWrite);
    assert(read.dstStageMask==Stage::eComputeShader && read.dstAccessMask==Access::eShaderSampledRead);
    // Drawn into again after a read: the readers end first, a dump's copy too; loads and writes wait.
    const auto draw=Barrier({},Layout::eGeneral,Layout::eColorAttachmentOptimal,true);
    assert(draw.srcStageMask==(Stage::eComputeShader|Stage::eTransfer) && !draw.srcAccessMask);
    assert(draw.dstStageMask==Stage::eColorAttachmentOutput &&
           draw.dstAccessMask==(Access::eColorAttachmentRead|Access::eColorAttachmentWrite));
    const auto first=Barrier({},Layout::eUndefined,Layout::eColorAttachmentOptimal,true);
    assert(!first.srcStageMask && !first.srcAccessMask);
    // The next frame's clear of an image nothing has read.
    const auto again=Barrier({},Layout::eColorAttachmentOptimal,Layout::eColorAttachmentOptimal,true);
    assert(again.srcAccessMask==Access::eColorAttachmentWrite && again.dstStageMask==Stage::eColorAttachmentOutput);
    const auto full=Barrier({},Layout::eGeneral,Layout::eColorAttachmentOptimal,false);
    assert(full.srcStageMask==Stage::eAllCommands);
    std::puts("Motion target barriers: PASS");
}

int main() {
    CheckBarriers();
    Vulkan::Instance instance(-1, false);  // -1: best device (discrete first), not device 0 (often the iGPU)
    static vk::detail::DynamicLoader loader;
    vk::detail::DispatchLoaderDynamic d;
    d.init(loader.getProcAddress<PFN_vkGetInstanceProcAddr>("vkGetInstanceProcAddr"));
    d.init(instance.GetInstance()); d.init(instance.GetDevice());
    const auto device = instance.GetDevice();
    Vulkan::Scheduler scheduler(instance);
    constexpr u32 W=9,H=7,N=W*H;
    // 0 depth, 1 result, 2 object target RG32UI, 3 the RGBA32F one read through its integer view
    std::array<VideoCore::UniqueImage,4> images;
    std::array<vk::UniqueImageView,4> views;
    std::array<vk::DescriptorSetLayoutBinding,3> bindings{};
    for (u32 i=0;i<4;++i) {
        const auto format=i==1 ? vk::Format::eR16G16Sfloat : i==0 ? vk::Format::eR32G32B32A32Sfloat :
            Vulkan::MotionTarget::Format(i==2);
        const auto view_format=i<2 ? format : Vulkan::MotionTarget::ReadFormat(i==2);
        images[i]=VideoCore::UniqueImage(device,instance.GetAllocator());
        images[i].Create({.flags=i==3 ? vk::ImageCreateFlagBits::eMutableFormat : vk::ImageCreateFlags{},
            .imageType=vk::ImageType::e2D,.format=format,.extent={W,H,1},
            .mipLevels=1,.arrayLayers=1,.samples=vk::SampleCountFlagBits::e1,
            .tiling=vk::ImageTiling::eOptimal,.usage=vk::ImageUsageFlagBits::eSampled |
            (i==1 ? vk::ImageUsageFlagBits::eStorage : vk::ImageUsageFlagBits::eSampled) | vk::ImageUsageFlagBits::eTransferSrc |
            vk::ImageUsageFlagBits::eTransferDst});
        views[i]=device.createImageViewUnique({.image=vk::Image(images[i]),
            .viewType=vk::ImageViewType::e2D,.format=view_format,
            .subresourceRange={vk::ImageAspectFlagBits::eColor,0,1,0,1}},nullptr,d).value;
        if (i<3) bindings[i]={.binding=i,.descriptorType=i==1 ? vk::DescriptorType::eStorageImage :
            vk::DescriptorType::eSampledImage,.descriptorCount=1,
            .stageFlags=vk::ShaderStageFlagBits::eCompute};
    }
    auto descriptors=device.createDescriptorSetLayoutUnique({
        .flags=vk::DescriptorSetLayoutCreateFlagBits::ePushDescriptorKHR,
        .bindingCount=3,.pBindings=bindings.data()},nullptr,d).value;
    struct Params {
        std::array<float,12> reproject;
        std::array<float,4> proj,prev_proj;
        std::array<float,2> size,jitter,previous_jitter;
        u32 mode;
    };
    const vk::PushConstantRange push{vk::ShaderStageFlagBits::eCompute,0,sizeof(Params)};
    auto layout=device.createPipelineLayoutUnique({.setLayoutCount=1,.pSetLayouts=&*descriptors,
        .pushConstantRangeCount=1,.pPushConstantRanges=&push},nullptr,d).value;
    auto module=device.createShaderModuleUnique({.codeSize=sizeof(CAMERA_MOTION_COMP),
        .pCode=CAMERA_MOTION_COMP},nullptr,d).value;
    auto pipeline=device.createComputePipelineUnique({}, {
        .stage={.stage=vk::ShaderStageFlagBits::eCompute,.module=*module,.pName="main"},
        .layout=*layout},nullptr,d).value;
    VkBuffer staging{}; VmaAllocation allocation{}; VmaAllocationInfo ai{};
    const VkBufferCreateInfo bi{.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size=N*16*2,.usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    const VmaAllocationCreateInfo ac{.flags=VMA_ALLOCATION_CREATE_MAPPED_BIT |
        VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT,.usage=VMA_MEMORY_USAGE_AUTO,
        .requiredFlags=VK_MEMORY_PROPERTY_HOST_COHERENT_BIT};
    assert(vmaCreateBuffer(instance.GetAllocator(),&bi,&ac,&staging,&allocation,&ai)==VK_SUCCESS);
    const auto barrier=[&](vk::CommandBuffer cmd,vk::PipelineStageFlags2 src,
                          vk::AccessFlags2 src_access,vk::PipelineStageFlags2 dst,
                          vk::AccessFlags2 dst_access) {
        const vk::MemoryBarrier2 b{.srcStageMask=src,.srcAccessMask=src_access,
                                  .dstStageMask=dst,.dstAccessMask=dst_access};
        cmd.pipelineBarrier2({.memoryBarrierCount=1,.pMemoryBarriers=&b},d);
    };
    // One dispatch; the object target holds `vector` at `object_depth` (-1 / -2: MotionVectors) in
    // the packed or the wide format. The result's two half floats, all pixels alike.
    const auto dispatch=[&](float depth,float translation,float rotation,float object_depth,u32 mode,
                            bool jitter,bool packed,std::array<float,2> vector) {
        const u32 object=packed ? 2 : 3;
        auto* pixels=static_cast<float*>(ai.pMappedData);
        for (u32 p=0;p<N;++p) {
            pixels[p*4]=depth;
            if (packed) {
                auto* words=reinterpret_cast<u32*>(pixels)+N*4+p*2;
                words[0]=u32(MotionHalf::Pack(vector[0]))|u32(MotionHalf::Pack(vector[1]))<<16;
                words[1]=std::bit_cast<u32>(object_depth);
            } else {
                pixels[N*4+p*4]=vector[0]; pixels[N*4+p*4+1]=vector[1];
                pixels[N*4+p*4+2]=object_depth>=0 ? 1.f : 0.f; pixels[N*4+p*4+3]=std::max(object_depth,0.f);
            }
        }
        const auto cmd=scheduler.CommandBuffer();
        std::array<vk::ImageMemoryBarrier2,4> transitions{};
        for (u32 i=0;i<4;++i) transitions[i]={
            .srcStageMask=vk::PipelineStageFlagBits2::eAllCommands,
            .dstStageMask=vk::PipelineStageFlagBits2::eAllCommands,
            .dstAccessMask=vk::AccessFlagBits2::eMemoryRead|vk::AccessFlagBits2::eMemoryWrite,
            .oldLayout=vk::ImageLayout::eUndefined,.newLayout=vk::ImageLayout::eGeneral,
            .image=vk::Image(images[i]),.subresourceRange={vk::ImageAspectFlagBits::eColor,0,1,0,1}};
        cmd.pipelineBarrier2({.imageMemoryBarrierCount=4,.pImageMemoryBarriers=transitions.data()},d);
        for (u32 i : {0u,object}) {
            const vk::BufferImageCopy region{.bufferOffset=i ? N*16 : 0,
                .imageSubresource={vk::ImageAspectFlagBits::eColor,0,0,1},.imageExtent={W,H,1}};
            cmd.copyBufferToImage(staging,vk::Image(images[i]),vk::ImageLayout::eGeneral,region,d);
        }
        barrier(cmd,vk::PipelineStageFlagBits2::eTransfer,vk::AccessFlagBits2::eTransferWrite,
            vk::PipelineStageFlagBits2::eComputeShader,vk::AccessFlagBits2::eShaderRead);
        std::array<vk::DescriptorImageInfo,3> infos{};
        std::array<vk::WriteDescriptorSet,3> writes{};
        for (u32 i=0;i<3;++i) {
            infos[i]={.imageView=*views[i==2 ? object : i],.imageLayout=vk::ImageLayout::eGeneral};
            writes[i]={.dstBinding=i,.descriptorCount=1,.descriptorType=bindings[i].descriptorType,
                .pImageInfo=&infos[i]};
        }
        Params params{{1,0,rotation,translation,0,1,0,0,0,0,1,0},
            {1,1,1,-0.05f},{1,1,1,-0.05f},{W,H},
            {jitter ? 0.37f : 0.f,jitter ? -0.29f : 0.f},{0,0},mode};
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute,*pipeline,d);
        cmd.pushDescriptorSetKHR(vk::PipelineBindPoint::eCompute,*layout,0,writes,d);
        cmd.pushConstants(*layout,vk::ShaderStageFlagBits::eCompute,0,sizeof(params),&params,d);
        cmd.dispatch((W+7)/8,(H+7)/8,1,d);
        barrier(cmd,vk::PipelineStageFlagBits2::eComputeShader,vk::AccessFlagBits2::eShaderWrite,
            vk::PipelineStageFlagBits2::eTransfer,vk::AccessFlagBits2::eTransferRead);
        const vk::BufferImageCopy region{.imageSubresource={vk::ImageAspectFlagBits::eColor,0,0,1},
            .imageOffset={4,3,0},.imageExtent={1,1,1}};
        cmd.copyImageToBuffer(vk::Image(images[1]),vk::ImageLayout::eGeneral,staging,region,d);
        barrier(cmd,vk::PipelineStageFlagBits2::eTransfer,vk::AccessFlagBits2::eTransferWrite,
            vk::PipelineStageFlagBits2::eHost,vk::AccessFlagBits2::eHostRead);
        scheduler.Finish();
        const auto* result=static_cast<u16*>(ai.pMappedData);
        return std::array<u16,2>{result[0],result[1]};
    };
    const auto run=[&](const char* label,float depth,float translation,float rotation,
                       float object_depth,u32 mode,float expected,bool jitter=false) {
        for (const bool packed : {true,false}) {
            const auto result=dispatch(depth,translation,rotation,object_depth,mode,jitter,packed,{2.f,0.f});
            const float x=MotionHalf::Unpack(result[0]),y=MotionHalf::Unpack(result[1]);
            assert(std::abs(x-expected)<0.002f);
            assert(std::abs(y)<0.001f);
            std::printf("Camera motion: %s PASS (%.5f, %s)\n",label,x,packed ? "packed" : "wide");
        }
    };
    constexpr float distant=0.999995f;
    run("distant geometry moves",distant,1000,0,0,0,4.5f*1000*(1-distant)/0.05f);
    run("sky rotates",1,0,0.1f,0,0,0.45f);
    run("sky ignores translation",1,1000,0,0,0,0);
    run("static camera cancels jitter",distant,0,0,0,0,0,true);
    run("matching object vector",distant,0,0,distant,1,2);
    run("stale distant object vector",distant,0,0,0.9999f,1,0);
    run("cleared pixel has no object vector",distant,0,0,Shader::MotionVectors::DepthCleared,1,0);
    run("pixel without history has none",distant,0,0,Shader::MotionVectors::DepthNoHistory,1,0);
    // Far away the depths of two surfaces differ by a few float steps: all 32 bits must survive.
    {
        const float covered=std::bit_cast<float>(std::bit_cast<u32>(distant)-8);
        run("a surface 8 depth steps behind",distant,0,0,covered,1,0);
    }
    // The upscaler's image is RG16F with either format: the same half float comes out (one step
    // apart at most, where the driver rounds an image store and this test's packing differently).
    int worst_steps=0;
    float worst_pixels=0;
    for (const float v : {0.f,1e-5f,0.0123f,-0.0371f,0.33337f,-1.2347f,7.77731f,-63.0177f,511.773f,
                          -1919.63f,3839.29f,-15359.7f,60000.7f}) {
        const std::array<float,2> vector{v,-v*0.7071f};
        const auto narrow=dispatch(distant,0,0,distant,1,false,true,vector);
        const auto wide=dispatch(distant,0,0,distant,1,false,false,vector);
        for (u32 c=0;c<2;++c) {
            worst_steps=std::max(worst_steps,std::abs(int(narrow[c]&0x7fff)-int(wide[c]&0x7fff)));
            worst_pixels=std::max(worst_pixels,std::abs(MotionHalf::Unpack(narrow[c])-MotionHalf::Unpack(wide[c])));
        }
    }
    std::printf("Camera motion: packed against wide, largest difference %d half float steps, %.4f pixels\n",
                worst_steps,worst_pixels);
    assert(worst_steps<=1);
    vmaDestroyBuffer(instance.GetAllocator(),staging,allocation);
}
