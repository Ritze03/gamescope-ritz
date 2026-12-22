// The Vulkan side of client.c (included by it): a swapchain on the SDL window, the picture made
// of vkCmdClearAttachments rectangles, present mode IMMEDIATE (FIFO with vsync). Logs the mode
// and every VkLayer library mapped into the process, so a run shows which WSI layer it went
// through.
#include <SDL2/SDL_vulkan.h>
#include <vulkan/vulkan.h>

#define VK_MAX_IMAGES 8
#define VKC(x) do { VkResult r_ = (x); if (r_ < 0) { fprintf(stderr, "client: %s: %d\n", #x, r_); exit(1); } } while (0)

static VkInstance vk_inst;
static VkSurfaceKHR vk_surf;
static VkPhysicalDevice vk_phys;
static VkDevice vk_dev;
static VkQueue vk_queue;
static VkSwapchainKHR vk_chain;
static VkImage vk_img[VK_MAX_IMAGES];
static VkImageView vk_view[VK_MAX_IMAGES];
static VkSemaphore vk_done[VK_MAX_IMAGES], vk_got;
static VkCommandPool vk_pool;
static VkCommandBuffer vk_cmd;
static VkFence vk_fence;
static uint32_t vk_index, vk_images;
static VkPresentModeKHR vk_mode;
static VkFormat vk_format;

static void vk_layers_loaded(void)
{
	FILE *f = fopen("/proc/self/maps", "r");
	char line[1024], last[1024] = "";
	while (f && fgets(line, sizeof(line), f)) {
		const char *path = strchr(line, '/');
		if (path && strstr(path, "VkLayer") && strcmp(path, last)) {
			fprintf(out, "LAYER %s", path);
			snprintf(last, sizeof(last), "%s", path);
		}
	}
	if (f)
		fclose(f);
}

static void vk_swapchain(SDL_Window *win)
{
	vkDeviceWaitIdle(vk_dev);
	for (uint32_t i = 0; i < vk_images; i++)
		vkDestroyImageView(vk_dev, vk_view[i], NULL);
	VkSurfaceCapabilitiesKHR caps;
	VKC(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(vk_phys, vk_surf, &caps));
	VkExtent2D size = caps.currentExtent;
	if (size.width == 0xffffffff) {
		int dw, dh;
		SDL_Vulkan_GetDrawableSize(win, &dw, &dh);
		size = (VkExtent2D){ dw, dh };
	}
	w = size.width;
	h = size.height;
	const VkSwapchainKHR old = vk_chain;
	const VkSwapchainCreateInfoKHR ci = {
		.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, .surface = vk_surf,
		.minImageCount = caps.minImageCount < 3 ? 3 : caps.minImageCount, .imageFormat = vk_format,
		.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR, .imageExtent = size, .imageArrayLayers = 1,
		.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, .preTransform = caps.currentTransform,
		.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, .presentMode = vk_mode, .clipped = VK_TRUE,
		.oldSwapchain = old,
	};
	VKC(vkCreateSwapchainKHR(vk_dev, &ci, NULL, &vk_chain));
	vkDestroySwapchainKHR(vk_dev, old, NULL);
	vk_images = VK_MAX_IMAGES;
	VKC(vkGetSwapchainImagesKHR(vk_dev, vk_chain, &vk_images, vk_img));
	for (uint32_t i = 0; i < vk_images; i++) {
		const VkImageViewCreateInfo v = {
			.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = vk_img[i],
			.viewType = VK_IMAGE_VIEW_TYPE_2D, .format = vk_format,
			.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
		};
		VKC(vkCreateImageView(vk_dev, &v, NULL, &vk_view[i]));
		if (!vk_done[i])
			VKC(vkCreateSemaphore(vk_dev, &(VkSemaphoreCreateInfo){ .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO }, NULL, &vk_done[i]));
	}
}

static void vk_init(SDL_Window *win, int vsync)
{
	const char *ext[16];
	unsigned n = 16;
	if (!SDL_Vulkan_GetInstanceExtensions(win, &n, ext)) {
		fprintf(stderr, "client: %s\n", SDL_GetError());
		exit(1);
	}
	const VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "latency-bench",
		.apiVersion = VK_API_VERSION_1_3 };
	VKC(vkCreateInstance(&(VkInstanceCreateInfo){ .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
		.pApplicationInfo = &app, .enabledExtensionCount = n, .ppEnabledExtensionNames = ext }, NULL, &vk_inst));
	if (!SDL_Vulkan_CreateSurface(win, vk_inst, &vk_surf)) {
		fprintf(stderr, "client: %s\n", SDL_GetError());
		exit(1);
	}
	uint32_t count_ = 1;
	VKC(vkEnumeratePhysicalDevices(vk_inst, &count_, &vk_phys));
	const float prio = 1;
	const char *dext[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
	VkPhysicalDeviceDynamicRenderingFeatures dyn = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES, .dynamicRendering = VK_TRUE };
	const VkDeviceQueueCreateInfo q = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1,
		.pQueuePriorities = &prio };
	VKC(vkCreateDevice(vk_phys, &(VkDeviceCreateInfo){ .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &dyn,
		.queueCreateInfoCount = 1, .pQueueCreateInfos = &q, .enabledExtensionCount = 1,
		.ppEnabledExtensionNames = dext }, NULL, &vk_dev));
	vkGetDeviceQueue(vk_dev, 0, 0, &vk_queue);
	VkSurfaceFormatKHR formats[64];
	uint32_t nf = 64;
	VKC(vkGetPhysicalDeviceSurfaceFormatsKHR(vk_phys, vk_surf, &nf, formats));
	vk_format = formats[0].format;
	for (uint32_t i = 0; i < nf; i++)
		if (formats[i].format == VK_FORMAT_B8G8R8A8_UNORM)
			vk_format = formats[i].format;
	VkPresentModeKHR modes[16];
	uint32_t nm = 16;
	VKC(vkGetPhysicalDeviceSurfacePresentModesKHR(vk_phys, vk_surf, &nm, modes));
	vk_mode = VK_PRESENT_MODE_FIFO_KHR;
	// Without vsync: IMMEDIATE, else MAILBOX (gamescope counts both as asking for async flips).
	for (int want = 0; !vsync && want < 2 && vk_mode == VK_PRESENT_MODE_FIFO_KHR; want++)
		for (uint32_t i = 0; i < nm; i++)
			if (modes[i] == (want ? VK_PRESENT_MODE_MAILBOX_KHR : VK_PRESENT_MODE_IMMEDIATE_KHR))
				vk_mode = modes[i];
	for (uint32_t i = 0; i < nm; i++)
		fprintf(out, "MODE %d\n", modes[i]);
	VKC(vkCreateCommandPool(vk_dev, &(VkCommandPoolCreateInfo){ .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
		.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT }, NULL, &vk_pool));
	VKC(vkAllocateCommandBuffers(vk_dev, &(VkCommandBufferAllocateInfo){ .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
		.commandPool = vk_pool, .commandBufferCount = 1 }, &vk_cmd));
	VKC(vkCreateFence(vk_dev, &(VkFenceCreateInfo){ .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
		.flags = VK_FENCE_CREATE_SIGNALED_BIT }, NULL, &vk_fence));
	VKC(vkCreateSemaphore(vk_dev, &(VkSemaphoreCreateInfo){ .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO }, NULL, &vk_got));
	vk_swapchain(win);
	VkPhysicalDeviceProperties props;
	vkGetPhysicalDeviceProperties(vk_phys, &props);
	fprintf(out, "GPU %s / %s\n", props.deviceName, SDL_GetCurrentVideoDriver());
	fprintf(out, "PRESENT %s\n", vk_mode == VK_PRESENT_MODE_IMMEDIATE_KHR ? "immediate"
		: vk_mode == VK_PRESENT_MODE_MAILBOX_KHR ? "mailbox" : "fifo");
	vk_layers_loaded();
}

static void vk_barrier(VkImageLayout from, VkImageLayout to)
{
	const VkImageMemoryBarrier b = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .image = vk_img[vk_index], .oldLayout = from, .newLayout = to,
		.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
		.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
	};
	vkCmdPipelineBarrier(vk_cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
		VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}

static void vk_begin(SDL_Window *win)
{
	VKC(vkWaitForFences(vk_dev, 1, &vk_fence, VK_TRUE, UINT64_MAX));
	for (;;) {
		const VkResult r = vkAcquireNextImageKHR(vk_dev, vk_chain, UINT64_MAX, vk_got, VK_NULL_HANDLE, &vk_index);
		if (r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR)
			break;
		if (r != VK_ERROR_OUT_OF_DATE_KHR)
			VKC(r);
		vk_swapchain(win);
	}
	VKC(vkResetFences(vk_dev, 1, &vk_fence));
	VKC(vkBeginCommandBuffer(vk_cmd, &(VkCommandBufferBeginInfo){ .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO }));
	vk_barrier(VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
	const VkRenderingAttachmentInfo att = {
		.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = vk_view[vk_index],
		.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
		.storeOp = VK_ATTACHMENT_STORE_OP_STORE,
	};
	vkCmdBeginRendering(vk_cmd, &(VkRenderingInfo){ .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
		.renderArea = { { 0, 0 }, { w, h } }, .layerCount = 1, .colorAttachmentCount = 1, .pColorAttachments = &att });
}

static void vk_rect(double x0, double y0, double x1, double y1, float r, float g, float b)
{
	const int left = (int)(x0 * w), top = (int)(y0 * h);
	int right = left + (int)ceil((x1 - x0) * w), bottom = top + (int)ceil((y1 - y0) * h);
	right = right > w ? w : right;
	bottom = bottom > h ? h : bottom;
	if (right <= left || bottom <= top)
		return;
	const VkClearAttachment c = { .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .clearValue.color.float32 = { r, g, b, 1 } };
	const VkClearRect area = { .rect = { { left, top }, { right - left, bottom - top } }, .layerCount = 1 };
	vkCmdClearAttachments(vk_cmd, 1, &c, 1, &area);
}

static void vk_end(SDL_Window *win)
{
	vkCmdEndRendering(vk_cmd);
	vk_barrier(VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
	VKC(vkEndCommandBuffer(vk_cmd));
	const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
	VKC(vkQueueSubmit(vk_queue, 1, &(VkSubmitInfo){ .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .waitSemaphoreCount = 1,
		.pWaitSemaphores = &vk_got, .pWaitDstStageMask = &stage, .commandBufferCount = 1, .pCommandBuffers = &vk_cmd,
		.signalSemaphoreCount = 1, .pSignalSemaphores = &vk_done[vk_index] }, vk_fence));
	const VkResult r = vkQueuePresentKHR(vk_queue, &(VkPresentInfoKHR){ .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
		.waitSemaphoreCount = 1, .pWaitSemaphores = &vk_done[vk_index], .swapchainCount = 1, .pSwapchains = &vk_chain,
		.pImageIndices = &vk_index });
	if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR)
		vk_swapchain(win);
	else
		VKC(r);
}
