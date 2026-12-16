// imgui-app - Copyright (C) 2026 Thomas Gourgnier - SPDX-License-Identifier: MIT

// imgui-app - the scene layer on Vulkan: programs (glslang), pipelines made on demand from the states of each draw, buffers, textures,
// and the commands of the frame, which are only listed while the application calls them and recorded once the backend has its
// command buffer. The memory comes from the allocator of the backend (vk_memory.h).
//
// Frames in flight: the resources written by the CPU during a frame (uniforms, the stream, the transfers) exist once for each frame
// in flight, and are only written after the backend waited for the frame which used them before.
// Conventions of the dialect (imgui_app_scene.h): the clip space is the one of OpenGL (depth -1..1, y up); the vertex shaders are
// completed here to give Vulkan its own depth range, and the viewport has a negative height to turn y up.

#include "vk_scene_host.h"

#ifdef IMGUI_APP_HAS_VULKAN

#include "spirv.h"
#include <GLFW/glfw3.h>
#include <imgui_impl_vulkan.h>
#include <algorithm>
#include <cstring>
#include <regex>
#include <unordered_map>
#include <unordered_set>

namespace imgui_app::vk
{
	namespace
	{
		constexpr int max_frames = 3;
		constexpr int sampler_bindings = 8;						// textures a draw can read (set 1, bindings 0 to 7)
		constexpr std::size_t uniform_max = 4096;				// the biggest uniform block (the range of its descriptor)
		constexpr VkBufferUsageFlags stream_usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
		const scene::Buffer stream_id = 1;						// the buffer of the vertices of the frame, whose real name changes each frame

		constexpr VkDeviceSize align_up(VkDeviceSize value, VkDeviceSize alignment) { return (value + alignment - 1) / alignment * alignment; }

		struct Program
		{
			VkShaderModule vertex = VK_NULL_HANDLE, fragment = VK_NULL_HANDLE;
		};

		struct PipelineInfo
		{
			scene::PipelineDesc desc;
		};

		struct VariantKey
		{
			scene::Pipeline pipeline = 0;
			int primitive = 0;
			bool blend = false, depth_test = false, depth_write = false;
			bool operator==(const VariantKey& o) const
			{
				return pipeline == o.pipeline && primitive == o.primitive && blend == o.blend && depth_test == o.depth_test && depth_write == o.depth_write;
			}
		};
		struct VariantHash
		{
			std::size_t operator()(const VariantKey& k) const
			{
				return (std::size_t)k.pipeline * 1000003u ^ (std::size_t)k.primitive * 31u ^ (k.blend ? 7u : 0u) ^ (k.depth_test ? 13u : 0u) ^ (k.depth_write ? 17u : 0u);
			}
		};

		// A buffer of vertices or indices. Static: in video memory, filled by a copy. Dynamic: one copy in host memory for each frame
		// in flight, brought up to date from `shadow` when the frame which uses it is recorded.
		struct GpuBuffer
		{
			bool dynamic = false;
			std::size_t size = 0;
			Buffer device;
			Buffer slots[max_frames];
			std::vector<uint8_t> shadow;
			uint64_t version = 1;
			uint64_t slot_version[max_frames] = {};
		};

		struct Texture
		{
			VkImage image = VK_NULL_HANDLE;
			VmaAllocation allocation = nullptr;
			VkImageView view = VK_NULL_HANDLE;
			VkSampler sampler = VK_NULL_HANDLE;
			VkDescriptorSet imgui = VK_NULL_HANDLE;		// what ImGui draws it with; also its name
			VkFormat format = VK_FORMAT_UNDEFINED;
			int width = 0, height = 0;
			uint32_t levels = 1;
			VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
			bool floats = false;
		};

		// Work for the transfer queue, done at the start of the frame
		struct Transfer
		{
			enum Kind { ImageData, ImageClear, BufferData } kind = ImageData;
			ImTextureID texture = 0;
			GpuBuffer* buffer = nullptr;
			int x = 0, y = 0, width = 0, height = 0;
			VkDeviceSize arena_offset = 0;			// where the data is in the staging buffer of the frame
			VkDeviceSize offset = 0, bytes = 0;		// of a buffer
			int slot = 0;							// the staging buffer it was written in
		};

		// A command of the frame, listed by the application and recorded later
		struct Op
		{
			enum Kind { Pipeline, Uniforms, Texture, Viewport, ClearDepth, ClearColor, Draw, DrawVertices } kind = Draw;
			float color[4] = {};						// ClearColor
			scene::DrawCall call;					// Draw
			scene::Pipeline pipeline = 0;			// Pipeline
			VkDeviceSize uniform_offset = 0;		// Uniforms
			int binding = 0;						// Texture
			ImTextureID texture = 0;				// Texture
			int x = 0, y = 0, width = 0, height = 0;	// Viewport (origin bottom left)
			int count = 0;							// DrawVertices
		};

		// What the CPU writes for one frame
		struct FrameResources
		{
			Buffer uniforms, stream, arena;
			VkDeviceSize uniform_size = 0, stream_size = 0, arena_size = 0;
			VkDeviceSize uniform_cursor = 0, stream_cursor = 0, arena_cursor = 0;
			bool uniforms_used = false, stream_used = false, arena_used = false;
			VkDescriptorSet uniform_set = VK_NULL_HANDLE;
			std::vector<VkDescriptorPool> pools;
			std::size_t pool = 0;
			bool ready = false;
		};

		class VkScene : public SceneDevice, public SceneRecorder, public scene::Context
		{
		public:
			explicit VkScene(SceneHost& host) : _host(host) {}
			~VkScene() override { shutdown(); }

			// ---- Setup ----

			bool init()
			{
				if (_ready)
					return true;
				_info = _host.host_info();
				if (!_info.device || !_info.memory)
					return false;
				VkPhysicalDeviceProperties properties;
				vkGetPhysicalDeviceProperties(_info.physical, &properties);
				_uniform_alignment = std::max<VkDeviceSize>(properties.limits.minUniformBufferOffsetAlignment, 16);
				_frames = std::min(std::max(_info.frames_in_flight, 1), max_frames);

				// one layout for all programs: the uniform block (set 0, offset given by each draw) and the textures (set 1)
				VkDescriptorSetLayoutBinding block{};
				block.binding = 0;
				block.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
				block.descriptorCount = 1;
				block.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
				VkDescriptorSetLayoutCreateInfo set0{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
				set0.bindingCount = 1;
				set0.pBindings = &block;
				if (vkCreateDescriptorSetLayout(_info.device, &set0, nullptr, &_uniform_layout) != VK_SUCCESS)
					return false;
				VkDescriptorSetLayoutBinding samplers[sampler_bindings]{};
				for (int i = 0; i < sampler_bindings; i++)
				{
					samplers[i].binding = (uint32_t)i;
					samplers[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
					samplers[i].descriptorCount = 1;
					samplers[i].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
				}
				VkDescriptorSetLayoutCreateInfo set1{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
				set1.bindingCount = sampler_bindings;
				set1.pBindings = samplers;
				if (vkCreateDescriptorSetLayout(_info.device, &set1, nullptr, &_texture_layout) != VK_SUCCESS)
					return false;
				const VkDescriptorSetLayout layouts[2] = { _uniform_layout, _texture_layout };
				VkPipelineLayoutCreateInfo layout{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
				layout.setLayoutCount = 2;
				layout.pSetLayouts = layouts;
				if (vkCreatePipelineLayout(_info.device, &layout, nullptr, &_pipeline_layout) != VK_SUCCESS)
					return false;

				// the descriptors of the uniform blocks live as long as the scene
				VkDescriptorPoolSize size{ VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, (uint32_t)max_frames };
				VkDescriptorPoolCreateInfo pool{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
				pool.maxSets = (uint32_t)max_frames;
				pool.poolSizeCount = 1;
				pool.pPoolSizes = &size;
				if (vkCreateDescriptorPool(_info.device, &pool, nullptr, &_uniform_pool) != VK_SUCCESS)
					return false;
				_ready = true;
				// a 1x1 texture for the bindings nobody set
				_dummy = create_texture(1, 1, scene::TextureFormat::RGBA8, scene::Filter::Nearest, scene::Wrap::Clamp, false, "\0\0\0\0");
				return _dummy != 0;
			}

			void shutdown() override
			{
				if (!_info.device || !_ready)
					return;
				vkDeviceWaitIdle(_info.device);
				_info.memory->collect_all();
				_ops.clear();
				_transfers.clear();
				for (auto& [id, t] : _textures)
					free_texture(t, false);				// the renderer of ImGui is already gone, and its descriptors with it
				_textures.clear();
				for (GpuBuffer* b : _buffers)
				{
					free_buffer(*b);
					delete b;
				}
				_buffers.clear();
				for (auto& [key, p] : _variants)
					vkDestroyPipeline(_info.device, p, nullptr);
				_variants.clear();
				for (Program* p : _programs)
					free_program(*p), delete p;
				_programs.clear();
				for (FrameResources& f : _frame)
				{
					_info.memory->destroy_buffer(f.uniforms);
					_info.memory->destroy_buffer(f.stream);
					_info.memory->destroy_buffer(f.arena);
					for (VkDescriptorPool p : f.pools)
						vkDestroyDescriptorPool(_info.device, p, nullptr);
					f = FrameResources();
				}
				drop_framebuffers();
				destroy_depth();
				if (_pass) vkDestroyRenderPass(_info.device, _pass, nullptr);
				for (auto& [key, s] : _samplers)
					vkDestroySampler(_info.device, s, nullptr);
				_samplers.clear();
				if (_uniform_pool) vkDestroyDescriptorPool(_info.device, _uniform_pool, nullptr);
				if (_pipeline_layout) vkDestroyPipelineLayout(_info.device, _pipeline_layout, nullptr);
				if (_uniform_layout) vkDestroyDescriptorSetLayout(_info.device, _uniform_layout, nullptr);
				if (_texture_layout) vkDestroyDescriptorSetLayout(_info.device, _texture_layout, nullptr);
				_pass = VK_NULL_HANDLE, _uniform_pool = VK_NULL_HANDLE, _pipeline_layout = VK_NULL_HANDLE;
				_uniform_layout = VK_NULL_HANDLE, _texture_layout = VK_NULL_HANDLE;
				_ready = false;
				_info = HostInfo();
			}

			// ---- Programs ----

			// The vertex shader of the dialect is completed for Vulkan: the depth range of OpenGL (-1..1) is brought to 0..1, and the size
			// of the points, which Vulkan leaves undefined, is 1 unless the shader sets it.
			static std::string complete_vertex(const std::string& source)
			{
				static const std::regex entry(R"(\bvoid\s+main\s*\(\s*(void)?\s*\))");
				std::smatch m;
				if (!std::regex_search(source, m, entry))
					return source;
				std::string text = source.substr(0, (size_t)m.position()) + "void app_main()" + source.substr((size_t)(m.position() + m.length()));
				text += "\nvoid main()\n{\n\tgl_PointSize = 1.0;\n\tapp_main();\n\tgl_Position.z = (gl_Position.z + gl_Position.w) * 0.5;\n}\n";
				return text;
			}

			scene::Program create_program(const std::string& vertex, const std::string& fragment, std::string* error) override
			{
				if (!init())
				{
					if (error) *error = "Vulkan device not ready";
					return 0;
				}
				std::vector<uint32_t> vs, fs;
				std::string log;
				if (!compile_spirv(ShaderStage::Vertex, complete_vertex(vertex), vs, log))
				{
					if (error) *error = "vertex shader: " + log;
					return 0;
				}
				if (!compile_spirv(ShaderStage::Fragment, fragment, fs, log))
				{
					if (error) *error = "fragment shader: " + log;
					return 0;
				}
				auto* program = new Program();
				const auto make = [&](const std::vector<uint32_t>& code, VkShaderModule& module)
				{
					VkShaderModuleCreateInfo info{ VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
					info.codeSize = code.size() * sizeof(uint32_t);
					info.pCode = code.data();
					return vkCreateShaderModule(_info.device, &info, nullptr, &module) == VK_SUCCESS;
				};
				if (!make(vs, program->vertex) || !make(fs, program->fragment))
				{
					free_program(*program);
					delete program;
					if (error) *error = "cannot create the shader modules";
					return 0;
				}
				_programs.insert(program);
				return (scene::Program)program;
			}

			void free_program(Program& p)
			{
				if (p.vertex) vkDestroyShaderModule(_info.device, p.vertex, nullptr);
				if (p.fragment) vkDestroyShaderModule(_info.device, p.fragment, nullptr);
				p = Program();
			}

			void destroy_program(scene::Program program) override
			{
				Program* p = (Program*)program;
				if (!p || !_programs.erase(p))
					return;
				// the pipelines made from it stay valid, a frame in flight may use them; the modules are only needed to make more
				_info.memory->defer(_host.host_submitted(), [this, p]() { free_program(*p); delete p; });
			}

			// ---- Pipelines ----

			scene::Pipeline create_pipeline(const scene::PipelineDesc& desc) override
			{
				_pipelines[++_last_pipeline] = desc;
				return _last_pipeline;
			}

			void destroy_pipeline(scene::Pipeline pipeline) override
			{
				if (!_pipelines.erase(pipeline))
					return;
				for (auto it = _variants.begin(); it != _variants.end();)
				{
					if (it->first.pipeline == pipeline)
					{
						const VkPipeline p = it->second;
						_info.memory->defer(_host.host_submitted(), [this, p]() { vkDestroyPipeline(_info.device, p, nullptr); });
						it = _variants.erase(it);
					}
					else
						++it;
				}
			}

			static VkPrimitiveTopology topology_of(scene::Primitive p)
			{
				switch (p)
				{
				case scene::Primitive::Points: return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
				case scene::Primitive::Lines: return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
				case scene::Primitive::LineStrip: return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
				case scene::Primitive::TriangleStrip: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
				default: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
				}
			}

			static VkFormat attribute_format(scene::AttributeType t)
			{
				switch (t)
				{
				case scene::AttributeType::Float: return VK_FORMAT_R32_SFLOAT;
				case scene::AttributeType::Vec2: return VK_FORMAT_R32G32_SFLOAT;
				case scene::AttributeType::Vec3: return VK_FORMAT_R32G32B32_SFLOAT;
				default: return VK_FORMAT_R32G32B32A32_SFLOAT;
				}
			}

			// The pipeline for a pipeline of the application with the primitive and the states of a draw; made once
			VkPipeline variant(const VariantKey& key)
			{
				const auto found = _variants.find(key);
				if (found != _variants.end())
					return found->second;
				const auto it = _pipelines.find(key.pipeline);
				if (it == _pipelines.end() || !it->second.program)
					return VK_NULL_HANDLE;
				const scene::PipelineDesc& desc = it->second;
				const Program* program = (const Program*)desc.program;

				VkPipelineShaderStageCreateInfo stages[2]{};
				stages[0] = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
				stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
				stages[0].module = program->vertex;
				stages[0].pName = "main";
				stages[1] = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
				stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
				stages[1].module = program->fragment;
				stages[1].pName = "main";

				VkVertexInputBindingDescription binding{ 0, desc.stride, VK_VERTEX_INPUT_RATE_VERTEX };
				std::vector<VkVertexInputAttributeDescription> attributes;
				for (const scene::Attribute& a : desc.attributes)
					attributes.push_back({ a.location, 0, attribute_format(a.type), a.offset });
				VkPipelineVertexInputStateCreateInfo input{ VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
				input.vertexBindingDescriptionCount = attributes.empty() ? 0 : 1;
				input.pVertexBindingDescriptions = &binding;
				input.vertexAttributeDescriptionCount = (uint32_t)attributes.size();
				input.pVertexAttributeDescriptions = attributes.data();

				VkPipelineInputAssemblyStateCreateInfo assembly{ VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
				assembly.topology = topology_of((scene::Primitive)key.primitive);
				VkPipelineViewportStateCreateInfo viewport{ VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
				viewport.viewportCount = viewport.scissorCount = 1;
				VkPipelineRasterizationStateCreateInfo raster{ VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
				raster.polygonMode = VK_POLYGON_MODE_FILL;
				raster.cullMode = VK_CULL_MODE_NONE;
				raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
				raster.lineWidth = 1.0f;
				VkPipelineMultisampleStateCreateInfo multisample{ VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
				multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
				VkPipelineDepthStencilStateCreateInfo depth{ VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
				depth.depthTestEnable = key.depth_test;
				depth.depthWriteEnable = key.depth_test && key.depth_write;		// without the test OpenGL does not write the depth either
				depth.depthCompareOp = VK_COMPARE_OP_LESS;
				VkPipelineColorBlendAttachmentState blend{};
				blend.blendEnable = key.blend;
				blend.srcColorBlendFactor = blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
				blend.dstColorBlendFactor = blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
				blend.colorBlendOp = blend.alphaBlendOp = VK_BLEND_OP_ADD;
				blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
				VkPipelineColorBlendStateCreateInfo colors{ VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
				colors.attachmentCount = 1;
				colors.pAttachments = &blend;
				const VkDynamicState dynamic_states[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
				VkPipelineDynamicStateCreateInfo dynamic{ VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
				dynamic.dynamicStateCount = 2;
				dynamic.pDynamicStates = dynamic_states;

				VkGraphicsPipelineCreateInfo info{ VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
				info.stageCount = 2;
				info.pStages = stages;
				info.pVertexInputState = &input;
				info.pInputAssemblyState = &assembly;
				info.pViewportState = &viewport;
				info.pRasterizationState = &raster;
				info.pMultisampleState = &multisample;
				info.pDepthStencilState = &depth;
				info.pColorBlendState = &colors;
				info.pDynamicState = &dynamic;
				info.layout = _pipeline_layout;
				info.renderPass = _pass;
				VkPipeline pipeline = VK_NULL_HANDLE;
				if (vkCreateGraphicsPipelines(_info.device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline) != VK_SUCCESS)
					pipeline = VK_NULL_HANDLE;
				_variants[key] = pipeline;
				return pipeline;
			}

			// ---- Frame resources ----

			// Before the CPU writes what a frame reads: the frame which used it before must be over
			void ready()
			{
				const int slot = _host.host_frame_slot();
				_host.host_prepare_frame();
				FrameResources& f = _frame[slot];
				if (slot != _slot || !f.ready)
				{
					_slot = slot;
					reset_slot(slot);
				}
				if (!f.ready)
				{
					f.ready = true;
					grow(f.uniforms, f.uniform_size, f.uniform_cursor, 256 * 1024 + uniform_max, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
					grow(f.stream, f.stream_size, f.stream_cursor, 1 << 20, stream_usage);
					grow(f.arena, f.arena_size, f.arena_cursor, 4 << 20, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
					VkDescriptorSetAllocateInfo alloc{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
					alloc.descriptorPool = _uniform_pool;
					alloc.descriptorSetCount = 1;
					alloc.pSetLayouts = &_uniform_layout;
					vkAllocateDescriptorSets(_info.device, &alloc, &f.uniform_set);
					point_uniform_set(f);
				}
			}

			// A frame begins: what its commands wrote is over. The staging buffer keeps the transfers which wait for a frame to be drawn.
			void reset_slot(int slot)
			{
				FrameResources& f = _frame[slot];
				f.uniform_cursor = f.stream_cursor = 0;
				for (const Transfer& t : _transfers)
					if (t.slot == slot)
						return;
				f.arena_cursor = 0;
			}

			void point_uniform_set(FrameResources& f)
			{
				VkDescriptorBufferInfo buffer{ f.uniforms.buffer, 0, uniform_max };
				VkWriteDescriptorSet write{ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
				write.dstSet = f.uniform_set;
				write.descriptorCount = 1;
				write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
				write.pBufferInfo = &buffer;
				vkUpdateDescriptorSets(_info.device, 1, &write, 0, nullptr);
			}

			// A host buffer of at least `wanted` bytes, which keeps what was written in the bigger one it replaces (the ranges already handed
			// out stay valid)
			void grow(Buffer& buffer, VkDeviceSize& size, VkDeviceSize cursor, VkDeviceSize wanted, VkBufferUsageFlags usage)
			{
				if (size >= wanted && buffer.buffer)
					return;
				Buffer bigger;
				const VkDeviceSize new_size = std::max<VkDeviceSize>(wanted, size * 2);
				if (!_info.memory->create_buffer(bigger, new_size, usage, Host::Write))
					return;
				if (buffer.buffer && buffer.map && cursor)
					std::memcpy(bigger.map, buffer.map, (size_t)std::min(cursor, size));
				if (buffer.buffer)
					_info.memory->defer_buffer(_host.host_submitted(), buffer);
				buffer = bigger;
				size = new_size;
			}

			FrameResources& current() { ready(); return _frame[_slot]; }

			// ---- Buffers ----

			scene::Buffer create_buffer(std::size_t bytes, const void* data, bool dynamic) override
			{
				if (!init() || !bytes)
					return 0;
				auto* b = new GpuBuffer();
				b->dynamic = dynamic;
				b->size = bytes;
				if (dynamic)
				{
					b->shadow.assign(bytes, 0);
					for (int i = 0; i < _frames; i++)
						if (!_info.memory->create_buffer(b->slots[i], bytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT, Host::Write))
						{
							free_buffer(*b);
							delete b;
							return 0;
						}
				}
				else if (!_info.memory->create_buffer(b->device, bytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, Host::None))
				{
					delete b;
					return 0;
				}
				_buffers.insert(b);
				if (data)
					update_buffer((scene::Buffer)b, 0, bytes, data);
				return (scene::Buffer)b;
			}

			void update_buffer(scene::Buffer buffer, std::size_t offset, std::size_t bytes, const void* data) override
			{
				GpuBuffer* b = (GpuBuffer*)buffer;
				if (!b || !data || !bytes || offset + bytes > b->size || !_buffers.count(b))
					return;
				if (b->dynamic)
				{
					std::memcpy(b->shadow.data() + offset, data, bytes);
					b->version++;
					return;
				}
				// a static buffer is changed by a copy at the start of the next frame
				FrameResources& f = current();
				const VkDeviceSize at = stage(f, data, bytes);
				if (at == UINT64_MAX)
					return;
				Transfer t;
				t.kind = Transfer::BufferData;
				t.buffer = b;
				t.offset = offset;
				t.bytes = bytes;
				t.arena_offset = at;
				t.slot = _slot;
				_transfers.push_back(t);
			}

			void free_buffer(GpuBuffer& b)
			{
				_info.memory->destroy_buffer(b.device);
				for (Buffer& s : b.slots)
					_info.memory->destroy_buffer(s);
			}

			void destroy_buffer(scene::Buffer buffer) override
			{
				GpuBuffer* b = (GpuBuffer*)buffer;
				if (!b || !_buffers.erase(b))
					return;
				_transfers.erase(std::remove_if(_transfers.begin(), _transfers.end(), [b](const Transfer& t) { return t.buffer == b; }), _transfers.end());
				// a frame in flight may still read it
				_info.memory->defer(_host.host_submitted(), [this, b]() { free_buffer(*b); delete b; });
			}

			// Copies data into the staging buffer of the frame; the offset in it, or UINT64_MAX
			VkDeviceSize stage(FrameResources& f, const void* data, std::size_t bytes)
			{
				const VkDeviceSize at = align_up(f.arena_cursor, 16);
				grow(f.arena, f.arena_size, f.arena_cursor, at + bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
				if (!f.arena.map || at + bytes > f.arena_size)
					return UINT64_MAX;
				std::memcpy((uint8_t*)f.arena.map + at, data, bytes);
				f.arena_cursor = at + bytes;
				f.arena_used = true;
				return at;
			}

			scene::StreamRange stream(const void* data, std::size_t bytes) override
			{
				if (!data || !bytes || !init())
					return scene::StreamRange();
				FrameResources& f = current();
				const VkDeviceSize at = align_up(f.stream_cursor, 16);
				grow(f.stream, f.stream_size, f.stream_cursor, at + bytes, stream_usage);
				if (!f.stream.map || at + bytes > f.stream_size)
					return scene::StreamRange();
				std::memcpy((uint8_t*)f.stream.map + at, data, bytes);
				f.stream_cursor = at + bytes;
				f.stream_used = true;
				scene::StreamRange range;
				range.buffer = stream_id;
				range.offset = (size_t)at;
				range.bytes = bytes;
				return range;
			}

			// ---- Textures ----

			static bool is_float(scene::TextureFormat f) { return f == scene::TextureFormat::R32F; }

			VkSampler sampler_for(scene::Filter filter, scene::Wrap wrap, bool mipmaps)
			{
				const int key = (int)filter | (int)wrap << 1 | (mipmaps ? 4 : 0);
				const auto it = _samplers.find(key);
				if (it != _samplers.end())
					return it->second;
				VkSamplerCreateInfo info{ VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
				info.magFilter = info.minFilter = filter == scene::Filter::Nearest ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
				info.mipmapMode = filter == scene::Filter::Nearest ? VK_SAMPLER_MIPMAP_MODE_NEAREST : VK_SAMPLER_MIPMAP_MODE_LINEAR;
				info.addressModeU = info.addressModeV = info.addressModeW = wrap == scene::Wrap::Repeat ? VK_SAMPLER_ADDRESS_MODE_REPEAT : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
				info.maxLod = mipmaps ? VK_LOD_CLAMP_NONE : 0.0f;
				VkSampler sampler = VK_NULL_HANDLE;
				vkCreateSampler(_info.device, &info, nullptr, &sampler);
				_samplers[key] = sampler;
				return sampler;
			}

			struct ImGuiScope
			{
				explicit ImGuiScope(ImGuiContext* main) : previous(ImGui::GetCurrentContext()) { if (main) ImGui::SetCurrentContext(main); }
				~ImGuiScope() { ImGui::SetCurrentContext(previous); }
				ImGuiContext* previous;
			};

			ImTextureID create_texture(int width, int height, scene::TextureFormat format, scene::Filter filter, scene::Wrap wrap, bool mipmaps, const void* data) override
			{
				if (width <= 0 || height <= 0 || !init())
					return 0;
				const bool floats = is_float(format);
				Texture t;
				t.floats = floats;
				t.format = floats ? VK_FORMAT_R32_SFLOAT : VK_FORMAT_R8G8B8A8_UNORM;
				t.width = width;
				t.height = height;
				VkFormatProperties properties;
				vkGetPhysicalDeviceFormatProperties(_info.physical, t.format, &properties);
				if (!(properties.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT))
					filter = scene::Filter::Nearest;					// 32-bit floats are not always filtered
				mipmaps = mipmaps && !floats && filter == scene::Filter::Linear;
				if (mipmaps)
					for (int s = std::max(width, height); s > 1; s /= 2)
						t.levels++;

				VkImageCreateInfo info{ VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
				info.imageType = VK_IMAGE_TYPE_2D;
				info.format = t.format;
				info.extent = { (uint32_t)width, (uint32_t)height, 1 };
				info.mipLevels = t.levels;
				info.arrayLayers = 1;
				info.samples = VK_SAMPLE_COUNT_1_BIT;
				info.tiling = VK_IMAGE_TILING_OPTIMAL;
				info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
				info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
				info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
				if (!_info.memory->create_image(info, t.image, t.allocation))
					return 0;
				VkImageViewCreateInfo view{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
				view.image = t.image;
				view.viewType = VK_IMAGE_VIEW_TYPE_2D;
				view.format = t.format;
				view.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, t.levels, 0, 1 };
				if (vkCreateImageView(_info.device, &view, nullptr, &t.view) != VK_SUCCESS)
				{
					_info.memory->destroy_image(t.image, t.allocation);
					return 0;
				}
				t.sampler = sampler_for(filter, wrap, mipmaps);
				{
					ImGuiScope scope(_info.main_context);
					t.imgui = IMGUI_APP_ADD_TEXTURE(t.sampler, t.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
				}
				const ImTextureID id = (ImTextureID)t.imgui;
				_textures[id] = t;

				// the first content: the data, or zeros; done at the start of the next frame
				if (data)
					upload(id, 0, 0, width, height, data, 0);
				else
				{
					Transfer clear;
					clear.kind = Transfer::ImageClear;
					clear.texture = id;
					_transfers.push_back(clear);
				}
				return id;
			}

			void upload(ImTextureID id, int x, int y, int width, int height, const void* data, int row_length)
			{
				const auto it = _textures.find(id);
				if (it == _textures.end())
					return;
				const size_t texel = it->second.floats ? 4 : 4;
				const size_t row = (size_t)width * texel;
				const size_t pitch = (size_t)(row_length > width ? row_length : width) * texel;
				FrameResources& f = current();
				// the rectangle is packed in the staging buffer: the copy then needs no row length
				const VkDeviceSize at = align_up(f.arena_cursor, 16);
				grow(f.arena, f.arena_size, f.arena_cursor, at + row * height, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
				if (!f.arena.map || at + row * height > f.arena_size)
					return;
				for (int r = 0; r < height; r++)
					std::memcpy((uint8_t*)f.arena.map + at + (size_t)r * row, (const uint8_t*)data + (size_t)r * pitch, row);
				f.arena_cursor = at + row * height;
				f.arena_used = true;
				Transfer t;
				t.kind = Transfer::ImageData;
				t.texture = id;
				t.x = x, t.y = y, t.width = width, t.height = height;
				t.arena_offset = at;
				t.slot = _slot;
				_transfers.push_back(t);
			}

			void update_texture(ImTextureID texture, int x, int y, int width, int height, const void* data, int row_length) override
			{
				if (!data || width <= 0 || height <= 0)
					return;
				const auto it = _textures.find(texture);
				if (it == _textures.end() || x < 0 || y < 0 || x + width > it->second.width || y + height > it->second.height)
					return;
				upload(texture, x, y, width, height, data, row_length);
			}

			void free_texture(Texture& t, bool with_imgui)
			{
				if (with_imgui && t.imgui)
				{
					ImGuiScope scope(_info.main_context);
					ImGui_ImplVulkan_RemoveTexture(t.imgui);
				}
				if (t.view)
					vkDestroyImageView(_info.device, t.view, nullptr);
				_info.memory->destroy_image(t.image, t.allocation);
				t = Texture();
			}

			void destroy_texture(ImTextureID texture) override
			{
				const auto it = _textures.find(texture);
				if (it == _textures.end() || texture == _dummy)
					return;
				Texture t = it->second;
				_textures.erase(it);
				_transfers.erase(std::remove_if(_transfers.begin(), _transfers.end(), [texture](const Transfer& x) { return x.texture == texture; }), _transfers.end());
				_info.memory->defer(_host.host_submitted(), [this, t]() mutable { free_texture(t, true); });
			}

			// ---- Context: the commands of the frame are listed ----

			int width() const override { return _width; }
			int height() const override { return _height; }

			void viewport(int x, int y, int w, int h) override
			{
				Op op;
				op.kind = Op::Viewport;
				op.x = x, op.y = y, op.width = w, op.height = h;
				_ops.push_back(op);
			}

			void clear_depth() override { Op op; op.kind = Op::ClearDepth; _ops.push_back(op); }

			void clear_color(float r, float g, float b, float a) override
			{
				Op op;
				op.kind = Op::ClearColor;
				op.color[0] = r, op.color[1] = g, op.color[2] = b, op.color[3] = a;
				_ops.push_back(op);
			}

			void bind_pipeline(scene::Pipeline pipeline) override
			{
				Op op;
				op.kind = Op::Pipeline;
				op.pipeline = pipeline;
				_ops.push_back(op);
				_bound = pipeline;
			}

			void set_uniforms(const void* data, std::size_t bytes) override
			{
				if (!data || !bytes || bytes > uniform_max)
					return;
				FrameResources& f = current();
				const VkDeviceSize at = align_up(f.uniform_cursor, _uniform_alignment);
				grow(f.uniforms, f.uniform_size, f.uniform_cursor, at + uniform_max, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
				if (!f.uniforms.map)
					return;
				if (f.uniforms.buffer != _uniform_buffer_seen[_slot])
				{
					point_uniform_set(f);								// a bigger buffer: the descriptor follows it
					_uniform_buffer_seen[_slot] = f.uniforms.buffer;
				}
				std::memcpy((uint8_t*)f.uniforms.map + at, data, bytes);
				f.uniform_cursor = at + bytes;
				f.uniforms_used = true;
				Op op;
				op.kind = Op::Uniforms;
				op.uniform_offset = at;
				_ops.push_back(op);
			}

			void bind_texture(int binding, ImTextureID texture) override
			{
				if (binding < 0 || binding >= sampler_bindings)
					return;
				Op op;
				op.kind = Op::Texture;
				op.binding = binding;
				op.texture = texture;
				_ops.push_back(op);
			}

			void submit(const scene::DrawCall& call) override
			{
				if (!_bound || !call.vertices || call.count <= 0)
					return;
				Op op;
				op.kind = Op::Draw;
				op.call = call;
				_ops.push_back(op);
			}

			void draw_vertices(int count) override
			{
				if (!_bound || count <= 0)
					return;
				Op op;
				op.kind = Op::DrawVertices;
				op.count = count;
				_ops.push_back(op);
			}

			// ---- Frame ----

			scene::Context* begin(GLFWwindow* window, const float clear[4]) override
			{
				if (!init())
					return nullptr;
				glfwGetFramebufferSize(window, &_width, &_height);
				ready();
				reset_slot(_slot);
				_ops.clear();
				_bound = 0;
				std::copy(clear, clear + 4, _clear);
				_active = true;
				viewport(0, 0, _width, _height);
				return this;
			}

			void draw_ui(GLFWwindow*, ImDrawData* data) override
			{
				_host.host_draw_frame(data, _clear);
				_active = false;
			}

			bool frame_active() const override { return _active; }
			void end_frame() override { _active = false; }

			void swapchain_changed() override { drop_framebuffers(); }

			// ---- Recording ----

			static void image_barrier(VkCommandBuffer c, VkImage image, VkImageLayout from, VkImageLayout to, uint32_t first, uint32_t levels,
				VkAccessFlags src_access, VkAccessFlags dst_access, VkPipelineStageFlags src_stage, VkPipelineStageFlags dst_stage)
			{
				VkImageMemoryBarrier b{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
				b.srcAccessMask = src_access;
				b.dstAccessMask = dst_access;
				b.oldLayout = from;
				b.newLayout = to;
				b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
				b.image = image;
				b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, first, levels, 0, 1 };
				vkCmdPipelineBarrier(c, src_stage, dst_stage, 0, 0, nullptr, 0, nullptr, 1, &b);
			}

			void run_transfers(VkCommandBuffer c, FrameResources& f)
			{
				if (_transfers.empty())
					return;
				const VkPipelineStageFlags shaders = VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
				bool buffers = false;
				for (const Transfer& t : _transfers)
					buffers |= t.kind == Transfer::BufferData;
				if (buffers)
				{
					VkMemoryBarrier before{ VK_STRUCTURE_TYPE_MEMORY_BARRIER };
					before.srcAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT;
					before.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
					vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &before, 0, nullptr, 0, nullptr);
				}
				for (const Transfer& t : _transfers)
				{
					if (t.kind == Transfer::BufferData)
					{
						VkBufferCopy copy{ t.arena_offset, t.offset, t.bytes };
						vkCmdCopyBuffer(c, _frame[t.slot].arena.buffer, t.buffer->device.buffer, 1, &copy);
						continue;
					}
					const auto it = _textures.find(t.texture);
					if (it == _textures.end())
						continue;
					Texture& tex = it->second;
					const bool fresh = tex.layout == VK_IMAGE_LAYOUT_UNDEFINED;
					image_barrier(c, tex.image, tex.layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, tex.levels,
						fresh ? 0 : VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
						fresh ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : shaders, VK_PIPELINE_STAGE_TRANSFER_BIT);
					if (t.kind == Transfer::ImageClear)
					{
						const VkClearColorValue zero{};
						const VkImageSubresourceRange range{ VK_IMAGE_ASPECT_COLOR_BIT, 0, tex.levels, 0, 1 };
						vkCmdClearColorImage(c, tex.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &range);
						image_barrier(c, tex.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, tex.levels,
							VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, shaders);
						tex.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
						continue;
					}
					VkBufferImageCopy copy{};
					copy.bufferOffset = t.arena_offset;
					copy.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
					copy.imageOffset = { t.x, t.y, 0 };
					copy.imageExtent = { (uint32_t)t.width, (uint32_t)t.height, 1 };
					vkCmdCopyBufferToImage(c, _frame[t.slot].arena.buffer, tex.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
					// the smaller sizes are made again from the first one
					int32_t w = tex.width, h = tex.height;
					for (uint32_t i = 1; i < tex.levels; i++)
					{
						image_barrier(c, tex.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, i - 1, 1,
							VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
						VkImageBlit blit{};
						blit.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, i - 1, 0, 1 };
						blit.srcOffsets[1] = { w, h, 1 };
						w = std::max(w / 2, 1), h = std::max(h / 2, 1);
						blit.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, i, 0, 1 };
						blit.dstOffsets[1] = { w, h, 1 };
						vkCmdBlitImage(c, tex.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, tex.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
						image_barrier(c, tex.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, i - 1, 1,
							VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, shaders);
					}
					image_barrier(c, tex.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, tex.levels - 1, 1,
						VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, shaders);
					tex.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
				}
				if (buffers)
				{
					VkMemoryBarrier after{ VK_STRUCTURE_TYPE_MEMORY_BARRIER };
					after.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
					after.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT;
					vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, 0, 1, &after, 0, nullptr, 0, nullptr);
				}
				_transfers.clear();
				(void)f;
			}

			// The render pass of the scene: colour and depth, both cleared. The colour is left for the pass of the interface.
			bool ensure_pass(VkFormat color)
			{
				if (_pass && _pass_format == color)
					return true;
				if (_pass)
				{
					vkDeviceWaitIdle(_info.device);
					drop_framebuffers();
					destroy_variants();
					vkDestroyRenderPass(_info.device, _pass, nullptr);
					_pass = VK_NULL_HANDLE;
				}
				_depth_format = VK_FORMAT_UNDEFINED;
				for (VkFormat want : { VK_FORMAT_D32_SFLOAT, VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_D16_UNORM })
				{
					VkFormatProperties p;
					vkGetPhysicalDeviceFormatProperties(_info.physical, want, &p);
					if (p.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)
					{
						_depth_format = want;
						break;
					}
				}
				if (_depth_format == VK_FORMAT_UNDEFINED)
					return false;
				VkAttachmentDescription attachments[2]{};
				attachments[0].format = color;
				attachments[0].samples = VK_SAMPLE_COUNT_1_BIT;
				attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
				attachments[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
				attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
				attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
				attachments[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
				attachments[0].finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
				attachments[1].format = _depth_format;
				attachments[1].samples = VK_SAMPLE_COUNT_1_BIT;
				attachments[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
				attachments[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
				attachments[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
				attachments[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
				attachments[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
				attachments[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
				VkAttachmentReference color_ref{ 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
				VkAttachmentReference depth_ref{ 1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
				VkSubpassDescription subpass{};
				subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
				subpass.colorAttachmentCount = 1;
				subpass.pColorAttachments = &color_ref;
				subpass.pDepthStencilAttachment = &depth_ref;
				// the image is acquired at the colour stage; the depth image is shared by the frames in flight: they follow each other
				VkSubpassDependency dependency{};
				dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
				dependency.dstSubpass = 0;
				dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
				dependency.dstStageMask = dependency.srcStageMask;
				dependency.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
				dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
				VkRenderPassCreateInfo info{ VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
				info.attachmentCount = 2;
				info.pAttachments = attachments;
				info.subpassCount = 1;
				info.pSubpasses = &subpass;
				info.dependencyCount = 1;
				info.pDependencies = &dependency;
				if (vkCreateRenderPass(_info.device, &info, nullptr, &_pass) != VK_SUCCESS)
					return false;
				_pass_format = color;
				return true;
			}

			void destroy_variants()
			{
				for (auto& [key, p] : _variants)
					if (p)
						vkDestroyPipeline(_info.device, p, nullptr);
				_variants.clear();
			}

			void destroy_depth()
			{
				if (_depth_view)
					vkDestroyImageView(_info.device, _depth_view, nullptr);
				if (_depth_image)
					_info.memory->destroy_image(_depth_image, _depth_allocation);
				_depth_view = VK_NULL_HANDLE, _depth_image = VK_NULL_HANDLE, _depth_allocation = nullptr;
				_depth_extent = {};
			}

			void drop_framebuffers()
			{
				if (!_info.device)
					return;
				for (auto& [view, framebuffer] : _framebuffers)
				{
					const VkFramebuffer f = framebuffer;
					_info.memory->defer(_host.host_submitted(), [this, f]() { vkDestroyFramebuffer(_info.device, f, nullptr); });
				}
				_framebuffers.clear();
			}

			bool ensure_depth(VkExtent2D extent)
			{
				if (_depth_view && _depth_extent.width == extent.width && _depth_extent.height == extent.height)
					return true;
				vkDeviceWaitIdle(_info.device);
				drop_framebuffers();
				destroy_depth();
				VkImageCreateInfo info{ VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
				info.imageType = VK_IMAGE_TYPE_2D;
				info.format = _depth_format;
				info.extent = { extent.width, extent.height, 1 };
				info.mipLevels = info.arrayLayers = 1;
				info.samples = VK_SAMPLE_COUNT_1_BIT;
				info.tiling = VK_IMAGE_TILING_OPTIMAL;
				info.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
				info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
				info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
				if (!_info.memory->create_image(info, _depth_image, _depth_allocation))
					return false;
				VkImageViewCreateInfo view{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
				view.image = _depth_image;
				view.viewType = VK_IMAGE_VIEW_TYPE_2D;
				view.format = _depth_format;
				const bool stencil = _depth_format == VK_FORMAT_D24_UNORM_S8_UINT;
				view.subresourceRange = { (VkImageAspectFlags)(VK_IMAGE_ASPECT_DEPTH_BIT | (stencil ? VK_IMAGE_ASPECT_STENCIL_BIT : 0)), 0, 1, 0, 1 };
				if (vkCreateImageView(_info.device, &view, nullptr, &_depth_view) != VK_SUCCESS)
					return false;
				_depth_extent = extent;
				return true;
			}

			VkFramebuffer framebuffer(VkImageView color, VkExtent2D extent)
			{
				const auto it = _framebuffers.find(color);
				if (it != _framebuffers.end())
					return it->second;
				const VkImageView views[2] = { color, _depth_view };
				VkFramebufferCreateInfo info{ VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
				info.renderPass = _pass;
				info.attachmentCount = 2;
				info.pAttachments = views;
				info.width = extent.width;
				info.height = extent.height;
				info.layers = 1;
				VkFramebuffer framebuffer = VK_NULL_HANDLE;
				vkCreateFramebuffer(_info.device, &info, nullptr, &framebuffer);
				_framebuffers[color] = framebuffer;
				return framebuffer;
			}

			VkBuffer resolve(FrameResources& f, scene::Buffer id)
			{
				if (id == stream_id)
					return f.stream.buffer;
				GpuBuffer* b = (GpuBuffer*)id;
				if (!b || !_buffers.count(b))
					return VK_NULL_HANDLE;
				if (!b->dynamic)
					return b->device.buffer;
				Buffer& copy = b->slots[_slot];
				if (b->slot_version[_slot] != b->version)
				{
					// the frame which read this copy is over: it is brought up to date
					std::memcpy(copy.map, b->shadow.data(), b->size);
					_info.memory->flush(copy);
					b->slot_version[_slot] = b->version;
				}
				return copy.buffer;
			}

			VkDescriptorSet texture_set(FrameResources& f, const ImTextureID textures[sampler_bindings])
			{
				VkDescriptorSet set = VK_NULL_HANDLE;
				for (int attempt = 0; attempt < 2 && !set; attempt++)
				{
					if (f.pool >= f.pools.size())
					{
						VkDescriptorPoolSize size{ VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 512u * sampler_bindings };
						VkDescriptorPoolCreateInfo pool{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
						pool.maxSets = 512;
						pool.poolSizeCount = 1;
						pool.pPoolSizes = &size;
						VkDescriptorPool created = VK_NULL_HANDLE;
						if (vkCreateDescriptorPool(_info.device, &pool, nullptr, &created) != VK_SUCCESS)
							return VK_NULL_HANDLE;
						f.pools.push_back(created);
					}
					VkDescriptorSetAllocateInfo alloc{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
					alloc.descriptorPool = f.pools[f.pool];
					alloc.descriptorSetCount = 1;
					alloc.pSetLayouts = &_texture_layout;
					if (vkAllocateDescriptorSets(_info.device, &alloc, &set) != VK_SUCCESS)
					{
						set = VK_NULL_HANDLE;
						f.pool++;							// this pool is full: the next one
					}
				}
				if (!set)
					return VK_NULL_HANDLE;
				VkDescriptorImageInfo images[sampler_bindings];
				VkWriteDescriptorSet writes[sampler_bindings];
				for (int i = 0; i < sampler_bindings; i++)
				{
					auto it = _textures.find(textures[i]);
					if (it == _textures.end())
						it = _textures.find(_dummy);
					images[i] = { it->second.sampler, it->second.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
					writes[i] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
					writes[i].dstSet = set;
					writes[i].dstBinding = (uint32_t)i;
					writes[i].descriptorCount = 1;
					writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
					writes[i].pImageInfo = &images[i];
				}
				vkUpdateDescriptorSets(_info.device, sampler_bindings, writes, 0, nullptr);
				return set;
			}

			bool record(VkCommandBuffer c, VkImageView color_view, VkExtent2D extent, int slot) override
			{
				_slot = slot;
				FrameResources& f = _frame[slot];
				for (VkDescriptorPool p : f.pools)
					vkResetDescriptorPool(_info.device, p, 0);
				f.pool = 0;
				_info.color_format = _host.host_info().color_format;
				if (!ensure_pass(_info.color_format) || !ensure_depth(extent))
					return false;
				// what the CPU wrote must be visible to the card
				if (f.uniforms_used) _info.memory->flush(f.uniforms);
				if (f.stream_used) _info.memory->flush(f.stream);
				if (f.arena_used) _info.memory->flush(f.arena);
				f.uniforms_used = f.stream_used = f.arena_used = false;
				run_transfers(c, f);

				VkClearValue clears[2]{};
				std::copy(_clear, _clear + 4, clears[0].color.float32);
				clears[1].depthStencil = { 1.0f, 0 };
				VkRenderPassBeginInfo begin{ VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
				begin.renderPass = _pass;
				begin.framebuffer = framebuffer(color_view, extent);
				begin.renderArea.extent = extent;
				begin.clearValueCount = 2;
				begin.pClearValues = clears;
				vkCmdBeginRenderPass(c, &begin, VK_SUBPASS_CONTENTS_INLINE);

				// the state while the commands are replayed
				VkPipeline bound = VK_NULL_HANDLE;
				scene::Pipeline pipeline = 0;
				ImTextureID textures[sampler_bindings] = {};
				bool textures_dirty = true;
				VkDescriptorSet textures_set = VK_NULL_HANDLE;
				VkDeviceSize uniform_offset = 0;
				bool uniforms_bound = false;
				scene::DrawOptions none;

				const auto set_viewport = [&](int x, int y, int w, int h)
				{
					// OpenGL gives the origin at the bottom left; Vulkan starts at the top and, with a negative height, turns y up
					const int top = (int)extent.height - y - h;
					VkViewport v{ (float)x, (float)(top + h), (float)w, (float)-h, 0.0f, 1.0f };
					VkRect2D scissor{ { std::max(x, 0), std::max(top, 0) }, { (uint32_t)std::max(w, 0), (uint32_t)std::max(h, 0) } };
					vkCmdSetViewport(c, 0, 1, &v);
					vkCmdSetScissor(c, 0, 1, &scissor);
				};
				set_viewport(0, 0, (int)extent.width, (int)extent.height);

				for (const Op& op : _ops)
				{
					switch (op.kind)
					{
					case Op::Viewport:
						set_viewport(op.x, op.y, op.width, op.height);
						break;
					case Op::ClearDepth:
					{
						VkClearAttachment attachment{ VK_IMAGE_ASPECT_DEPTH_BIT, 0, {} };
						attachment.clearValue.depthStencil = { 1.0f, 0 };
						const VkClearRect rect{ { { 0, 0 }, extent }, 0, 1 };
						vkCmdClearAttachments(c, 1, &attachment, 1, &rect);
						break;
					}
					case Op::ClearColor:
					{
						VkClearAttachment attachment{ VK_IMAGE_ASPECT_COLOR_BIT, 0, {} };
						std::copy(op.color, op.color + 4, attachment.clearValue.color.float32);
						const VkClearRect rect{ { { 0, 0 }, extent }, 0, 1 };
						vkCmdClearAttachments(c, 1, &attachment, 1, &rect);
						break;
					}
					case Op::Pipeline:
						pipeline = op.pipeline;
						bound = VK_NULL_HANDLE;
						break;
					case Op::Uniforms:
						uniform_offset = op.uniform_offset;
						uniforms_bound = true;
						break;
					case Op::Texture:
						textures[op.binding] = op.texture;
						textures_dirty = true;
						break;
					case Op::Draw:
					case Op::DrawVertices:
					{
						const auto it = _pipelines.find(pipeline);
						if (it == _pipelines.end())
							break;
						const scene::DrawOptions& options = op.kind == Op::Draw ? op.call.options : none;
						VariantKey key;
						key.pipeline = pipeline;
						key.primitive = (int)(op.kind == Op::Draw && op.call.primitive ? *op.call.primitive : it->second.primitive);
						key.blend = options.blend ? *options.blend : it->second.blend;
						key.depth_test = options.depth_test ? *options.depth_test : it->second.depth_test;
						key.depth_write = options.depth_write ? *options.depth_write : it->second.depth_write;
						const VkPipeline pipe = variant(key);
						if (!pipe)
							break;
						if (pipe != bound)
						{
							vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
							bound = pipe;
						}
						if (uniforms_bound)
						{
							const uint32_t offset = (uint32_t)uniform_offset;
							vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, _pipeline_layout, 0, 1, &f.uniform_set, 1, &offset);
						}
						if (textures_dirty || !textures_set)
						{
							textures_set = texture_set(f, textures);
							textures_dirty = false;
						}
						if (textures_set)
							vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, _pipeline_layout, 1, 1, &textures_set, 0, nullptr);
						if (op.kind == Op::DrawVertices)
						{
							vkCmdDraw(c, (uint32_t)op.count, 1, 0, 0);
							break;
						}
						const scene::DrawCall& call = op.call;
						const VkBuffer vertices = resolve(f, call.vertices);
						if (!vertices)
							break;
						const VkDeviceSize vertex_offset = call.vertex_offset;
						vkCmdBindVertexBuffers(c, 0, 1, &vertices, &vertex_offset);
						if (call.indices)
						{
							const VkBuffer indices = resolve(f, call.indices);
							if (!indices)
								break;
							vkCmdBindIndexBuffer(c, indices, call.index_offset, call.index_type == scene::IndexType::U16 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
							vkCmdDrawIndexed(c, (uint32_t)call.count, 1, (uint32_t)call.first, 0, 0);
						}
						else
							vkCmdDraw(c, (uint32_t)call.count, 1, (uint32_t)call.first, 0);
						break;
					}
					}
				}
				vkCmdEndRenderPass(c);
				return true;
			}

		private:
			SceneHost& _host;
			HostInfo _info;
			bool _ready = false, _active = false;
			int _frames = 2, _slot = 0;
			int _width = 0, _height = 0;
			float _clear[4] = { 0, 0, 0, 1 };

			VkDescriptorSetLayout _uniform_layout = VK_NULL_HANDLE, _texture_layout = VK_NULL_HANDLE;
			VkPipelineLayout _pipeline_layout = VK_NULL_HANDLE;
			VkDescriptorPool _uniform_pool = VK_NULL_HANDLE;
			VkDeviceSize _uniform_alignment = 256;
			VkBuffer _uniform_buffer_seen[max_frames] = {};

			FrameResources _frame[max_frames];
			std::vector<Op> _ops;
			std::vector<Transfer> _transfers;
			scene::Pipeline _bound = 0, _last_pipeline = 0;

			std::unordered_map<scene::Pipeline, scene::PipelineDesc> _pipelines;
			std::unordered_map<VariantKey, VkPipeline, VariantHash> _variants;
			std::unordered_set<Program*> _programs;
			std::unordered_set<GpuBuffer*> _buffers;
			std::unordered_map<ImTextureID, Texture> _textures;
			std::unordered_map<int, VkSampler> _samplers;
			ImTextureID _dummy = 0;

			VkRenderPass _pass = VK_NULL_HANDLE;
			VkFormat _pass_format = VK_FORMAT_UNDEFINED, _depth_format = VK_FORMAT_UNDEFINED;
			VkImage _depth_image = VK_NULL_HANDLE;
			VmaAllocation _depth_allocation = nullptr;
			VkImageView _depth_view = VK_NULL_HANDLE;
			VkExtent2D _depth_extent{};
			std::unordered_map<VkImageView, VkFramebuffer> _framebuffers;
		};
	}

	std::unique_ptr<SceneDevice> make_vk_scene(SceneHost& host, SceneRecorder*& recorder)
	{
		auto scene = std::make_unique<VkScene>(host);
		recorder = scene.get();
		return scene;
	}
}

#endif
