// imgui-app - Copyright (C) 2026 Thomas Gourgnier - SPDX-License-Identifier: MIT

// imgui-app - Vulkan backend: instance, device, one swapchain per window, drawing of ImGui, textures, off-screen targets.
// The Vulkan library is loaded at run time (volk): where it is missing, make_vulkan_backend() still builds and init_window() fails,
// and run() falls back to OpenGL. Windows, Linux and macOS (MoltenVK, through the portability extensions).

#include "backend.h"

#ifndef IMGUI_APP_HAS_VULKAN

namespace imgui_app
{
	std::unique_ptr<Backend> make_vulkan_backend() { return nullptr; }
}

#else

#ifndef IMGUI_IMPL_VULKAN_USE_VOLK
#define IMGUI_IMPL_VULKAN_USE_VOLK
#endif
#include <volk.h>
#include <GLFW/glfw3.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_vulkan.h>
#include "vk_memory.h"
#include "vk_scene_host.h"
#include "spirv.h"
#include <cstring>
#include <filesystem>
#include <fstream>
#include "spirv.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace imgui_app
{
	namespace
	{
		constexpr int frames_in_flight = 2;

		using Buffer = vk::Buffer;

		// A picture in video memory, with its view and, when ImGui draws it, its descriptor
		struct Image
		{
			VkImage image = VK_NULL_HANDLE;
			VmaAllocation allocation = nullptr;
			VkImageView view = VK_NULL_HANDLE;
			VkDescriptorSet set = VK_NULL_HANDLE;
			VkFormat format = VK_FORMAT_UNDEFINED;
			int width = 0, height = 0;
			uint32_t levels = 1;
			Buffer staging;							// kept for the textures that are updated often
			bool keep_staging = false;
		};

		struct Frame
		{
			VkCommandPool pool = VK_NULL_HANDLE;
			VkCommandBuffer command = VK_NULL_HANDLE;
			VkFence fence = VK_NULL_HANDLE;
			VkSemaphore acquired = VK_NULL_HANDLE;
			uint64_t serial = 0;						// number of the last submit of the frame, see completed()
		};

		// One picture drawn off screen, or one computation: its commands, its textures or buffers, and the fence which tells when it is finished
		struct Pass
		{
			VkCommandBuffer command = VK_NULL_HANDLE;
			VkFence fence = VK_NULL_HANDLE;
			VkDescriptorPool pool = VK_NULL_HANDLE;
			VkDescriptorSet set = VK_NULL_HANDLE;		// of a picture
			VkDescriptorSet storage_set = VK_NULL_HANDLE;	// of a computation
			Buffer light;								// of a picture of meshes: the values of its Shadow
			uint64_t serial = 0;						// number of its submit; 0: free, see completed()
			VkQueryPool times = VK_NULL_HANDLE;			// when it began and ended, for `spent`
			std::shared_ptr<float> spent;				// milliseconds of the picture, for its target
		};
		constexpr size_t passes_in_flight = 32;			// past this number, the oldest one is waited for

		// What one window owns
		struct Surface
		{
			GLFWwindow* window = nullptr;
			VkSurfaceKHR surface = VK_NULL_HANDLE;
			VkSwapchainKHR swapchain = VK_NULL_HANDLE;
			VkRenderPass pass = VK_NULL_HANDLE;
			VkRenderPass pass_load = VK_NULL_HANDLE;	// the same, which keeps what the scene drew
			bool scene_drawn = false, readable = false;	// the last frame has a scene; the images of the swapchain can be copied
			VkExtent2D extent{};
			int asked_w = 0, asked_h = 0;			// the size of the window the swapchain was made for
			std::vector<VkImage> images;
			std::vector<VkImageView> views;
			std::vector<VkFramebuffer> framebuffers;
			std::vector<VkSemaphore> rendered;		// one per image: signalled when the image is drawn
			Frame frames[frames_in_flight];
			int frame = 0;
			uint32_t image = 0;
			bool drawn = false, rebuild = false, vsync = true;
			ImDrawData* last_data = nullptr;		// for the screenshots
			float last_clear[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
			ImGuiContext* context = nullptr;
		};

		void check_result(VkResult result)
		{
			if (result < 0)
				std::fprintf(stderr, "imgui-app: Vulkan error %d\n", (int)result);
		}

		struct VulkanBackend;
		class VkTarget;
	}

	namespace
	{
		struct VulkanBackend : Backend, vk::SceneHost
		{
			const char* name() const override { return "Vulkan"; }
			std::string device_name() const override { return _device_name; }

			void window_hints() override { glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API); }

			GLFWwindow* create_window(int width, int height, const char* title, GLFWwindow*) override
			{
				glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
				GLFWwindow* window = glfwCreateWindow(width, height, title, nullptr, nullptr);
				glfwWindowHint(GLFW_VISIBLE, GLFW_TRUE);
				return window;
			}

			void note(const std::string& message) { if (log) log(message); }

			// "Card (driver, version)": the name of the card with what identifies the driver, for the About window and the bug reports
			static std::string describe(VkPhysicalDevice card, const VkPhysicalDeviceProperties& properties)
			{
				std::string driver;
				// the name of the driver is a Vulkan 1.2 feature of the device
				if (properties.apiVersion >= VK_API_VERSION_1_2 && vkGetPhysicalDeviceProperties2)
				{
					VkPhysicalDeviceDriverProperties driver_properties{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES };
					VkPhysicalDeviceProperties2 all{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2 };
					all.pNext = &driver_properties;
					vkGetPhysicalDeviceProperties2(card, &all);
					driver = driver_properties.driverName;
					if (driver_properties.driverInfo[0])
						driver += std::string(" ") + driver_properties.driverInfo;
				}
				if (driver.empty())
				{
					const uint32_t v = properties.driverVersion;
					char text[48];
					if (properties.vendorID == 0x10DE)			// NVIDIA packs 10 + 8 + 8 + 6 bits
						std::snprintf(text, sizeof text, "%u.%u.%u.%u", v >> 22, (v >> 14) & 0xFF, (v >> 6) & 0xFF, v & 0x3F);
					else
						std::snprintf(text, sizeof text, "%u.%u.%u", VK_API_VERSION_MAJOR(v), VK_API_VERSION_MINOR(v), VK_API_VERSION_PATCH(v));
					driver = std::string("driver ") + text;
				}
				return std::string(properties.deviceName) + " (" + driver + ")";
			}

			// ---- Instance and device ----

			bool create_device()
			{
				// on laptops with two cards, this layer of the AMD driver hides one of them; the choice is made here instead.
				// A value already set in the environment is kept.
				const char* const hide = "DISABLE_LAYER_AMD_SWITCHABLE_GRAPHICS_1";
				if (!std::getenv(hide))
#ifdef _WIN32
					_putenv_s(hide, "1");
#else
					setenv(hide, "1", 0);
#endif
				if (volkInitialize() != VK_SUCCESS)
				{
					note("Vulkan: the library is not installed");
					return false;
				}
				if (!glfwVulkanSupported())
				{
					note("Vulkan: no driver for the windows of this system");
					return false;
				}
				uint32_t count = 0;
				const char** required = glfwGetRequiredInstanceExtensions(&count);
				std::vector<const char*> extensions(required, required + count);

				uint32_t available_count = 0;
				vkEnumerateInstanceExtensionProperties(nullptr, &available_count, nullptr);
				std::vector<VkExtensionProperties> available(available_count);
				vkEnumerateInstanceExtensionProperties(nullptr, &available_count, available.data());
				const auto has = [&](const char* name) {
					for (const VkExtensionProperties& e : available)
						if (!std::strcmp(e.extensionName, name))
							return true;
					return false;
				};
				VkInstanceCreateFlags flags = 0;
				// macOS (MoltenVK) and other portable implementations are only listed when this is asked
				if (has(VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME))
				{
					extensions.push_back(VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
					flags |= VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
					if (has(VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME))
						extensions.push_back(VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME);
				}

				_api_version = volkGetInstanceVersion() >= VK_API_VERSION_1_1 ? VK_API_VERSION_1_1 : VK_API_VERSION_1_0;
				VkApplicationInfo app{ VK_STRUCTURE_TYPE_APPLICATION_INFO };
				app.pApplicationName = "imgui-app";
				app.apiVersion = _api_version;
				VkInstanceCreateInfo info{ VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
				info.flags = flags;
				info.pApplicationInfo = &app;
				info.enabledExtensionCount = (uint32_t)extensions.size();
				info.ppEnabledExtensionNames = extensions.data();
				if (vkCreateInstance(&info, nullptr, &_instance) != VK_SUCCESS)
				{
					note("Vulkan: cannot create the instance");
					return false;
				}
				volkLoadInstance(_instance);

				// the card: one with a queue that draws and shows pictures, and the swapchain; the discrete ones first
				uint32_t n = 0;
				vkEnumeratePhysicalDevices(_instance, &n, nullptr);
				std::vector<VkPhysicalDevice> cards(n);
				vkEnumeratePhysicalDevices(_instance, &n, cards.data());
				int best = -1;
				this->cards.clear();
				bool portability = false;
				for (VkPhysicalDevice card : cards)
				{
					uint32_t q = 0;
					vkGetPhysicalDeviceQueueFamilyProperties(card, &q, nullptr);
					std::vector<VkQueueFamilyProperties> families(q);
					vkGetPhysicalDeviceQueueFamilyProperties(card, &q, families.data());
					uint32_t family = UINT32_MAX;
					for (uint32_t i = 0; i < q; i++)
						if ((families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && (families[i].queueFlags & VK_QUEUE_COMPUTE_BIT) && glfwGetPhysicalDevicePresentationSupport(_instance, card, i))
						{
							family = i;
							break;
						}
					uint32_t e = 0;
					vkEnumerateDeviceExtensionProperties(card, nullptr, &e, nullptr);
					std::vector<VkExtensionProperties> device_extensions(e);
					vkEnumerateDeviceExtensionProperties(card, nullptr, &e, device_extensions.data());
					bool swapchain = false, subset = false;
					for (const VkExtensionProperties& x : device_extensions)
					{
						swapchain |= !std::strcmp(x.extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME);
						subset |= !std::strcmp(x.extensionName, "VK_KHR_portability_subset");
					}
					VkPhysicalDeviceProperties properties;
					vkGetPhysicalDeviceProperties(card, &properties);
					if (family == UINT32_MAX || !swapchain)
					{
						note(std::string("Vulkan: ") + properties.deviceName + (swapchain ? " cannot show windows" : " has no swapchain") + ", left out");
						continue;
					}
					this->cards.push_back(properties.deviceName);
					// the chosen one comes before any other
					const int score = (preferred_card == properties.deviceName ? 10000 : 0) + (properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 1000
						: properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 100 : 10);
					if (score > best)
					{
						best = score;
						_physical = card;
						_family = family;
						_device_name = describe(card, properties);
						portability = subset;
					}
				}
				if (!_physical)
				{
					note("Vulkan: no graphics card that can show windows");
					return false;
				}

				// whether it tells the time, and with how many bits
				uint32_t families = 0;
				vkGetPhysicalDeviceQueueFamilyProperties(_physical, &families, nullptr);
				std::vector<VkQueueFamilyProperties> known(families);
				vkGetPhysicalDeviceQueueFamilyProperties(_physical, &families, known.data());
				VkPhysicalDeviceProperties chosen;
				vkGetPhysicalDeviceProperties(_physical, &chosen);
				const uint32_t bits = known[_family].timestampValidBits;
				_time_unit = bits ? chosen.limits.timestampPeriod : 0.0f;
				_time_mask = bits >= 64 ? ~0ull : (1ull << bits) - 1;

				const float priority = 1.0f;
				VkDeviceQueueCreateInfo queue{ VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
				queue.queueFamilyIndex = _family;
				queue.queueCount = 1;
				queue.pQueuePriorities = &priority;
				std::vector<const char*> device_extensions{ VK_KHR_SWAPCHAIN_EXTENSION_NAME };
				if (portability)
					device_extensions.push_back("VK_KHR_portability_subset");		// required to be enabled when the device lists it
				VkDeviceCreateInfo device{ VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
				device.queueCreateInfoCount = 1;
				device.pQueueCreateInfos = &queue;
				device.enabledExtensionCount = (uint32_t)device_extensions.size();
				device.ppEnabledExtensionNames = device_extensions.data();
				// a shader which reads or writes past the end of a buffer touches nothing else; every card can do it
				VkPhysicalDeviceFeatures features{};
				features.robustBufferAccess = VK_TRUE;
				device.pEnabledFeatures = &features;
				if (vkCreateDevice(_physical, &device, nullptr, &_device) != VK_SUCCESS)
				{
					note("Vulkan: cannot create the device");
					return false;
				}
				volkLoadDevice(_device);
				vkGetDeviceQueue(_device, _family, 0, &_queue);
				VkFormatProperties depths{};
				vkGetPhysicalDeviceFormatProperties(_physical, VK_FORMAT_D32_SFLOAT, &depths);
				depth_format = depths.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT ? VK_FORMAT_D32_SFLOAT : VK_FORMAT_D16_UNORM;
				_mesh_samples = ~0u;
				for (const auto& [format, usage] : { std::pair{ VK_FORMAT_B8G8R8A8_UNORM, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT },
					std::pair{ VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT }, std::pair{ depth_format, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT } })
				{
					VkImageFormatProperties image{};
					const bool known = vkGetPhysicalDeviceImageFormatProperties(_physical, format, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL, usage, 0, &image) == VK_SUCCESS;
					_mesh_samples &= known ? image.sampleCounts : VK_SAMPLE_COUNT_1_BIT;
				}
				if (!_vma.create(_instance, _physical, _device, _api_version))
				{
					note("Vulkan: cannot start the memory allocator");
					return false;
				}

				VkCommandPoolCreateInfo pool{ VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
				pool.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
				pool.queueFamilyIndex = _family;
				vkCreateCommandPool(_device, &pool, nullptr, &_once_pool);

				VkSamplerCreateInfo sampler{ VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
				sampler.magFilter = sampler.minFilter = VK_FILTER_LINEAR;
				sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
				sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
				sampler.maxLod = VK_LOD_CLAMP_NONE;
				sampler.borderColor = VK_BORDER_COLOR_INT_OPAQUE_BLACK;
				vkCreateSampler(_device, &sampler, nullptr, &_sampler);
				sampler.addressModeU = sampler.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
				vkCreateSampler(_device, &sampler, nullptr, &_round_sampler);

				// the textures of the shaders: the same layout for all of them
				VkDescriptorSetLayoutBinding bindings[render::shader_images + 2]{};
				for (int i = 0; i < render::shader_images; i++)
					bindings[i] = { (uint32_t)i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr };
				// for the meshes: the picture of the light, and how to go there
				bindings[light_map] = { light_map, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr };
				bindings[light_values] = { light_values, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr };
				VkDescriptorSetLayoutCreateInfo set_layout{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
				set_layout.bindingCount = render::shader_images + 2;
				set_layout.pBindings = bindings;
				// and the buffers of the compute shaders
				VkDescriptorSetLayoutBinding storages[render::compute_buffers]{};
				for (int i = 0; i < render::compute_buffers; i++)
					storages[i] = { (uint32_t)i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
				VkDescriptorSetLayoutCreateInfo storage_layout{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
				storage_layout.bindingCount = render::compute_buffers;
				storage_layout.pBindings = storages;
				return vkCreateDescriptorSetLayout(_device, &set_layout, nullptr, &_set_layout) == VK_SUCCESS
					&& vkCreateDescriptorSetLayout(_device, &storage_layout, nullptr, &_storage_layout) == VK_SUCCESS;
			}

			void destroy_device()
			{
				if (_device)
					vkDeviceWaitIdle(_device);
				for (auto& [id, image] : _images)
					free_image(image, false);
				_images.clear();
				release_resources();					// what the application still holds
				if (_recorder)
					_recorder->shutdown();					// its buffers and textures are in the allocator
				for (Pass& p : _passes)
					free_pass(p);
				_passes.clear();
				_vma.destroy();
				if (_set_layout)
					vkDestroyDescriptorSetLayout(_device, _set_layout, nullptr);
				if (_storage_layout)
					vkDestroyDescriptorSetLayout(_device, _storage_layout, nullptr);
				_set_layout = _storage_layout = VK_NULL_HANDLE;
				if (_sampler)
					vkDestroySampler(_device, _sampler, nullptr);
				if (_round_sampler)
					vkDestroySampler(_device, _round_sampler, nullptr);
				if (_once_pool)
					vkDestroyCommandPool(_device, _once_pool, nullptr);
				if (_device)
					vkDestroyDevice(_device, nullptr);
				if (_instance)
					vkDestroyInstance(_instance, nullptr);
				_sampler = _round_sampler = VK_NULL_HANDLE, _once_pool = VK_NULL_HANDLE, _device = VK_NULL_HANDLE, _instance = VK_NULL_HANDLE;
			}

			void wait_idle() { if (_device) vkDeviceWaitIdle(_device); }

			// ---- Memory, buffers, one-shot commands ----

			// Staging and read-back buffers; the memory comes from the allocator
			bool make_buffer(Buffer& b, VkDeviceSize size, VkBufferUsageFlags usage, vk::Host host)
			{
				return _vma.create_buffer(b, size, usage, host);
			}

			void free_buffer(Buffer& b) { _vma.destroy_buffer(b); }

			VkCommandBuffer begin_once()
			{
				VkCommandBufferAllocateInfo alloc{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
				alloc.commandPool = _once_pool;
				alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
				alloc.commandBufferCount = 1;
				VkCommandBuffer command = VK_NULL_HANDLE;
				vkAllocateCommandBuffers(_device, &alloc, &command);
				VkCommandBufferBeginInfo begin{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
				begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
				vkBeginCommandBuffer(command, &begin);
				return command;
			}

			// Runs it and waits for the end
			void end_once(VkCommandBuffer command)
			{
				vkEndCommandBuffer(command);
				VkSubmitInfo submit{ VK_STRUCTURE_TYPE_SUBMIT_INFO };
				submit.commandBufferCount = 1;
				submit.pCommandBuffers = &command;
				vkQueueSubmit(_queue, 1, &submit, VK_NULL_HANDLE);
				vkQueueWaitIdle(_queue);
				vkFreeCommandBuffers(_device, _once_pool, 1, &command);
			}

			// ---- Pictures drawn off screen, computations ----

			// They are submitted without waiting for their end: the queue keeps their order, the dependencies of the render passes make
			// the shaders wait for the pictures they read.

			bool make_pass_slot(Pass& p)
			{
				VkCommandBufferAllocateInfo command{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
				command.commandPool = _once_pool;
				command.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
				command.commandBufferCount = 1;
				const VkFenceCreateInfo fence{ VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
				const VkDescriptorPoolSize sizes[] = { { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, render::shader_images + 1 },
					{ VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, render::compute_buffers }, { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1 } };
				VkDescriptorPoolCreateInfo pool{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
				pool.maxSets = 2;
				pool.poolSizeCount = 3;
				pool.pPoolSizes = sizes;
				if (vkAllocateCommandBuffers(_device, &command, &p.command) != VK_SUCCESS || vkCreateFence(_device, &fence, nullptr, &p.fence) != VK_SUCCESS
					|| vkCreateDescriptorPool(_device, &pool, nullptr, &p.pool) != VK_SUCCESS)
					return false;
				VkDescriptorSetAllocateInfo set{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
				set.descriptorPool = p.pool;
				set.descriptorSetCount = 1;
				set.pSetLayouts = &_set_layout;
				if (_time_unit > 0.0f)
				{
					VkQueryPoolCreateInfo times{ VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
					times.queryType = VK_QUERY_TYPE_TIMESTAMP;
					times.queryCount = 2;
					vkCreateQueryPool(_device, &times, nullptr, &p.times);		// without it, the times stay unknown
				}
				if (vkAllocateDescriptorSets(_device, &set, &p.set) != VK_SUCCESS)
					return false;
				set.pSetLayouts = &_storage_layout;
				return vkAllocateDescriptorSets(_device, &set, &p.storage_set) == VK_SUCCESS;
			}

			// At once: it must be finished
			void free_pass(Pass& p)
			{
				free_buffer(p.light);
				if (p.times)
					vkDestroyQueryPool(_device, p.times, nullptr);
				if (p.pool)
					vkDestroyDescriptorPool(_device, p.pool, nullptr);
				if (p.fence)
					vkDestroyFence(_device, p.fence, nullptr);
				if (p.command)
					vkFreeCommandBuffers(_device, _once_pool, 1, &p.command);
				p = Pass();
			}

			// One which nothing uses; null on failure
			Pass* free_slot()
			{
				completed();										// frees the passes which are over
				auto free = std::find_if(_passes.begin(), _passes.end(), [](const Pass& p) { return p.serial == 0; });
				if (free == _passes.end() && _passes.size() >= passes_in_flight)
				{
					free = std::min_element(_passes.begin(), _passes.end(), [](const Pass& a, const Pass& b) { return a.serial < b.serial; });
					vkWaitForFences(_device, 1, &free->fence, VK_TRUE, UINT64_MAX);
				}
				else if (free == _passes.end())
				{
					Pass made;
					if (!make_pass_slot(made))
					{
						free_pass(made);
						return nullptr;
					}
					free = _passes.insert(_passes.end(), made);
				}
				free->serial = 0;
				read_times(*free);
				return &*free;
			}

			// The time of the picture which this one held, once it is over
			void read_times(Pass& p)
			{
				uint64_t at[2]{};
				if (p.spent && p.times && vkGetQueryPoolResults(_device, p.times, 0, 2, sizeof(at), at, sizeof(at[0]), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
					*p.spent = (float)((double)((at[1] - at[0]) & _time_mask) * _time_unit / 1e6);
				p.spent.reset();
			}

			void begin_commands(Pass& p)
			{
				VkCommandBufferBeginInfo begin{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
				begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
				vkBeginCommandBuffer(p.command, &begin);
			}

			// Ready to record a picture which reads these textures; null on failure
			Pass* begin_pass(const ImTextureID* images, int count, const std::shared_ptr<float>& spent)
			{
				Pass* const p = free_slot();
				if (!p || !bind_images(p->set, images, count))
					return nullptr;
				begin_commands(*p);
				if (p->times)
				{
					p->spent = spent;
					vkCmdResetQueryPool(p->command, p->times, 0, 2);
					vkCmdWriteTimestamp(p->command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, p->times, 0);
				}
				return p;
			}

			// What sunlight() reads: the picture of the light, null without one. False on failure
			bool bind_light(Pass& p, VkImageView map, const render::Shadow* shadow)
			{
				float values[16]{};
				if (map && shadow)
				{
					std::memcpy(values, shadow->rows, sizeof(shadow->rows));
					values[12] = (float)shadow->size, values[13] = shadow->bias;
				}
				if (!p.light.buffer && !make_buffer(p.light, sizeof(values), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, vk::Host::Write))
					return false;
				std::memcpy(p.light.map, values, sizeof(values));
				_vma.flush(p.light);
				if (!map)
					map = _images.at(_black).view;				// made by bind_images()
				const VkDescriptorImageInfo image{ _sampler, map, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
				const VkDescriptorBufferInfo buffer{ p.light.buffer, 0, sizeof(values) };
				VkWriteDescriptorSet writes[2]{};
				for (VkWriteDescriptorSet& w : writes)
					w = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET }, w.dstSet = p.set, w.descriptorCount = 1;
				writes[0].dstBinding = light_map, writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, writes[0].pImageInfo = &image;
				writes[1].dstBinding = light_values, writes[1].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, writes[1].pBufferInfo = &buffer;
				vkUpdateDescriptorSets(_device, 2, writes, 0, nullptr);
				return true;
			}

			void end_pass(Pass& p)
			{
				if (p.spent)
					vkCmdWriteTimestamp(p.command, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, p.times, 1);
				vkEndCommandBuffer(p.command);
				VkSubmitInfo submit{ VK_STRUCTURE_TYPE_SUBMIT_INFO };
				submit.commandBufferCount = 1;
				submit.pCommandBuffers = &p.command;
				vkResetFences(_device, 1, &p.fence);
				const VkResult result = vkQueueSubmit(_queue, 1, &submit, p.fence);
				check_result(result);
				if (result == VK_SUCCESS)							// otherwise its fence would never be signalled
					p.serial = ++_submitted;
			}

			void barrier(VkCommandBuffer command, VkImage image, VkImageLayout from, VkImageLayout to, uint32_t first_level, uint32_t levels,
				VkAccessFlags src_access, VkAccessFlags dst_access, VkPipelineStageFlags src_stage, VkPipelineStageFlags dst_stage)
			{
				VkImageMemoryBarrier b{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
				b.srcAccessMask = src_access;
				b.dstAccessMask = dst_access;
				b.oldLayout = from;
				b.newLayout = to;
				b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
				b.image = image;
				b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, first_level, levels, 0, 1 };
				vkCmdPipelineBarrier(command, src_stage, dst_stage, 0, 0, nullptr, 0, nullptr, 1, &b);
			}

			// ---- Images and textures ----

			static VkFormat vk_format(render::Format f) { return f == render::Format::BGRA ? VK_FORMAT_B8G8R8A8_UNORM : VK_FORMAT_R8G8B8A8_UNORM; }

			VkFormat depth_format = VK_FORMAT_D16_UNORM;	// every card has it; 32 bits where they are available, see create_device()
			VkSampleCountFlags _mesh_samples = VK_SAMPLE_COUNT_1_BIT;	// the counts which the pictures of the meshes can have

			int max_samples() const override
			{
				int most = 1;
				for (int n = 2; n <= 8; n *= 2)
					if (_mesh_samples & n)
						most = n;
				return most;
			}

			bool make_image(Image& im, int width, int height, VkFormat format, uint32_t levels, VkImageUsageFlags usage, bool opaque, int samples = 1)
			{
				im.format = format;
				im.width = width;
				im.height = height;
				im.levels = levels;
				VkImageCreateInfo info{ VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
				info.imageType = VK_IMAGE_TYPE_2D;
				info.format = format;
				info.extent = { (uint32_t)width, (uint32_t)height, 1 };
				info.mipLevels = levels;
				info.arrayLayers = 1;
				info.samples = (VkSampleCountFlagBits)samples;
				info.tiling = VK_IMAGE_TILING_OPTIMAL;
				info.usage = usage;
				info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
				info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
				if (!_vma.create_image(info, im.image, im.allocation))
					return false;
				VkImageViewCreateInfo view{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
				view.image = im.image;
				view.viewType = VK_IMAGE_VIEW_TYPE_2D;
				view.format = format;
				view.components = { VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
					opaque ? VK_COMPONENT_SWIZZLE_ONE : VK_COMPONENT_SWIZZLE_IDENTITY };
				view.subresourceRange = { (VkImageAspectFlags)(format == depth_format ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT), 0, levels, 0, 1 };
				if (vkCreateImageView(_device, &view, nullptr, &im.view) != VK_SUCCESS)
				{
					free_image(im, false);
					return false;
				}
				return true;
			}

			// At once: nothing in flight may use it
			void free_image(Image& im, bool with_set)
			{
				if (with_set && im.set)
					ImGui_ImplVulkan_RemoveTexture(im.set);
				free_buffer(im.staging);
				if (im.view)
					vkDestroyImageView(_device, im.view, nullptr);
				_vma.destroy_image(im.image, im.allocation);
				im = Image();
			}

			// Once the frames in flight are over; the owner may let go of it at any time
			void release_image(Image im)
			{
				ImGuiContext* main = _main_context;
				_vma.defer(_submitted, [this, im, main]() mutable {
					MainContext scope(main);						// the descriptors are in the context of the main window
					free_image(im, true);
				});
			}

			// The submits which are over, frames and pictures off screen: what was released before the last of them may be freed
			uint64_t completed()
			{
				uint64_t done = _submitted;
				for (auto& [window, surface] : _surfaces)
					for (const Frame& f : surface->frames)
						if (f.serial && vkGetFenceStatus(_device, f.fence) == VK_NOT_READY)
							done = std::min(done, f.serial - 1);
				for (Pass& p : _passes)
					if (p.serial)
					{
						if (vkGetFenceStatus(_device, p.fence) == VK_NOT_READY)
							done = std::min(done, p.serial - 1);
						else
							p.serial = 0;
					}
				return done;
			}

			// The pixels into the image, with its smaller sizes when it has some; the image ends readable by shaders
			bool upload(Image& im, const void* pixels, int stride)
			{
				const VkDeviceSize size = (VkDeviceSize)im.width * im.height * 4;
				if (pixels && !im.staging.buffer && !make_buffer(im.staging, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, vk::Host::Write))
					return false;
				if (pixels)
				{
					const int pitch = stride > im.width ? stride : im.width;
					for (int y = 0; y < im.height; y++)
						std::memcpy((uint8_t*)im.staging.map + (size_t)y * im.width * 4, (const uint8_t*)pixels + (size_t)y * pitch * 4, (size_t)im.width * 4);
					_vma.flush(im.staging);
				}
				VkCommandBuffer c = begin_once();
				barrier(c, im.image, VK_IMAGE_LAYOUT_UNDEFINED, pixels ? VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
					0, im.levels, 0, pixels ? VK_ACCESS_TRANSFER_WRITE_BIT : VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
					pixels ? VK_PIPELINE_STAGE_TRANSFER_BIT : VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
				if (pixels)
				{
					VkBufferImageCopy copy{};
					copy.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
					copy.imageExtent = { (uint32_t)im.width, (uint32_t)im.height, 1 };
					vkCmdCopyBufferToImage(c, im.staging.buffer, im.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
					int32_t w = im.width, h = im.height;
					for (uint32_t i = 1; i < im.levels; i++)
					{
						barrier(c, im.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, i - 1, 1,
							VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
						VkImageBlit blit{};
						blit.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, i - 1, 0, 1 };
						blit.srcOffsets[1] = { w, h, 1 };
						w = std::max(w / 2, 1), h = std::max(h / 2, 1);
						blit.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, i, 0, 1 };
						blit.dstOffsets[1] = { w, h, 1 };
						vkCmdBlitImage(c, im.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, im.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
						barrier(c, im.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, i - 1, 1,
							VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
					}
					barrier(c, im.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, im.levels - 1, 1,
						VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
				}
				end_once(c);
				if (!im.keep_staging)
					free_buffer(im.staging);
				return true;
			}

			// ImGui keeps its descriptors in the context of the main window
			struct MainContext
			{
				MainContext(ImGuiContext* main) : previous(ImGui::GetCurrentContext()) { if (main) ImGui::SetCurrentContext(main); }
				~MainContext() { ImGui::SetCurrentContext(previous); }
				ImGuiContext* previous;
			};

			ImTextureID create_texture(int width, int height, render::Format format, bool mipmaps, bool opaque, const void* pixels, int stride) override
			{
				if (!_device || width <= 0 || height <= 0)
					return 0;
				uint32_t levels = 1;
				if (mipmaps)
					for (int s = std::max(width, height); s > 1; s /= 2)
						levels++;
				Image im;
				if (!make_image(im, width, height, vk_format(format),  levels,
					VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, opaque))
					return 0;
				im.keep_staging = pixels == nullptr;				// a texture made empty is meant to be updated
				if (!upload(im, pixels, stride))
				{
					free_image(im, false);
					return 0;
				}
				{
					MainContext scope(_main_context);
					im.set = IMGUI_APP_ADD_TEXTURE(_sampler, im.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
				}
				const ImTextureID id = (ImTextureID)im.set;
				_images[id] = im;
				return id;
			}

			void update_texture(ImTextureID texture, int, int, render::Format, const void* pixels, int stride) override
			{
				const auto it = _images.find(texture);
				if (it == _images.end() || !pixels)
					return;
				it->second.keep_staging = true;
				upload(it->second, pixels, stride);
			}

			void destroy_texture(ImTextureID texture) override
			{
				const auto it = _images.find(texture);
				if (it == _images.end())
					return;
				release_image(std::move(it->second));				// a frame in flight may still read it
				_images.erase(it);
			}

			std::unique_ptr<render::Target> create_target(int width, int height, bool floating) override;

			// A shader of render::create_shader(): a pipeline which draws one triangle, for the passes of the targets
			static constexpr VkFormat float_format = VK_FORMAT_R16G16B16A16_SFLOAT;
			static constexpr uint32_t light_map = render::shader_images, light_values = light_map + 1;	// bindings

			struct Effect
			{
				VkPipelineLayout layout = VK_NULL_HANDLE;
				// of a picture: for the targets of bytes, and of floats; of a mesh: for 1, 2, 4 and 8 samples, then the same blended, then
				// for the picture of the light; all but the first one are made when they are used
				VkPipeline pipeline[9]{};
				VkShaderModule modules[2]{};			// kept for the pipelines to come of a mesh
			};

			// Points the set at these textures; the missing ones at a black pixel
			bool bind_images(VkDescriptorSet set, const ImTextureID* images, int count)
			{
				if (!_black)
				{
					const unsigned char pixel[4] = { 0, 0, 0, 255 };
					_black = create_texture(1, 1, render::Format::RGBA, false, false, pixel, 0);
				}
				const unsigned int round = std::exchange(repeated_images, 0u);
				VkDescriptorImageInfo infos[render::shader_images]{};
				VkWriteDescriptorSet writes[render::shader_images]{};
				for (int i = 0; i < render::shader_images; i++)
				{
					VkImageView view = VK_NULL_HANDLE;
					if (i < count)
					{
						if (const auto t = _images.find(images[i]); t != _images.end())
							view = t->second.view;
						else if (const auto o = _target_views.find(images[i]); o != _target_views.end())
							view = o->second;
					}
					if (!view)
						if (const auto black = _images.find(_black); black != _images.end())
							view = black->second.view;
					if (!view)
						return false;
					infos[i] = { round >> i & 1 ? _round_sampler : _sampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
					writes[i] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
					writes[i].dstSet = set;
					writes[i].dstBinding = (uint32_t)i;
					writes[i].descriptorCount = 1;
					writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
					writes[i].pImageInfo = &infos[i];
				}
				vkUpdateDescriptorSets(_device, render::shader_images, writes, 0, nullptr);
				return true;
			}

			// compile_spirv() through the cache: the file name is the fingerprint (FNV-1a) of the compiler and the source
			bool compile_cached(ShaderStage stage, const std::string& source, std::vector<std::uint32_t>& code, std::string& log)
			{
				std::uint64_t hash = 14695981039346656037ull;
				for (const unsigned char c : spirv_version() + (stage == ShaderStage::Vertex ? "v" : stage == ShaderStage::Fragment ? "f" : "c") + source)
					hash = (hash ^ c) * 1099511628211ull;
				char name[24];
				std::snprintf(name, sizeof(name), "%016llx.spv", (unsigned long long)hash);
				const std::filesystem::path folder(std::u8string(shader_cache.begin(), shader_cache.end()));
				if (!shader_cache.empty())
				{
					std::ifstream in(folder / name, std::ios::binary);
					const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
					code.resize(bytes.size() / 4);
					std::memcpy(code.data(), bytes.data(), code.size() * 4);
					if (!code.empty() && bytes.size() % 4 == 0 && code[0] == 0x07230203u)		// the mark of SPIR-V
					{
						note(std::string("shader taken from the cache: ") + name);
						return true;
					}
					code.clear();
				}
				if (!compile_spirv(stage, source, code, log))
				{
					note("shader error: " + log);
					return false;
				}
				note(std::string("shader compiled: ") + name);
				if (!shader_cache.empty())
				{
					std::error_code ignored;
					std::filesystem::create_directories(folder, ignored);
					std::ofstream(folder / name, std::ios::binary).write((const char*)code.data(), (std::streamsize)(code.size() * 4));
				}
				return true;
			}

			render::Shader create_shader(const std::string& vertex, const std::string& fragment, bool mesh, std::string* error) override
			{
				std::vector<std::uint32_t> code[2];
				std::string log;
				if (!_device || !_format || !compile_cached(ShaderStage::Vertex, vertex, code[0], log) || !compile_cached(ShaderStage::Fragment, fragment, code[1], log))
				{
					if (error)
						*error = log.empty() ? "shaders are not available" : log;
					return 0;
				}
				Effect* e = new Effect;
				for (int i = 0; i < 2; i++)
				{
					VkShaderModuleCreateInfo module{ VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
					module.codeSize = code[i].size() * sizeof(std::uint32_t);
					module.pCode = code[i].data();
					vkCreateShaderModule(_device, &module, nullptr, &e->modules[i]);
				}
				const VkPushConstantRange range{ VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, render::shader_params * sizeof(float) };
				VkPipelineLayoutCreateInfo layout{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
				layout.pushConstantRangeCount = 1;
				layout.pPushConstantRanges = &range;
				layout.setLayoutCount = 1;
				layout.pSetLayouts = &_set_layout;
				vkCreatePipelineLayout(_device, &layout, nullptr, &e->layout);
				// one pipeline per format: the passes of all the targets of a format are compatible with this one
				bool made = true;
				for (int i = 0; i < (mesh ? 1 : 2) && made; i++)
				{
					const VkRenderPass pass = mesh ? make_mesh_pass(_format) : make_pass(i ? float_format : _format, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
					made = make_pipeline(*e, e->pipeline[i], pass, mesh);
					vkDestroyRenderPass(_device, pass, nullptr);
				}
				if (!mesh)
					for (VkShaderModule& m : e->modules)
						vkDestroyShaderModule(_device, m, nullptr), m = VK_NULL_HANDLE;
				if (!made)
				{
					if (error)
						*error = "the pipeline of the shader cannot be made";
					destroy_shader((render::Shader)e);
					return 0;
				}
				return (render::Shader)e;
			}

			// The pipeline of a mesh shader for this pass; null when it cannot be made
			enum class Look { Solid, Blended, Shadow };
			VkPipeline mesh_pipeline(Effect& e, VkRenderPass pass, int samples, Look look)
			{
				VkPipeline& pipeline = e.pipeline[look == Look::Shadow ? 8 : (samples >= 8 ? 3 : samples / 2) + (look == Look::Blended ? 4 : 0)];
				if (!pipeline)
					make_pipeline(e, pipeline, pass, true, samples, look);
				return pipeline;
			}

			bool make_pipeline(const Effect& e, VkPipeline& pipeline, VkRenderPass pass, bool mesh, int samples = 1, Look look = Look::Solid)
			{
				VkPipelineShaderStageCreateInfo stages[2]{};
				for (int i = 0; i < 2; i++)
				{
					stages[i] = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
					stages[i].stage = i == 0 ? VK_SHADER_STAGE_VERTEX_BIT : VK_SHADER_STAGE_FRAGMENT_BIT;
					stages[i].module = e.modules[i];
					stages[i].pName = "main";
				}
				VkPipelineVertexInputStateCreateInfo input{ VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
				VkPipelineInputAssemblyStateCreateInfo assembly{ VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
				assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
				VkPipelineViewportStateCreateInfo viewport{ VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
				viewport.viewportCount = viewport.scissorCount = 1;
				VkPipelineRasterizationStateCreateInfo raster{ VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
				raster.lineWidth = 1.0f;
				raster.depthBiasEnable = look == Look::Shadow;
				raster.depthBiasSlopeFactor = 1.5f;
				VkPipelineMultisampleStateCreateInfo multisample{ VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
				multisample.rasterizationSamples = (VkSampleCountFlagBits)samples;
				VkPipelineColorBlendAttachmentState attachment{};
				attachment.colorWriteMask = 0xF;
				attachment.blendEnable = look == Look::Blended;
				attachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA, attachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
				attachment.dstColorBlendFactor = attachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
				VkPipelineColorBlendStateCreateInfo blend{ VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
				blend.attachmentCount = look == Look::Shadow ? 0 : 1;
				blend.pAttachments = &attachment;
				const VkDynamicState states[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
				VkPipelineDynamicStateCreateInfo dynamic{ VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
				dynamic.dynamicStateCount = 2;
				dynamic.pDynamicStates = states;
				VkGraphicsPipelineCreateInfo info{ VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
				info.stageCount = look == Look::Shadow ? 1 : 2;	// depths need no colour
				info.pStages = stages;
				info.pVertexInputState = &input;
				info.pInputAssemblyState = &assembly;
				info.pViewportState = &viewport;
				info.pRasterizationState = &raster;
				info.pMultisampleState = &multisample;
				info.pColorBlendState = &blend;
				info.pDynamicState = &dynamic;
				info.layout = e.layout;
				info.renderPass = pass;
				// meshes read their vertices and hide what is behind
				const VkVertexInputBindingDescription strides[] = {
					{ 0, sizeof(render::Vertex), VK_VERTEX_INPUT_RATE_VERTEX }, { 1, sizeof(render::Instance), VK_VERTEX_INPUT_RATE_INSTANCE } };
				const VkVertexInputAttributeDescription attributes[] = {
					{ 0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0 }, { 1, 0, VK_FORMAT_R32G32B32_SFLOAT, 12 }, { 2, 0, VK_FORMAT_R32G32_SFLOAT, 24 },
					{ 3, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 0 }, { 4, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 16 } };
				VkPipelineDepthStencilStateCreateInfo depth{ VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
				depth.depthTestEnable = VK_TRUE;
				depth.depthWriteEnable = look != Look::Blended;
				depth.depthCompareOp = VK_COMPARE_OP_LESS;
				if (mesh)
				{
					input.vertexBindingDescriptionCount = 2;
					input.pVertexBindingDescriptions = strides;
					input.vertexAttributeDescriptionCount = 5;
					input.pVertexAttributeDescriptions = attributes;
					info.pDepthStencilState = &depth;
				}
				return vkCreateGraphicsPipelines(_device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline) == VK_SUCCESS;
			}

			void destroy_shader(render::Shader shader) override
			{
				Effect* e = (Effect*)shader;
				const VkDevice device = _device;
				if (!e || !device)
					return;
				_vma.defer(_submitted, [device, e]() {
					for (VkPipeline pipeline : e->pipeline)
						vkDestroyPipeline(device, pipeline, nullptr);
					for (VkShaderModule m : e->modules)
						vkDestroyShaderModule(device, m, nullptr);
					vkDestroyPipelineLayout(device, e->layout, nullptr);
					delete e;
				});
			}

			// ---- Render passes and swapchains ----

			// The picture is written once nothing reads or writes the one before...
			static VkSubpassDependency picture_before()
			{
				VkSubpassDependency d{};
				d.srcSubpass = VK_SUBPASS_EXTERNAL;
				d.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
				d.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
				d.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
				d.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
				return d;
			}

			// ... and the shaders and copies which follow read it finished
			static VkSubpassDependency picture_after()
			{
				VkSubpassDependency d{};
				d.dstSubpass = VK_SUBPASS_EXTERNAL;
				d.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
				d.dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
				d.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
				d.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;
				return d;
			}

			// The pass of the meshes: a picture and its depths, both cleared. With several samples per pixel, their average goes
			// into a third attachment, the picture which is read afterwards
			VkRenderPass make_mesh_pass(VkFormat format, int samples = 1)
			{
				const bool smooth = samples > 1;
				VkAttachmentDescription attachments[3]{};
				for (VkAttachmentDescription& a : attachments)
				{
					a.samples = (VkSampleCountFlagBits)samples;
					a.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
					a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
					a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
					a.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
				}
				attachments[0].format = format;
				attachments[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
				attachments[0].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
				attachments[1].format = depth_format;
				attachments[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
				attachments[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
				if (smooth)
				{
					attachments[2] = attachments[0];
					attachments[2].samples = VK_SAMPLE_COUNT_1_BIT;
					attachments[2].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
					attachments[0].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
					attachments[0].finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
				}
				const VkAttachmentReference resolve{ 2, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
				VkAttachmentReference color{ 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
				VkAttachmentReference depth{ 1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
				VkSubpassDescription subpass{};
				subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
				subpass.colorAttachmentCount = 1;
				subpass.pColorAttachments = &color;
				subpass.pDepthStencilAttachment = &depth;
				subpass.pResolveAttachments = smooth ? &resolve : nullptr;
				const VkPipelineStageFlags tests = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
				VkSubpassDependency dependencies[2] = { picture_before(), picture_after() };
				dependencies[0].srcStageMask |= tests;				// the depths of the picture before
				dependencies[0].dstStageMask |= tests;
				dependencies[0].srcAccessMask |= VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
				dependencies[0].dstAccessMask |= VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
				VkRenderPassCreateInfo info{ VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
				info.attachmentCount = smooth ? 3 : 2;
				info.pAttachments = attachments;
				info.subpassCount = 1;
				info.pSubpasses = &subpass;
				info.dependencyCount = 2;
				info.pDependencies = dependencies;
				VkRenderPass pass = VK_NULL_HANDLE;
				vkCreateRenderPass(_device, &info, nullptr, &pass);
				return pass;
			}

			// The pass of the picture of a light: depths alone, read by the shaders of the meshes
			VkRenderPass make_shadow_pass()
			{
				VkAttachmentDescription depth{};
				depth.format = depth_format;
				depth.samples = VK_SAMPLE_COUNT_1_BIT;
				depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
				depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
				depth.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
				depth.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
				depth.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
				depth.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
				const VkAttachmentReference reference{ 0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
				VkSubpassDescription subpass{};
				subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
				subpass.pDepthStencilAttachment = &reference;
				constexpr VkPipelineStageFlags tests = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
				VkSubpassDependency dependencies[2]{};
				dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
				dependencies[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | tests;		// the picture before still reads it
				dependencies[0].dstStageMask = tests;
				dependencies[0].srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
				dependencies[0].dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
				dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
				dependencies[1].srcStageMask = tests;
				dependencies[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
				dependencies[1].srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
				dependencies[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
				VkRenderPassCreateInfo info{ VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
				info.attachmentCount = info.subpassCount = 1;
				info.pAttachments = &depth;
				info.pSubpasses = &subpass;
				info.dependencyCount = 2;
				info.pDependencies = dependencies;
				VkRenderPass pass = VK_NULL_HANDLE;
				vkCreateRenderPass(_device, &info, nullptr, &pass);
				return pass;
			}

			bool has_shadows() const override { return true; }

			// A mesh of render::create_mesh()
			struct VkMesh
			{
				Buffer buffer, instances, indices;			// `indices`: none when the vertices are in order
				uint32_t count = 0, copies = 0;				// `count`: of the indices, or of the vertices
			};

			render::Mesh create_mesh(const render::Vertex* vertices, int count, const render::Instance* instances, int instance_count,
				const std::uint32_t* indices, int index_count) override
			{
				VkMesh* m = new VkMesh;
				m->count = (uint32_t)(index_count ? index_count : count);
				m->copies = (uint32_t)instance_count;
				auto fill = [this](Buffer& buffer, const void* data, size_t size, VkBufferUsageFlags usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) {
					if (!_device || !make_buffer(buffer, size, usage, vk::Host::Write))
						return false;
					std::memcpy(buffer.map, data, size);
					_vma.flush(buffer);
					return true;
				};
				if (!fill(m->buffer, vertices, count * sizeof(render::Vertex)) || !fill(m->instances, instances, instance_count * sizeof(render::Instance))
					|| (index_count && !fill(m->indices, indices, index_count * sizeof(std::uint32_t), VK_BUFFER_USAGE_INDEX_BUFFER_BIT)))
				{
					free_buffer(m->buffer);
					free_buffer(m->instances);
					delete m;
					return 0;
				}
				_meshes.insert(m);
				return (render::Mesh)m;
			}

			void destroy_mesh(render::Mesh mesh) override
			{
				VkMesh* m = (VkMesh*)mesh;
				if (!_meshes.erase(m))
				{
					delete m;						// its buffers went with the device
					return;
				}
				_vma.defer(_submitted, [this, m]() {
					free_buffer(m->buffer);
					free_buffer(m->instances);
					free_buffer(m->indices);
					delete m;
				});
			}

			// A buffer of render::create_instances(): several copies, since the pictures in flight still read the last ones written
			struct Copy
			{
				Buffer buffer;
				uint64_t serial = 0;					// the last submit which uses it
			};
			struct VkInstances
			{
				std::vector<Copy> copies;
				size_t current = 0;						// the one written last
			};

			bool has_instances() const override { return true; }

			bool add_copy(VkInstances& i, VkDeviceSize size)
			{
				Copy copy;
				if (!make_buffer(copy.buffer, size, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vk::Host::Write))
					return false;
				i.current = i.copies.size();
				i.copies.push_back(copy);
				return true;
			}

			render::Instances create_instances(int capacity) override
			{
				VkInstances* i = new VkInstances;
				if (!_device || !add_copy(*i, capacity * sizeof(render::Instance)))
				{
					delete i;
					return 0;
				}
				_instance_buffers.insert(i);
				return (render::Instances)i;
			}

			// Written in a copy that no picture in flight reads
			void update_instances(render::Instances instances, const render::Instance* data, int count) override
			{
				VkInstances* i = (VkInstances*)instances;
				if (!_instance_buffers.count(i))
					return;
				const uint64_t done = completed();
				const auto free = std::find_if(i->copies.begin(), i->copies.end(), [done](const Copy& c) { return c.serial <= done; });
				if (free != i->copies.end())
					i->current = (size_t)(free - i->copies.begin());
				else if (!add_copy(*i, i->copies[0].buffer.size))
					wait_idle();									// no memory for one more
				const Buffer& buffer = i->copies[i->current].buffer;
				std::memcpy(buffer.map, data, std::min<size_t>(count * sizeof(render::Instance), (size_t)buffer.size));
				_vma.flush(buffer);
			}

			void destroy_instances(render::Instances instances) override
			{
				VkInstances* i = (VkInstances*)instances;
				if (!_instance_buffers.erase(i))
				{
					delete i;						// its buffer went with the device
					return;
				}
				_vma.defer(_submitted, [this, i]() {
					for (Copy& copy : i->copies)
						free_buffer(copy.buffer);
					delete i;
				});
			}

			// ---- Compute ----

			// A buffer of render::create_storage(), in video memory; what goes in and out passes through copies the CPU reaches
			struct VkStorage
			{
				Buffer buffer;
				std::vector<Copy> in, out;
				size_t written = 0;						// the copy of `in` to send,
				VkDeviceSize pending = 0;				// and its bytes; 0: nothing to send
				bool cleared = false, wanted = false;	// it holds zeros or values; see render::request_storage()
				uint64_t read = 0;						// the serial of the last values given
			};

			struct VkCompute
			{
				VkPipelineLayout layout = VK_NULL_HANDLE;
				VkPipeline pipeline = VK_NULL_HANDLE;
			};

			bool has_compute() const override { return _device && spirv_available(); }

			void free_storage(VkStorage& s)
			{
				free_buffer(s.buffer);
				for (std::vector<Copy>* copies : { &s.in, &s.out })
					for (Copy& copy : *copies)
						free_buffer(copy.buffer);
			}

			render::Storage create_storage(std::size_t floats, const float* data) override
			{
				VkStorage* s = new VkStorage;
				if (!_device || !make_buffer(s->buffer, floats * sizeof(float),
					VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT
						| VK_BUFFER_USAGE_TRANSFER_DST_BIT, vk::Host::None))
				{
					delete s;
					return 0;
				}
				_storages.insert(s);
				if (data)
					update_storage((render::Storage)s, data, floats);
				return (render::Storage)s;
			}

			void destroy_storage(render::Storage storage) override
			{
				VkStorage* s = (VkStorage*)storage;
				if (!_storages.erase(s))
				{
					delete s;						// its buffers went with the device
					return;
				}
				_vma.defer(_submitted, [this, s]() {
					free_storage(*s);
					delete s;
				});
			}

			void update_storage(render::Storage storage, const float* data, std::size_t floats) override
			{
				VkStorage* s = (VkStorage*)storage;
				if (!_storages.count(s))
					return;
				const uint64_t done = completed();
				auto free = std::find_if(s->in.begin(), s->in.end(), [done](const Copy& c) { return c.serial <= done; });
				if (free == s->in.end())
				{
					Copy copy;
					if (!make_buffer(copy.buffer, s->buffer.size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, vk::Host::Write))
						return;
					free = s->in.insert(s->in.end(), copy);
				}
				s->written = (size_t)(free - s->in.begin());
				s->pending = std::min<VkDeviceSize>(floats * sizeof(float), s->buffer.size);
				std::memcpy(free->buffer.map, data, (size_t)s->pending);
				_vma.flush(free->buffer);
			}

			void request_storage(render::Storage storage) override
			{
				if (VkStorage* s = (VkStorage*)storage; _storages.count(s))
					s->wanted = true;
			}

			// The newest values which have arrived; null when there are none
			static Copy* newest(VkStorage& s, uint64_t done)
			{
				Copy* found = nullptr;
				for (Copy& c : s.out)
					if (c.serial && c.serial <= done && (!found || c.serial > found->serial))
						found = &c;
				return found;
			}

			bool read_storage(render::Storage storage, std::vector<float>& data) override
			{
				VkStorage* s = (VkStorage*)storage;
				if (!_storages.count(s))
					return false;
				const Copy* const last = newest(*s, completed());
				if (!last || last->serial <= s->read)
					return false;
				s->read = last->serial;
				_vma.invalidate(last->buffer);
				const float* const values = (const float*)last->buffer.map;
				data.assign(values, values + last->buffer.size / sizeof(float));
				return true;
			}

			render::ComputeShader create_compute_shader(const std::string& source, std::string* error) override
			{
				std::vector<std::uint32_t> code;
				std::string log;
				if (!_device || !compile_cached(ShaderStage::Compute, source, code, log))
				{
					if (error)
						*error = log.empty() ? "compute shaders are not available" : log;
					return 0;
				}
				VkCompute* c = new VkCompute;
				const VkPushConstantRange range{ VK_SHADER_STAGE_COMPUTE_BIT, 0, render::shader_params * sizeof(float) };
				VkPipelineLayoutCreateInfo layout{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
				layout.setLayoutCount = 1;
				layout.pSetLayouts = &_storage_layout;
				layout.pushConstantRangeCount = 1;
				layout.pPushConstantRanges = &range;
				vkCreatePipelineLayout(_device, &layout, nullptr, &c->layout);
				VkShaderModuleCreateInfo module{ VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
				module.codeSize = code.size() * sizeof(std::uint32_t);
				module.pCode = code.data();
				VkComputePipelineCreateInfo info{ VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
				info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
				info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
				info.stage.pName = "main";
				info.layout = c->layout;
				VkResult result = vkCreateShaderModule(_device, &module, nullptr, &info.stage.module);
				if (result == VK_SUCCESS)
					result = vkCreateComputePipelines(_device, VK_NULL_HANDLE, 1, &info, nullptr, &c->pipeline);
				vkDestroyShaderModule(_device, info.stage.module, nullptr);
				if (result != VK_SUCCESS)
				{
					if (error)
						*error = "the pipeline of the shader cannot be made";
					destroy_compute_shader((render::ComputeShader)c);
					return 0;
				}
				return (render::ComputeShader)c;
			}

			void destroy_compute_shader(render::ComputeShader shader) override
			{
				VkCompute* c = (VkCompute*)shader;
				const VkDevice device = _device;
				if (!c || !device)
					return;
				_vma.defer(_submitted, [device, c]() {
					vkDestroyPipeline(device, c->pipeline, nullptr);
					vkDestroyPipelineLayout(device, c->layout, nullptr);
					delete c;
				});
			}

			static void memory_barrier(VkCommandBuffer command, VkAccessFlags from, VkAccessFlags to, VkPipelineStageFlags src, VkPipelineStageFlags dst)
			{
				VkMemoryBarrier b{ VK_STRUCTURE_TYPE_MEMORY_BARRIER };
				b.srcAccessMask = from;
				b.dstAccessMask = to;
				vkCmdPipelineBarrier(command, src, dst, 0, 1, &b, 0, nullptr, 0, nullptr);
			}

			// A copy of `out` to write: never the newest values which have arrived, they may not be read yet
			Copy* copy_out_of(VkStorage& s)
			{
				const uint64_t done = completed();
				const Copy* const kept = newest(s, done);
				for (Copy& c : s.out)
					if (c.serial <= done && &c != kept)
						return &c;
				Copy copy;
				if (!make_buffer(copy.buffer, s.buffer.size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, vk::Host::Read))
					return nullptr;
				return &*s.out.insert(s.out.end(), copy);
			}

			static constexpr VkAccessFlags storage_written = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;

			// Writes the zeros or the values which wait; false when there are none
			bool send(VkCommandBuffer c, VkStorage& s, uint64_t serial)
			{
				constexpr VkPipelineStageFlags transfer = VK_PIPELINE_STAGE_TRANSFER_BIT;
				if (s.cleared && !s.pending)
					return false;
				if (!s.cleared)
					vkCmdFillBuffer(c, s.buffer.buffer, 0, VK_WHOLE_SIZE, 0);
				if (s.pending)
				{
					if (!s.cleared)
						memory_barrier(c, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, transfer, transfer);
					const VkBufferCopy region{ 0, 0, s.pending };
					vkCmdCopyBuffer(c, s.in[s.written].buffer.buffer, s.buffer.buffer, 1, &region);
					s.in[s.written].serial = serial;
					s.pending = 0;
				}
				s.cleared = true;
				return true;
			}

			// Before a picture whose copies are placed by storages: they are written, then read as vertices
			void read_as_places(VkCommandBuffer c, const render::MeshDraw* draws, int draw_count, uint64_t serial)
			{
				constexpr VkPipelineStageFlags writers = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
				bool any = false;
				for (int i = 0; i < draw_count; i++)
				{
					VkStorage* const s = (VkStorage*)draws[i].places;
					if (!s || !_storages.count(s))
						continue;
					any = true;
					if (!s->cleared || s->pending)
						memory_barrier(c, storage_written, VK_ACCESS_TRANSFER_WRITE_BIT, writers | VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
					send(c, *s, serial);
				}
				if (any)
					memory_barrier(c, storage_written, VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT, writers, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT);
			}

			bool compute(render::ComputeShader shader, const float* params, const render::Storage* buffers, int buffer_count, int groups) override
			{
				const VkCompute* const e = (const VkCompute*)shader;
				if (!_unused)
					_unused = create_storage(4, nullptr);
				VkStorage* used[render::compute_buffers];
				VkDescriptorBufferInfo infos[render::compute_buffers]{};
				VkWriteDescriptorSet writes[render::compute_buffers]{};
				for (int i = 0; i < render::compute_buffers; i++)
				{
					used[i] = (VkStorage*)(i < buffer_count ? buffers[i] : _unused);
					if (!_storages.count(used[i]))
						return false;
					infos[i] = { used[i]->buffer.buffer, 0, VK_WHOLE_SIZE };
				}
				Pass* const p = free_slot();
				if (!p)
					return false;
				for (int i = 0; i < render::compute_buffers; i++)
				{
					writes[i] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
					writes[i].dstSet = p->storage_set;
					writes[i].dstBinding = (uint32_t)i;
					writes[i].descriptorCount = 1;
					writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
					writes[i].pBufferInfo = &infos[i];
				}
				vkUpdateDescriptorSets(_device, render::compute_buffers, writes, 0, nullptr);
				begin_commands(*p);
				const VkCommandBuffer c = p->command;
				const uint64_t serial = _submitted + 1;					// the number of this submit, see end_pass()
				constexpr VkPipelineStageFlags work = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, transfer = VK_PIPELINE_STAGE_TRANSFER_BIT;
				constexpr VkAccessFlags shader_access = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
				// after the computations before this one, and the pictures which read their results
				memory_barrier(c, storage_written, shader_access | VK_ACCESS_TRANSFER_WRITE_BIT, work | transfer | VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, work | transfer);
				bool sent = false;
				for (VkStorage* s : used)
					sent |= send(c, *s, serial);
				if (sent)
					memory_barrier(c, VK_ACCESS_TRANSFER_WRITE_BIT, shader_access, transfer, work);
				vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_COMPUTE, e->pipeline);
				vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_COMPUTE, e->layout, 0, 1, &p->storage_set, 0, nullptr);
				vkCmdPushConstants(c, e->layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, render::shader_params * sizeof(float), params);
				vkCmdDispatch(c, (uint32_t)groups, 1, 1);
				bool asked = false;
				for (VkStorage* s : used)
				{
					Copy* const out = s->wanted ? copy_out_of(*s) : nullptr;
					if (!out)
						continue;
					if (!asked)
						memory_barrier(c, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, work, transfer);
					const VkBufferCopy region{ 0, 0, s->buffer.size };
					vkCmdCopyBuffer(c, s->buffer.buffer, out->buffer.buffer, 1, &region);
					out->serial = serial;
					s->wanted = false;
					asked = true;
				}
				if (asked)
					memory_barrier(c, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, transfer, VK_PIPELINE_STAGE_HOST_BIT);
				end_pass(*p);
				return true;
			}

			// `load`: the picture is kept (a scene was drawn into it before) instead of cleared
			VkRenderPass make_pass(VkFormat format, VkImageLayout final_layout, bool load = false)
			{
				VkAttachmentDescription color{};
				color.format = format;
				color.samples = VK_SAMPLE_COUNT_1_BIT;
				color.loadOp = load ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR;
				color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
				color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
				color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
				color.initialLayout = load ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED;
				color.finalLayout = final_layout;
				VkAttachmentReference reference{ 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
				VkSubpassDescription subpass{};
				subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
				subpass.colorAttachmentCount = 1;
				subpass.pColorAttachments = &reference;
				// the same dependency for every pass: the pipelines of ImGui are then valid in all of them
				const VkSubpassDependency dependencies[] = { picture_before(), picture_after() };
				VkRenderPassCreateInfo info{ VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
				info.attachmentCount = 1;
				info.pAttachments = &color;
				info.subpassCount = 1;
				info.pSubpasses = &subpass;
				info.dependencyCount = 2;
				info.pDependencies = dependencies;
				VkRenderPass pass = VK_NULL_HANDLE;
				vkCreateRenderPass(_device, &info, nullptr, &pass);
				return pass;
			}

			void destroy_swapchain_images(Surface& s)
			{
				if (_recorder)
					_recorder->swapchain_changed();					// the framebuffers of the scene hold these views
				for (VkFramebuffer f : s.framebuffers)
					vkDestroyFramebuffer(_device, f, nullptr);
				for (VkImageView v : s.views)
					vkDestroyImageView(_device, v, nullptr);
				s.framebuffers.clear();
				s.views.clear();
				s.images.clear();
			}

			// (Re)builds the swapchain for the size of the window; false when the window has no area (minimized) or on failure
			bool build_swapchain(Surface& s)
			{
				int w = 0, h = 0;
				glfwGetFramebufferSize(s.window, &w, &h);
				if (w <= 0 || h <= 0)
					return false;
				VkSurfaceCapabilitiesKHR caps;
				if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(_physical, s.surface, &caps) != VK_SUCCESS)
					return false;
				VkExtent2D extent = caps.currentExtent;
				if (extent.width == UINT32_MAX)
					extent = { std::clamp((uint32_t)w, caps.minImageExtent.width, caps.maxImageExtent.width),
						std::clamp((uint32_t)h, caps.minImageExtent.height, caps.maxImageExtent.height) };
				if (!extent.width || !extent.height)
					return false;

				if (!_format)
				{
					uint32_t n = 0;
					vkGetPhysicalDeviceSurfaceFormatsKHR(_physical, s.surface, &n, nullptr);
					std::vector<VkSurfaceFormatKHR> formats(n);
					vkGetPhysicalDeviceSurfaceFormatsKHR(_physical, s.surface, &n, formats.data());
					// the colours of ImGui are not linear: a UNORM format, not an sRGB one
					for (VkFormat want : { VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM })
						for (const VkSurfaceFormatKHR& f : formats)
							if (f.format == want && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR && !_format)
								_format = want, _color_space = f.colorSpace;
					if (!_format && !formats.empty())
						_format = formats[0].format, _color_space = formats[0].colorSpace;
					if (!_format)
						return false;
				}

				uint32_t modes_count = 0;
				vkGetPhysicalDeviceSurfacePresentModesKHR(_physical, s.surface, &modes_count, nullptr);
				std::vector<VkPresentModeKHR> modes(modes_count);
				vkGetPhysicalDeviceSurfacePresentModesKHR(_physical, s.surface, &modes_count, modes.data());
				VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;		// always there: waits for the vertical blank
				if (!s.vsync)
					for (VkPresentModeKHR want : { VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_MAILBOX_KHR })
						if (std::find(modes.begin(), modes.end(), want) != modes.end())
						{
							mode = want;
							break;
						}

				uint32_t count = std::max(3u, caps.minImageCount);
				if (caps.maxImageCount)
					count = std::min(count, caps.maxImageCount);
				VkSwapchainCreateInfoKHR info{ VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR };
				info.surface = s.surface;
				info.minImageCount = count;
				info.imageFormat = _format;
				info.imageColorSpace = _color_space;
				info.imageExtent = extent;
				info.imageArrayLayers = 1;
				info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
				// a scene is read back from the image itself (screenshots), where the card allows it
				s.readable = (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;
				if (s.readable)
					info.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
				info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
				info.preTransform = caps.currentTransform;
				info.compositeAlpha = (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR
					: VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
				info.presentMode = mode;
				info.clipped = VK_TRUE;
				info.oldSwapchain = s.swapchain;
				vkDeviceWaitIdle(_device);
				VkSwapchainKHR created = VK_NULL_HANDLE;
				const VkResult result = vkCreateSwapchainKHR(_device, &info, nullptr, &created);
				destroy_swapchain_images(s);
				if (s.swapchain)
					vkDestroySwapchainKHR(_device, s.swapchain, nullptr);
				s.swapchain = created;
				if (result != VK_SUCCESS)
					return false;
				s.extent = extent;
				s.asked_w = w;
				s.asked_h = h;

				uint32_t n = 0;
				vkGetSwapchainImagesKHR(_device, s.swapchain, &n, nullptr);
				s.images.resize(n);
				vkGetSwapchainImagesKHR(_device, s.swapchain, &n, s.images.data());
				if (!s.pass)
					s.pass = make_pass(_format, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
				if (!s.pass_load)
					s.pass_load = make_pass(_format, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, true);
				for (VkImage image : s.images)
				{
					VkImageViewCreateInfo view{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
					view.image = image;
					view.viewType = VK_IMAGE_VIEW_TYPE_2D;
					view.format = _format;
					view.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
					VkImageView v = VK_NULL_HANDLE;
					vkCreateImageView(_device, &view, nullptr, &v);
					s.views.push_back(v);
					VkFramebufferCreateInfo fb{ VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
					fb.renderPass = s.pass;
					fb.attachmentCount = 1;
					fb.pAttachments = &v;
					fb.width = extent.width;
					fb.height = extent.height;
					fb.layers = 1;
					VkFramebuffer f = VK_NULL_HANDLE;
					vkCreateFramebuffer(_device, &fb, nullptr, &f);
					s.framebuffers.push_back(f);
				}
				for (VkSemaphore r : s.rendered)
					vkDestroySemaphore(_device, r, nullptr);
				s.rendered.clear();
				for (uint32_t i = 0; i < n; i++)
				{
					VkSemaphoreCreateInfo sem{ VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
					VkSemaphore r = VK_NULL_HANDLE;
					vkCreateSemaphore(_device, &sem, nullptr, &r);
					s.rendered.push_back(r);
				}
				s.rebuild = false;
				return true;
			}

			void make_frames(Surface& s)
			{
				for (Frame& f : s.frames)
				{
					VkCommandPoolCreateInfo pool{ VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
					pool.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
					pool.queueFamilyIndex = _family;
					vkCreateCommandPool(_device, &pool, nullptr, &f.pool);
					VkCommandBufferAllocateInfo alloc{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
					alloc.commandPool = f.pool;
					alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
					alloc.commandBufferCount = 1;
					vkAllocateCommandBuffers(_device, &alloc, &f.command);
					VkFenceCreateInfo fence{ VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
					fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
					vkCreateFence(_device, &fence, nullptr, &f.fence);
					VkSemaphoreCreateInfo sem{ VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
					vkCreateSemaphore(_device, &sem, nullptr, &f.acquired);
				}
			}

			void destroy_surface(Surface& s)
			{
				vkDeviceWaitIdle(_device);
				destroy_swapchain_images(s);
				for (VkSemaphore r : s.rendered)
					vkDestroySemaphore(_device, r, nullptr);
				for (Frame& f : s.frames)
				{
					if (f.acquired) vkDestroySemaphore(_device, f.acquired, nullptr);
					if (f.fence) vkDestroyFence(_device, f.fence, nullptr);
					if (f.pool) vkDestroyCommandPool(_device, f.pool, nullptr);
				}
				if (s.pass)
					vkDestroyRenderPass(_device, s.pass, nullptr);
				if (s.pass_load)
					vkDestroyRenderPass(_device, s.pass_load, nullptr);
				if (s.swapchain)
					vkDestroySwapchainKHR(_device, s.swapchain, nullptr);
				if (s.surface)
					vkDestroySurfaceKHR(_instance, s.surface, nullptr);
			}

			Surface* find(GLFWwindow* window)
			{
				const auto it = _surfaces.find(window);
				return it == _surfaces.end() ? nullptr : it->second.get();
			}

			// ---- Backend ----

			bool init_window(GLFWwindow* window, bool main_window) override
			{
				if (main_window && !create_device())
				{
					destroy_device();
					return false;
				}
				if (!_device)
					return false;
				auto s = std::make_unique<Surface>();
				s->window = window;
				s->vsync = main_window ? _vsync : false;				// the main window waits for the vertical blank, not the others too
				s->context = ImGui::GetCurrentContext();
				if (glfwCreateWindowSurface(_instance, window, nullptr, &s->surface) != VK_SUCCESS)
				{
					note("Vulkan: cannot create the surface of the window");
					if (main_window)
						destroy_device();
					return false;
				}
				make_frames(*s);
				if (!build_swapchain(*s))
				{
					note("Vulkan: cannot create the swapchain");
					destroy_surface(*s);
					if (main_window)
						destroy_device();
					return false;
				}
				ImGui_ImplGlfw_InitForVulkan(window, true);
				ImGui_ImplVulkan_InitInfo init{};
				init.ApiVersion = _api_version;
				init.Instance = _instance;
				init.PhysicalDevice = _physical;
				init.Device = _device;
				init.QueueFamily = _family;
				init.Queue = _queue;
#if IMGUI_VERSION_NUM >= 19230
				init.PipelineInfoMain.RenderPass = s->pass;
				init.PipelineInfoMain.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
#else
				init.RenderPass = s->pass;
				init.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
#endif
				init.MinImageCount = 2;
				init.ImageCount = (uint32_t)s->images.size();
				init.DescriptorPoolSize = main_window ? 4096 : 64;			// the textures of the pictures take one each
				init.CheckVkResultFn = check_result;
				if (!ImGui_ImplVulkan_Init(&init))
				{
					note("Vulkan: cannot start the renderer of ImGui");
					ImGui_ImplGlfw_Shutdown();
					destroy_surface(*s);
					if (main_window)
						destroy_device();
					return false;
				}
				if (main_window)
					_main_context = ImGui::GetCurrentContext();
				_surfaces[window] = std::move(s);
				return true;
			}

			void shutdown_window(GLFWwindow* window) override
			{
				Surface* s = find(window);
				if (!s)
					return;
				vkDeviceWaitIdle(_device);
				_vma.collect_all();								// the descriptors it frees need the renderer of ImGui
				ImGui_ImplVulkan_Shutdown();
				ImGui_ImplGlfw_Shutdown();
				destroy_surface(*s);
				_surfaces.erase(window);
				if (_surfaces.empty())
					destroy_device();
			}

			GLFWwindow* make_current(GLFWwindow* window) override
			{
				GLFWwindow* previous = _current;
				_current = window;
				return previous;
			}

			void new_frame() override { ImGui_ImplVulkan_NewFrame(); }

			void draw(GLFWwindow* window, ImDrawData* data, const float clear[4]) override
			{
				Surface* s = find(window);
				if (!s)
					return;
				s->drawn = false;
				s->last_data = data;
				std::copy(clear, clear + 4, s->last_clear);
				int w = 0, h = 0;
				glfwGetFramebufferSize(window, &w, &h);
				if (w <= 0 || h <= 0)
				{
					std::this_thread::sleep_for(std::chrono::milliseconds(15));		// minimized: nothing to show, nothing to burn
					return;
				}
				if (!s->swapchain || s->rebuild || w != s->asked_w || h != s->asked_h)
					if (!build_swapchain(*s))
						return;
				Frame& f = s->frames[s->frame];
				vkWaitForFences(_device, 1, &f.fence, VK_TRUE, UINT64_MAX);
				_vma.collect(completed());
				VkResult r = vkAcquireNextImageKHR(_device, s->swapchain, UINT64_MAX, f.acquired, VK_NULL_HANDLE, &s->image);
				if (r == VK_ERROR_OUT_OF_DATE_KHR)
				{
					s->rebuild = true;									// the next frame draws into the new one
					return;
				}
				if (r < 0)
					return;
				vkResetFences(_device, 1, &f.fence);
				vkResetCommandPool(_device, f.pool, 0);
				VkCommandBufferBeginInfo begin{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
				begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
				vkBeginCommandBuffer(f.command, &begin);
				// the scene of the application first, when there is one: the interface then draws over it instead of clearing
				bool scene = false;
				if (_recorder && _recorder->frame_active() && s->context == _main_context)
					scene = _recorder->record(f.command, s->views[s->image], s->extent, s->frame);
				s->scene_drawn = scene;
				VkClearValue value;
				std::copy(clear, clear + 4, value.color.float32);
				VkRenderPassBeginInfo pass{ VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
				pass.renderPass = scene ? s->pass_load : s->pass;
				pass.framebuffer = s->framebuffers[s->image];
				pass.renderArea.extent = s->extent;
				pass.clearValueCount = scene ? 0 : 1;
				pass.pClearValues = &value;
				vkCmdBeginRenderPass(f.command, &pass, VK_SUBPASS_CONTENTS_INLINE);
				ImGui_ImplVulkan_RenderDrawData(data, f.command);
				vkCmdEndRenderPass(f.command);
				vkEndCommandBuffer(f.command);
				const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
				VkSubmitInfo submit{ VK_STRUCTURE_TYPE_SUBMIT_INFO };
				submit.waitSemaphoreCount = 1;
				submit.pWaitSemaphores = &f.acquired;
				submit.pWaitDstStageMask = &wait_stage;
				submit.commandBufferCount = 1;
				submit.pCommandBuffers = &f.command;
				submit.signalSemaphoreCount = 1;
				submit.pSignalSemaphores = &s->rendered[s->image];
				f.serial = ++_submitted;
				check_result(vkQueueSubmit(_queue, 1, &submit, f.fence));
				s->drawn = true;
				if (r == VK_SUBOPTIMAL_KHR)
					s->rebuild = true;
			}

			void present(GLFWwindow* window) override
			{
				Surface* s = find(window);
				if (!s || !s->drawn)
					return;
				s->drawn = false;
				VkPresentInfoKHR info{ VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
				info.waitSemaphoreCount = 1;
				info.pWaitSemaphores = &s->rendered[s->image];
				info.swapchainCount = 1;
				info.pSwapchains = &s->swapchain;
				info.pImageIndices = &s->image;
				const VkResult r = vkQueuePresentKHR(_queue, &info);
				if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR)
					s->rebuild = true;
				else
					check_result(r);
				s->frame = (s->frame + 1) % frames_in_flight;
			}

			void set_vsync(bool on) override
			{
				_vsync = on;
				for (auto& [window, s] : _surfaces)
					if (s->context == _main_context && s->vsync != on)
						s->vsync = on, s->rebuild = true;
			}

			// The frame is drawn again off screen: a swapchain image cannot be read in the middle of the drawing, where the
			// screenshots of the application are asked
			bool read_window(GLFWwindow* window, std::vector<uint8_t>& rgba, int& width, int& height) override;

			// ---- The scene layer (scene_vk.cpp) ----

			SceneDevice* scene_device() override
			{
				if (!_scene && spirv_available())
					_scene = vk::make_vk_scene(*this, _recorder);
				return _scene.get();
			}

			Surface* main_surface()
			{
				for (auto& [window, s] : _surfaces)
					if (s->context == _main_context)
						return s.get();
				return nullptr;
			}

			vk::HostInfo host_info() override
			{
				vk::HostInfo info;
				info.instance = _instance;
				info.physical = _physical;
				info.device = _device;
				info.queue = _queue;
				info.family = _family;
				info.memory = &_vma;
				info.main_context = _main_context;
				info.color_format = _format;
				info.frames_in_flight = frames_in_flight;
				return info;
			}

			uint64_t host_submitted() override { return _submitted; }

			int host_frame_slot() override
			{
				Surface* s = main_surface();
				return s ? s->frame : 0;
			}

			// The frame which used these resources before is over
			void host_prepare_frame() override
			{
				Surface* s = main_surface();
				if (!s)
					return;
				vkWaitForFences(_device, 1, &s->frames[s->frame].fence, VK_TRUE, UINT64_MAX);
				_vma.collect(completed());
			}

			void host_draw_frame(ImDrawData* data, const float clear[4]) override
			{
				if (Surface* s = main_surface())
					draw(s->window, data, clear);
			}

			// The picture of the swapchain as it was just drawn, before it is shown: with a scene it is the only faithful copy
			bool read_swapchain(Surface& s, std::vector<uint8_t>& rgba, int& width, int& height)
			{
				width = (int)s.extent.width;
				height = (int)s.extent.height;
				const VkDeviceSize size = (VkDeviceSize)width * height * 4;
				Buffer buffer;
				if (!make_buffer(buffer, size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, vk::Host::Read))
					return false;
				wait_idle();
				VkCommandBuffer c = begin_once();
				barrier(c, s.images[s.image], VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 0, 1,
					VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
				VkBufferImageCopy copy{};
				copy.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
				copy.imageExtent = { s.extent.width, s.extent.height, 1 };
				vkCmdCopyImageToBuffer(c, s.images[s.image], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer.buffer, 1, &copy);
				barrier(c, s.images[s.image], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, 0, 1,
					VK_ACCESS_TRANSFER_READ_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
				end_once(c);
				_vma.invalidate(buffer);
				rgba.assign((const uint8_t*)buffer.map, (const uint8_t*)buffer.map + size);
				free_buffer(buffer);
				const bool bgra = _format == VK_FORMAT_B8G8R8A8_UNORM || _format == VK_FORMAT_B8G8R8A8_SRGB;
				for (size_t i = 0; i + 3 < rgba.size(); i += 4)
				{
					if (bgra)
						std::swap(rgba[i], rgba[i + 2]);
					rgba[i + 3] = 255;
				}
				return true;
			}

			VkInstance _instance = VK_NULL_HANDLE;
			VkPhysicalDevice _physical = VK_NULL_HANDLE;
			VkDevice _device = VK_NULL_HANDLE;
			VkQueue _queue = VK_NULL_HANDLE;
			uint32_t _family = 0, _api_version = VK_API_VERSION_1_0;
			VkCommandPool _once_pool = VK_NULL_HANDLE;
			VkSampler _sampler = VK_NULL_HANDLE, _round_sampler = VK_NULL_HANDLE;	// which ends at the edges, or goes round
			float _time_unit = 0.0f;					// nanoseconds of a tick of the card; 0: it does not tell the time
			uint64_t _time_mask = ~0ull;
			VkDescriptorSetLayout _set_layout = VK_NULL_HANDLE;	// the textures of the shaders
			VkDescriptorSetLayout _storage_layout = VK_NULL_HANDLE;	// the buffers of the compute shaders
			std::vector<Pass> _passes;
			vk::Memory _vma;
			uint64_t _submitted = 0;							// submits of frames and pictures so far
			VkFormat _format = VK_FORMAT_UNDEFINED;
			VkColorSpaceKHR _color_space = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
			std::string _device_name;
			std::unordered_map<GLFWwindow*, std::unique_ptr<Surface>> _surfaces;
			std::unordered_map<ImTextureID, Image> _images;
			// The targets and meshes alive, owned by the application: their memory is freed with the device
			std::unordered_set<VkTarget*> _targets;
			std::unordered_set<VkMesh*> _meshes;
			std::unordered_set<VkInstances*> _instance_buffers;
			std::unordered_set<VkStorage*> _storages;
			render::Storage _unused = 0;				// bound where a compute shader is given no buffer
			void release_resources();
			std::unordered_map<ImTextureID, VkImageView> _target_views;	// the pictures of the targets, for the shaders
			ImTextureID _black = 0;						// read by the shaders for a missing texture
			ImGuiContext* _main_context = nullptr;
			GLFWwindow* _current = nullptr;
			bool _vsync = true;
			bool _reading = false;
			std::unique_ptr<SceneDevice> _scene;
			vk::SceneRecorder* _recorder = nullptr;
		};

		// A picture drawn off screen; its format is the one of the windows so that the pipelines of ImGui fit
		class VkTarget : public render::Target
		{
		public:
			VkTarget(VulkanBackend& b, int width, int height, bool floating = false) : _b(b), _width(width), _height(height), _floating(floating)
			{
				if (!b._device || !b._format || width <= 0 || height <= 0)
					return;
				b._targets.insert(this);
				_held = true;
				const VkFormat format = floating ? VulkanBackend::float_format : b._format;
				if (!b.make_image(_image, width, height, format, 1,
					VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, false))
					return;
				_pass = b.make_pass(format, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
				VkFramebufferCreateInfo fb{ VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
				fb.renderPass = _pass;
				fb.attachmentCount = 1;
				fb.pAttachments = &_image.view;
				fb.width = (uint32_t)width;
				fb.height = (uint32_t)height;
				fb.layers = 1;
				if (vkCreateFramebuffer(b._device, &fb, nullptr, &_frame) != VK_SUCCESS)
					return;
				VulkanBackend::MainContext scope(b._main_context);
				_image.set = IMGUI_APP_ADD_TEXTURE(b._sampler, _image.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
				_valid = _image.set != VK_NULL_HANDLE;
				if (_valid)
					b._target_views[(ImTextureID)_image.set] = _image.view;
			}

			~VkTarget() override
			{
				// the backend is not read when it released the target: it may be gone itself
				if (!_held || !_b._targets.erase(this))
					return;
				// a frame in flight cannot read it (it is not in the windows), but its descriptor may be in a list of ImGui
				VulkanBackend* b = &_b;
				_b._target_views.erase((ImTextureID)_image.set);
				const VkFramebuffer frame = _frame;
				const VkRenderPass pass = _pass;
				Image image = _image;
				release_mesh_frame();
				release_light_frame();
				_b._vma.defer(_b._submitted, [b, frame, pass, image]() mutable {
					if (frame)
						vkDestroyFramebuffer(b->_device, frame, nullptr);
					if (pass)
						vkDestroyRenderPass(b->_device, pass, nullptr);
					VulkanBackend::MainContext scope(b->_main_context);
					b->free_image(image, true);
				});
			}

			bool valid() const override { return _valid; }

			// At once, when the device goes before the target: nothing is left to draw or free afterwards
			void release()
			{
				_b._target_views.erase((ImTextureID)_image.set);
				_mesh.free(_b);
				_light.free(_b);
				if (_frame)
					vkDestroyFramebuffer(_b._device, _frame, nullptr);
				if (_pass)
					vkDestroyRenderPass(_b._device, _pass, nullptr);
				_b.free_image(_image, false);			// the renderer of ImGui is gone, and its descriptors with it
				_frame = VK_NULL_HANDLE, _pass = VK_NULL_HANDLE;
				_valid = _held = false;
			}

			void shade(render::Shader shader, const float* params, const ImTextureID* images, int count) override
			{
				const VulkanBackend::Effect* e = (const VulkanBackend::Effect*)shader;
				if (!_valid || !e)
					return;
				Pass* const slot = _b.begin_pass(images, count, _spent);
				if (!slot)
					return;
				const VkCommandBuffer c = slot->command;
				VkClearValue value{};
				VkRenderPassBeginInfo pass{ VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
				pass.renderPass = _pass;
				pass.framebuffer = _frame;
				pass.renderArea.extent = { (uint32_t)_width, (uint32_t)_height };
				pass.clearValueCount = 1;
				pass.pClearValues = &value;
				vkCmdBeginRenderPass(c, &pass, VK_SUBPASS_CONTENTS_INLINE);
				const VkViewport viewport{ 0.0f, 0.0f, (float)_width, (float)_height, 0.0f, 1.0f };
				const VkRect2D scissor{ { 0, 0 }, { (uint32_t)_width, (uint32_t)_height } };
				vkCmdSetViewport(c, 0, 1, &viewport);
				vkCmdSetScissor(c, 0, 1, &scissor);
				vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, e->pipeline[_floating ? 1 : 0]);
				vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, e->layout, 0, 1, &slot->set, 0, nullptr);
				vkCmdPushConstants(c, e->layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, render::shader_params * sizeof(float), params);
				vkCmdDraw(c, 3, 1, 0, 0);
				vkCmdEndRenderPass(c);
				_b.end_pass(*slot);
			}

			void draw_meshes(render::Shader shader, const render::MeshDraw* draws, int draw_count, const float* clear_to,
				const ImTextureID* images, int count, int samples, const render::Shadow* shadow) override
			{
				VulkanBackend::Effect* e = (VulkanBackend::Effect*)shader;
				if (!_valid || _floating || !e)
					return;
				// the nearest count, at most the one asked, which the card has
				int wanted = 8;
				while (wanted > 1 && (wanted > samples || !(_b._mesh_samples & wanted)))
					wanted /= 2;
				if (!make_mesh_frame(wanted) && (wanted == 1 || !make_mesh_frame(wanted = 1)))
					return;
				using Look = VulkanBackend::Look;
				if (!_b.mesh_pipeline(*e, _mesh.pass, wanted, Look::Solid))
					return;
				if (shadow && (shadow->size < 1 || !make_light_frame(shadow->size) || !_b.mesh_pipeline(*e, _light.pass, 1, Look::Shadow)))
					shadow = nullptr;
				Pass* const slot = _b.begin_pass(images, count, _spent);
				if (!slot)
					return;
				if (!_b.bind_light(*slot, shadow ? _light.depth.view : VK_NULL_HANDLE, shadow))
				{
					vkEndCommandBuffer(slot->command);
					return;
				}
				const VkCommandBuffer c = slot->command;
				_b.read_as_places(c, draws, draw_count, _b._submitted + 1);
				if (shadow)
				{
					VkClearValue far_away{};
					far_away.depthStencil = { 1.0f, 0 };
					VkRenderPassBeginInfo light{ VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
					light.renderPass = _light.pass;
					light.framebuffer = _light.frame;
					light.renderArea.extent = { (uint32_t)shadow->size, (uint32_t)shadow->size };
					light.clearValueCount = 1;
					light.pClearValues = &far_away;
					vkCmdBeginRenderPass(c, &light, VK_SUBPASS_CONTENTS_INLINE);
					record(c, *e, *slot, shadow->draws, shadow->count, shadow->size, shadow->size, [&](bool) { return _b.mesh_pipeline(*e, _light.pass, 1, Look::Shadow); });
					vkCmdEndRenderPass(c);
				}
				VkClearValue values[2]{};
				std::copy(clear_to, clear_to + 4, values[0].color.float32);
				values[1].depthStencil = { 1.0f, 0 };
				VkRenderPassBeginInfo pass{ VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
				pass.renderPass = _mesh.pass;
				pass.framebuffer = _mesh.frame;
				pass.renderArea.extent = { (uint32_t)_width, (uint32_t)_height };
				pass.clearValueCount = 2;
				pass.pClearValues = values;
				vkCmdBeginRenderPass(c, &pass, VK_SUBPASS_CONTENTS_INLINE);
				record(c, *e, *slot, draws, draw_count, _width, _height, [&](bool blend) { return _b.mesh_pipeline(*e, _mesh.pass, wanted, blend ? Look::Blended : Look::Solid); });
				vkCmdEndRenderPass(c);
				_b.end_pass(*slot);
			}

			// The meshes, into the pass which was begun; `pipeline_of` gives the pipeline for the blended ones or for the others
			template<class PipelineOf>
			void record(VkCommandBuffer c, const VulkanBackend::Effect& e, const Pass& slot, const render::MeshDraw* draws, int draw_count, int width, int height, const PipelineOf& pipeline_of)
			{
				const VkViewport viewport{ 0.0f, 0.0f, (float)width, (float)height, 0.0f, 1.0f };
				const VkRect2D scissor{ { 0, 0 }, { (uint32_t)width, (uint32_t)height } };
				vkCmdSetViewport(c, 0, 1, &viewport);
				vkCmdSetScissor(c, 0, 1, &scissor);
				vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, e.layout, 0, 1, &slot.set, 0, nullptr);
				VkPipeline bound = VK_NULL_HANDLE;
				for (int i = 0; i < draw_count; i++)
				{
					const VulkanBackend::VkMesh* m = (const VulkanBackend::VkMesh*)draws[i].mesh;
					if (!m)
						continue;
					const VkDeviceSize starts[] = { 0, 0 };
					VulkanBackend::VkInstances* const given = (VulkanBackend::VkInstances*)draws[i].instances;
					VulkanBackend::Copy* const own = given ? &given->copies[given->current] : nullptr;
					const VulkanBackend::VkStorage* const placed = (const VulkanBackend::VkStorage*)draws[i].places;
					if (placed && !_b._storages.count((VulkanBackend::VkStorage*)placed))
						continue;
					const auto& from = placed ? placed->buffer : own ? own->buffer : m->instances;
					const uint32_t copies = placed || own ? (uint32_t)std::min<size_t>(std::max(draws[i].instance_count, 0), (size_t)from.size / sizeof(render::Instance)) : m->copies;
					if (!copies)
						continue;
					if (own)
						own->serial = _b._submitted + 1;				// the number of this picture, see end_pass()
					const VkPipeline pipeline = pipeline_of(draws[i].blend);
					if (!pipeline)
						continue;
					if (pipeline != bound)
						vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, bound = pipeline);
					const VkBuffer buffers[] = { m->buffer.buffer, from.buffer };
					vkCmdBindVertexBuffers(c, 0, 2, buffers, starts);
					vkCmdPushConstants(c, e.layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, render::shader_params * sizeof(float), draws[i].params);
					if (m->indices.buffer)
					{
						vkCmdBindIndexBuffer(c, m->indices.buffer, 0, VK_INDEX_TYPE_UINT32);
						vkCmdDrawIndexed(c, m->count, copies, 0, 0, 0);
					}
					else
						vkCmdDraw(c, m->count, copies, 0, 0);
				}
			}

			void draw(ImDrawData* data) override
			{
				if (!_valid || _floating)
					return;
				if (!data->OwnerViewport)
					data->OwnerViewport = ImGui::GetMainViewport();
				_b.wait_idle();										// the buffers of ImGui are used again: no frame may still read them
				VkCommandBuffer c = _b.begin_once();
				VkClearValue value;
				std::copy(clear, clear + 4, value.color.float32);
				VkRenderPassBeginInfo pass{ VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
				pass.renderPass = _pass;
				pass.framebuffer = _frame;
				pass.renderArea.extent = { (uint32_t)_width, (uint32_t)_height };
				pass.clearValueCount = 1;
				pass.pClearValues = &value;
				vkCmdBeginRenderPass(c, &pass, VK_SUBPASS_CONTENTS_INLINE);
				ImGui_ImplVulkan_RenderDrawData(data, c);
				vkCmdEndRenderPass(c);
				_b.end_once(c);
			}

			bool read(std::vector<uint8_t>& rgba) override
			{
				if (!_valid || _floating)
					return false;
				rgba.resize((size_t)_width * _height * 4);
				if (!copy_out(rgba.data(), 4))
					return false;
				if (_b._format == VK_FORMAT_B8G8R8A8_UNORM || _b._format == VK_FORMAT_B8G8R8A8_SRGB)
					for (size_t i = 0; i + 3 < rgba.size(); i += 4)
						std::swap(rgba[i], rgba[i + 2]);
				return true;
			}

			bool read_floats(std::vector<float>& rgba) override
			{
				if (!_valid || !_floating)
					return false;
				std::vector<uint16_t> halves((size_t)_width * _height * 4);
				if (!copy_out(halves.data(), 8))
					return false;
				rgba.resize(halves.size());
				for (size_t i = 0; i < halves.size(); i++)
				{
					// 16-bit float: sign, 5 bits of exponent, 10 of fraction
					const int exponent = (halves[i] >> 10) & 31, fraction = halves[i] & 1023;
					const float value = exponent == 31 ? (fraction ? NAN : INFINITY)
						: std::ldexp((float)(exponent ? fraction + 1024 : fraction), (exponent ? exponent : 1) - 25);
					rgba[i] = halves[i] & 0x8000 ? -value : value;
				}
				return true;
			}

			float milliseconds() const override { return *_spent; }
			ImTextureID texture() const override { return (ImTextureID)_image.set; }
			// Vulkan rows start at the top
			ImVec2 uv0() const override { return ImVec2(0.0f, 0.0f); }
			ImVec2 uv1() const override { return ImVec2(1.0f, 1.0f); }

			float clear[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
			std::shared_ptr<float> _spent = std::make_shared<float>(0.0f);	// shared with the pictures being drawn

		private:
			// Copies the picture into `out`, `pixel` bytes per pixel, rows from the top
			bool copy_out(void* out, int pixel)
			{
				const VkDeviceSize size = (VkDeviceSize)_width * _height * pixel;
				Buffer buffer;
				if (!_b.make_buffer(buffer, size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, vk::Host::Read))
					return false;
				VkCommandBuffer c = _b.begin_once();
				_b.barrier(c, _image.image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 0, 1,
					VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
				VkBufferImageCopy copy{};
				copy.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
				copy.imageExtent = { (uint32_t)_width, (uint32_t)_height, 1 };
				vkCmdCopyImageToBuffer(c, _image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer.buffer, 1, &copy);
				_b.barrier(c, _image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, 1,
					VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
				_b.end_once(c);
				_b._vma.invalidate(buffer);
				std::memcpy(out, buffer.map, (size_t)size);
				_b.free_buffer(buffer);
				return true;
			}

			// What the meshes are drawn into, apart from the picture itself
			struct MeshFrame
			{
				Image depth, color;							// `color`: the samples, before their average; none with a single one
				VkRenderPass pass = VK_NULL_HANDLE;
				VkFramebuffer frame = VK_NULL_HANDLE;
				int samples = 0;

				void free(VulkanBackend& b)
				{
					if (frame)
						vkDestroyFramebuffer(b._device, frame, nullptr);
					if (pass)
						vkDestroyRenderPass(b._device, pass, nullptr);
					for (Image* image : { &depth, &color })
						if (image->image)
							b.free_image(*image, false);
					*this = MeshFrame();
				}
			};

			// Once the pictures in flight are over
			void release_mesh_frame()
			{
				VulkanBackend* b = &_b;
				if (_mesh.samples)
					_b._vma.defer(_b._submitted, [b, old = _mesh]() mutable { old.free(*b); });
				_mesh = MeshFrame();
			}

			void release_light_frame()
			{
				VulkanBackend* b = &_b;
				if (_light.samples)
					_b._vma.defer(_b._submitted, [b, old = _light]() mutable { old.free(*b); });
				_light = MeshFrame(), _light_size = 0;
			}

			// Made at the first shadow, and again when its size changes
			bool make_light_frame(int size)
			{
				if (_light_size == size)
					return true;
				release_light_frame();
				MeshFrame made;
				made.samples = 1;
				made.pass = _b.make_shadow_pass();
				bool ok = made.pass && _b.make_image(made.depth, size, size, _b.depth_format, 1, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, false);
				if (ok)
				{
					VkFramebufferCreateInfo fb{ VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
					fb.renderPass = made.pass;
					fb.attachmentCount = 1;
					fb.pAttachments = &made.depth.view;
					fb.width = fb.height = (uint32_t)size;
					fb.layers = 1;
					ok = vkCreateFramebuffer(_b._device, &fb, nullptr, &made.frame) == VK_SUCCESS;
				}
				if (!ok)
				{
					made.free(_b);
					return false;
				}
				_light = made, _light_size = size;
				return true;
			}

			// Made at the first mesh, and again when the number of samples changes
			bool make_mesh_frame(int samples)
			{
				if (_mesh.samples == samples)
					return true;
				release_mesh_frame();
				MeshFrame made;
				made.samples = samples;
				made.pass = _b.make_mesh_pass(_b._format, samples);
				bool ok = made.pass && _b.make_image(made.depth, _width, _height, _b.depth_format, 1, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, false, samples);
				if (samples > 1)
					ok = ok && _b.make_image(made.color, _width, _height, _b._format, 1, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, false, samples);
				if (ok)
				{
					const VkImageView views[] = { samples > 1 ? made.color.view : _image.view, made.depth.view, _image.view };
					VkFramebufferCreateInfo fb{ VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
					fb.renderPass = made.pass;
					fb.attachmentCount = samples > 1 ? 3 : 2;
					fb.pAttachments = views;
					fb.width = (uint32_t)_width;
					fb.height = (uint32_t)_height;
					fb.layers = 1;
					ok = vkCreateFramebuffer(_b._device, &fb, nullptr, &made.frame) == VK_SUCCESS;
				}
				if (!ok)
				{
					made.free(_b);
					return false;
				}
				_mesh = made;
				return true;
			}

			VulkanBackend& _b;
			MeshFrame _mesh;
			MeshFrame _light;							// what the light sees: depths alone
			int _light_size = 0;
			int _width, _height;
			bool _floating;
			Image _image;
			VkRenderPass _pass = VK_NULL_HANDLE;
			VkFramebuffer _frame = VK_NULL_HANDLE;
			bool _valid = false;
			bool _held = false;							// its memory is still to be freed
		};

		void VulkanBackend::release_resources()
		{
			for (VkTarget* target : _targets)
				target->release();
			_targets.clear();
			for (VkMesh* mesh : _meshes)
			{
				free_buffer(mesh->buffer);
				free_buffer(mesh->instances);
				free_buffer(mesh->indices);
			}
			_meshes.clear();
			for (VkInstances* instances : _instance_buffers)
				for (Copy& copy : instances->copies)
					free_buffer(copy.buffer);
			_instance_buffers.clear();
			for (VkStorage* storage : _storages)
				free_storage(*storage);
			_storages.clear();
		}

		std::unique_ptr<render::Target> VulkanBackend::create_target(int width, int height, bool floating)
		{
			return std::make_unique<VkTarget>(*this, width, height, floating);
		}

		bool VulkanBackend::read_window(GLFWwindow* window, std::vector<uint8_t>& rgba, int& width, int& height)
		{
			Surface* s = find(window);
			if (!s || !s->last_data || _reading)					// drawing the frame again runs the callbacks again: not twice
				return false;
			if (s->scene_drawn && s->drawn && s->readable)			// the scene is only in the image of the swapchain
				return read_swapchain(*s, rgba, width, height);
			glfwGetFramebufferSize(window, &width, &height);
			_reading = true;
			VkTarget target(*this, width, height);
			std::copy(s->last_clear, s->last_clear + 4, target.clear);
			target.draw(s->last_data);
			const bool ok = target.valid() && target.read(rgba);
			_reading = false;
			return ok;
		}
	}

	std::unique_ptr<Backend> make_vulkan_backend()
	{
		return std::make_unique<VulkanBackend>();
	}
}

#endif
