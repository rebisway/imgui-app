// imgui-app - Copyright (C) 2026 Thomas Gourgnier - SPDX-License-Identifier: MIT

// imgui-app - the functions of imgui_app_scene.h, forwarded to the scene device of the backend of run().

#include "backend.h"

namespace imgui_app::scene
{
	static SceneDevice* device()
	{
		Backend* b = backend();
		return b ? b->scene_device() : nullptr;
	}

	Program create_program(const std::string& vertex_source, const std::string& fragment_source, std::string* error)
	{
		SceneDevice* d = device();
		if (!d && error)
			*error = "no scene device";
		return d ? d->create_program(vertex_source, fragment_source, error) : 0;
	}
	void destroy_program(Program program) { if (SceneDevice* d = device()) d->destroy_program(program); }

	Pipeline create_pipeline(const PipelineDesc& desc) { SceneDevice* d = device(); return d ? d->create_pipeline(desc) : 0; }
	void destroy_pipeline(Pipeline pipeline) { if (SceneDevice* d = device()) d->destroy_pipeline(pipeline); }

	Buffer create_buffer(std::size_t bytes, const void* data, bool dynamic) { SceneDevice* d = device(); return d ? d->create_buffer(bytes, data, dynamic) : 0; }
	void update_buffer(Buffer buffer, std::size_t offset, std::size_t bytes, const void* data) { if (SceneDevice* d = device()) d->update_buffer(buffer, offset, bytes, data); }
	void destroy_buffer(Buffer buffer) { if (SceneDevice* d = device()) d->destroy_buffer(buffer); }

	ImTextureID create_texture(int width, int height, TextureFormat format, Filter filter, Wrap wrap, bool mipmaps, const void* data)
	{
		SceneDevice* d = device();
		return d ? d->create_texture(width, height, format, filter, wrap, mipmaps, data) : 0;
	}
	void update_texture(ImTextureID texture, int x, int y, int width, int height, const void* data, int row_length)
	{
		if (SceneDevice* d = device())
			d->update_texture(texture, x, y, width, height, data, row_length);
	}
	void destroy_texture(ImTextureID texture) { if (SceneDevice* d = device()) d->destroy_texture(texture); }
}
