#pragma once
#include <vulkan/vulkan.h>
#ifdef __cplusplus
extern "C" {
#endif
/* One instance per owning presenter. No SDL calls on the rendering thread. */
void *fl_menu_vk_create(VkPhysicalDevice physical, VkDevice device);
/* Device idle before destroying views or the menu. */
void fl_menu_vk_forget_views(void *menu);
void fl_menu_vk_destroy(void *menu);
/* Caller has waited for this frame slot's fence. Image is COLOR_ATTACHMENT_OPTIMAL
 * on entry/exit. Slots are 0/1; this records a separate load/blend render pass. */
void fl_menu_vk_record(void *menu, VkCommandBuffer cmd, VkImageView target,
                       VkFormat format, VkExtent2D extent, unsigned slot);
#ifdef __cplusplus
}
#endif
