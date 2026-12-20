// SPDX-License-Identifier: GPL-3.0-or-later

#include "lsfg_shim.h"
#include <stdarg.h>
#include <stdio.h>
#ifdef __ANDROID__
#include <android/log.h>
#endif

lsfg_vk_table lsfg_vk;
float lsfg_ui_threshold = 0.5f;
lsfg_device lsfg_V = {.qmu = PTHREAD_MUTEX_INITIALIZER};

void lsfg_log(int red, const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
#ifdef __ANDROID__
    __android_log_print(red ? ANDROID_LOG_ERROR : ANDROID_LOG_INFO, "AzaharLSFG", "%s", buf);
#else
    fprintf(stderr, "[lsfg] %s\n", buf);
#endif
}

int lsfg_shim_init(PFN_vkGetInstanceProcAddr gipa, VkInstance instance, VkPhysicalDevice pd,
                   VkDevice dev, VkQueue queue, uint32_t queue_family, VkDeviceSize ub_align) {
    PFN_vkGetPhysicalDeviceMemoryProperties gmp =
        (PFN_vkGetPhysicalDeviceMemoryProperties)gipa(instance, "vkGetPhysicalDeviceMemoryProperties");
    vk.vkGetDeviceProcAddr = (PFN_vkGetDeviceProcAddr)gipa(instance, "vkGetDeviceProcAddr");
    if (!gmp || !vk.vkGetDeviceProcAddr) {
        VRED("lsfg: no vkGetDeviceProcAddr");
        return -1;
    }
#define LOAD(f)                                                                                    \
    if (!vk.f && !(vk.f = (PFN_##f)vk.vkGetDeviceProcAddr(dev, #f))) {                             \
        VRED("lsfg: no %s", #f);                                                                   \
        return -1;                                                                                 \
    }
    LSFG_VK_FNS(LOAD)
#undef LOAD
    V.pd = pd;
    V.dev = dev;
    V.q = queue;
    V.qf = queue_family;
    V.ub_align = ub_align;
    gmp(pd, &V.mp);
    return 0;
}

uint32_t vka_mem_type(uint32_t bits, VkMemoryPropertyFlags want, VkMemoryPropertyFlags avoid) {
    for (uint32_t i = 0; i < V.mp.memoryTypeCount; i++) {
        const VkMemoryPropertyFlags f = V.mp.memoryTypes[i].propertyFlags;
        if ((bits & (1u << i)) && (f & want) == want && !(f & avoid)) {
            return i;
        }
    }
    return UINT32_MAX;
}

void vka_img_barrier(VkCommandBuffer cb, VkImage img, VkImageAspectFlags aspect, VkImageLayout from,
                     VkImageLayout to) {
    VkImageMemoryBarrier b = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
        .oldLayout = from,
        .newLayout = to,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = img,
        .subresourceRange = {aspect, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS},
    };
    vk.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                            VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}

int vka_queue_idle(void) {
    pthread_mutex_lock(&V.qmu);
    const VkResult r = vk.vkQueueWaitIdle(V.q);
    pthread_mutex_unlock(&V.qmu);
    return r == VK_SUCCESS;
}
