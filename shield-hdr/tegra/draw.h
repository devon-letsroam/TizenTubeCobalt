// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once
#include <vulkan/vulkan.h>
#include <cstdint>
#include <vector>

// One full-screen triangle, with no vertex buffers, blending or depth.
// The caller transitions the target and handles surface acquisition.
class PQDraw {
    struct Target { VkImageView view; VkFramebuffer fb; };
    std::vector<Target> targets;
    VkDevice dev{};
    VkPipelineLayout layout{};
    VkPipeline pipeline{};
    VkRenderPass pass{};
    VkExtent2D extent{};
    static constexpr uint32_t vertex[] =
#include "triangle.inc"
    ;
    static constexpr uint32_t fragment[] =
#include "pq.inc"
    ;
public:
    PQDraw()=default;
    PQDraw(const PQDraw&)=delete;
    PQDraw& operator=(const PQDraw&)=delete;
    ~PQDraw(){close();}

    VkResult open(VkDevice device,VkPipelineLayout pl,uint32_t w,uint32_t h) {
        if (dev || !device || !pl || !w || !h) return VK_ERROR_INITIALIZATION_FAILED;
        dev=device;
        layout=pl;
        extent={w,h};
        VkAttachmentDescription color{};
        color.format=VK_FORMAT_A2B10G10R10_UNORM_PACK32;
        color.samples=VK_SAMPLE_COUNT_1_BIT;
        color.loadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        color.storeOp=VK_ATTACHMENT_STORE_OP_STORE;
        color.stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        color.stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;
        color.initialLayout=color.finalLayout=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        VkAttachmentReference ref{0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription sub{};
        sub.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS;
        sub.colorAttachmentCount=1;
        sub.pColorAttachments=&ref;
        VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        rp.attachmentCount=rp.subpassCount=1;
        rp.pAttachments=&color;
        rp.pSubpasses=&sub;
        VkResult result=vkCreateRenderPass(dev,&rp,nullptr,&pass);
        if (result!=VK_SUCCESS) return result;
        VkPipelineShaderStageCreateInfo stages[2]{};
        for(int i=0;i<2;i++) {
            auto& stage=stages[i];
            stage.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            stage.stage=i==0 ? VK_SHADER_STAGE_VERTEX_BIT:VK_SHADER_STAGE_FRAGMENT_BIT;
            stage.pName="main";
            VkShaderModuleCreateInfo sm{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
            sm.pCode=i==0 ? vertex:fragment;
            sm.codeSize=i==0 ? sizeof(vertex):sizeof(fragment);
            result=vkCreateShaderModule(dev,&sm,nullptr,&stage.module);
            if(result!=VK_SUCCESS) {
                if(i) vkDestroyShaderModule(dev,stages[0].module,nullptr);
                return result;
            }
        }
        // VP9 storage is padded to whole 8x8 blocks. Only the scale uses
        // that size. Clamp interpolation to the last visible chroma center.
        const uint32_t pitch=(w+7u)&~7u, rows=(h+7u)&~7u;
        const VkSpecializationMapEntry entries[]={{0,0,4},{1,4,4},{2,8,4},{3,12,4}};
        struct Sampling { float dx,dy,lastX,lastY; };
        static_assert(sizeof(Sampling)==16);
        // An odd last pixel still blends its two neighbors in a 3:1 ratio.
        const Sampling sampling={0.5f/(pitch+16),1.0f/(3*rows),float((w-1u)|1u),float((h-1u)|1u)};
        const VkSpecializationInfo info{4,entries,sizeof(sampling),&sampling};
        stages[1].pSpecializationInfo=&info;
        VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        ia.topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkViewport viewport{0,0,float(w),float(h),0,1};
        VkRect2D scissor{{0,0},extent};
        VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        vp.viewportCount=vp.scissorCount=1;
        vp.pViewports=&viewport;
        vp.pScissors=&scissor;
        VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        raster.polygonMode=VK_POLYGON_MODE_FILL;
        raster.cullMode=VK_CULL_MODE_NONE;
        raster.frontFace=VK_FRONT_FACE_COUNTER_CLOCKWISE;
        raster.lineWidth=1.0f;
        VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        ms.rasterizationSamples=VK_SAMPLE_COUNT_1_BIT;
        VkPipelineColorBlendAttachmentState blend{};
        blend.colorWriteMask=VK_COLOR_COMPONENT_R_BIT|VK_COLOR_COMPONENT_G_BIT|
                             VK_COLOR_COMPONENT_B_BIT|VK_COLOR_COMPONENT_A_BIT;
        VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        cb.attachmentCount=1;
        cb.pAttachments=&blend;
        VkGraphicsPipelineCreateInfo pi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pi.stageCount=2;
        pi.pStages=stages;
        pi.pVertexInputState=&vi;
        pi.pInputAssemblyState=&ia;
        pi.pViewportState=&vp;
        pi.pRasterizationState=&raster;
        pi.pMultisampleState=&ms;
        pi.pColorBlendState=&cb;
        pi.layout=layout;
        pi.renderPass=pass;
        result=vkCreateGraphicsPipelines(dev,VK_NULL_HANDLE,1,&pi,nullptr,&pipeline);
        for(auto& stage:stages) vkDestroyShaderModule(dev,stage.module,nullptr);
        return result;
    }

    VkResult record(VkCommandBuffer cmd,VkDescriptorSet set,VkImageView view,bool deferReuse=false) {
        VkFramebuffer fb{};
        for (auto v:targets) if(v.view==view){fb=v.fb;break;}
        if (!fb) {
            targets.push_back({view,VK_NULL_HANDLE});
            VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
            fi.renderPass=pass;
            fi.attachmentCount=1;
            fi.pAttachments=&view;
            fi.width=extent.width;
            fi.height=extent.height;
            fi.layers=1;
            VkResult result=vkCreateFramebuffer(dev,&fi,nullptr,&fb);
            if (result!=VK_SUCCESS) {targets.pop_back();return result;}
            targets.back().fb=fb;
        }
        // Consume compute reconstruction and release the picture for reuse
        // after the fragment reads. Both commands run on the decoder queue.
        VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        ready.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;
        ready.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,0,1,&ready,0,nullptr,0,nullptr);
        VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        begin.renderPass=pass;
        begin.framebuffer=fb;
        begin.renderArea={{0,0},extent};
        vkCmdBeginRenderPass(cmd,&begin,VK_SUBPASS_CONTENTS_INLINE);
        if (!set) {
            // One opaque black PQ buffer. No source picture is sampled.
            VkClearAttachment color{};
            color.aspectMask=VK_IMAGE_ASPECT_COLOR_BIT;
            color.clearValue.color.float32[3]=1.f;
            VkClearRect region{begin.renderArea,0,1};
            vkCmdClearAttachments(cmd,1,&color,1,&region);
        } else {
            vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline);
            vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,layout,0,1,&set,0,nullptr);
            vkCmdDraw(cmd,3,1,0,0);
        }
        vkCmdEndRenderPass(cmd);
        // A buffered decoder defers this execution dependency until
        // the first overwrite of a picture sampled by a queued draw.
        if (!deferReuse)
            vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,0,0,nullptr,0,nullptr,0,nullptr);
        return VK_SUCCESS;
    }
    void close() {
        if(!dev) return;
        for(auto target:targets) vkDestroyFramebuffer(dev,target.fb,nullptr);
        targets.clear();
        vkDestroyPipeline(dev,pipeline,nullptr);
        vkDestroyRenderPass(dev,pass,nullptr);
        pipeline={};pass={};dev={};
    }
};
