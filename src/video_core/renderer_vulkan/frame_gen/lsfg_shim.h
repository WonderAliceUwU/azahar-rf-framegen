// SPDX-License-Identifier: GPL-3.0-or-later

// What lsfg_chain.c (Peanuts Native's C port of Eden's LSFG passes) takes from its host: a table
// of Vulkan entry points (vk), the device (V), logging and three helpers. Here they are filled
// from Azahar's device by lsfg_shim_init (vk_frame_gen.cpp). The names vk and V exist only in C:
// in C++ vk is vulkan.hpp's namespace, so the C++ side sees lsfg_shim_init alone.
#pragma once

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <stdint.h>
#include <vulkan/vulkan.h>

#ifdef __cplusplus
extern "C" {
#endif

/// 0 on success. ub_align: minUniformBufferOffsetAlignment
int lsfg_shim_init(PFN_vkGetInstanceProcAddr gipa, VkInstance instance, VkPhysicalDevice pd,
                   VkDevice dev, VkQueue queue, uint32_t queue_family, VkDeviceSize ub_align);

/// The passes' UI threshold (0..1, LSFG's own 0.5), taken by chains made after it is set
extern float lsfg_ui_threshold;

#ifdef __cplusplus
}
#else

#include <pthread.h>

#define LSFG_VK_FNS(X)                                                                             \
    X(vkGetDeviceProcAddr) X(vkAllocateCommandBuffers) X(vkAllocateDescriptorSets)                 \
    X(vkAllocateMemory) X(vkBeginCommandBuffer) X(vkBindBufferMemory) X(vkBindImageMemory)         \
    X(vkCmdBindDescriptorSets) X(vkCmdBindPipeline) X(vkCmdDispatch) X(vkCmdPipelineBarrier)       \
    X(vkCreateBuffer) X(vkCreateCommandPool) X(vkCreateComputePipelines)                           \
    X(vkCreateDescriptorPool) X(vkCreateDescriptorSetLayout) X(vkCreateImage)                      \
    X(vkCreateImageView) X(vkCreatePipelineLayout) X(vkCreateSampler) X(vkCreateShaderModule)      \
    X(vkDestroyBuffer) X(vkDestroyImage) X(vkDestroyImageView) X(vkDestroySampler)                 \
    X(vkDestroyShaderModule) X(vkEndCommandBuffer) X(vkFreeMemory)                                 \
    X(vkGetBufferMemoryRequirements) X(vkGetImageMemoryRequirements) X(vkMapMemory)                \
    X(vkQueueSubmit) X(vkQueueWaitIdle) X(vkUpdateDescriptorSets)

#define VKA_DECL(f) PFN_##f f;
typedef struct {
    LSFG_VK_FNS(VKA_DECL)
} lsfg_vk_table;
typedef struct {
    VkPhysicalDevice pd;
    VkDevice dev;
    VkQueue q;
    uint32_t qf;
    pthread_mutex_t qmu;
    VkDeviceSize ub_align;
    VkPhysicalDeviceMemoryProperties mp;
} lsfg_device;

#define vk lsfg_vk
#define V lsfg_V
extern lsfg_vk_table lsfg_vk;
extern lsfg_device lsfg_V;

void lsfg_log(int red, const char* fmt, ...);
#define VLOG(...) lsfg_log(0, __VA_ARGS__)
#define VRED(...) lsfg_log(1, __VA_ARGS__)

/// The first memory type in bits with all of want and none of avoid, else UINT32_MAX
uint32_t vka_mem_type(uint32_t bits, VkMemoryPropertyFlags want, VkMemoryPropertyFlags avoid);
void vka_img_barrier(VkCommandBuffer cb, VkImage img, VkImageAspectFlags aspect, VkImageLayout from,
                     VkImageLayout to);
/// 1 once the queue is idle
int vka_queue_idle(void);

#endif
