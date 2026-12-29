// imgui-app - Copyright (C) 2026 Thomas Gourgnier - SPDX-License-Identifier: MIT

// imgui-app - GLSL to SPIR-V with glslang

#include "spirv.h"

#ifdef IMGUI_APP_HAS_GLSLANG
#include <glslang/Public/ShaderLang.h>
#include <SPIRV/GlslangToSpv.h>
#include <mutex>

namespace imgui_app
{
	namespace
	{
		// Limits of a modern card: what the shaders of the scene layer may use. The compiler checks the sources against them.
		const TBuiltInResource& limits()
		{
			static const TBuiltInResource r = []
			{
				TBuiltInResource t{};
				t.maxLights = 32; t.maxClipPlanes = 6; t.maxTextureUnits = 32; t.maxTextureCoords = 32; t.maxVertexAttribs = 64;
				t.maxVertexUniformComponents = 4096; t.maxVaryingFloats = 64; t.maxVertexTextureImageUnits = 32;
				t.maxCombinedTextureImageUnits = 80; t.maxTextureImageUnits = 32; t.maxFragmentUniformComponents = 4096;
				t.maxDrawBuffers = 32; t.maxVertexUniformVectors = 128; t.maxVaryingVectors = 8; t.maxFragmentUniformVectors = 16;
				t.maxVertexOutputVectors = 16; t.maxFragmentInputVectors = 15; t.minProgramTexelOffset = -8; t.maxProgramTexelOffset = 7;
				t.maxClipDistances = 8; t.maxComputeWorkGroupCountX = 65535; t.maxComputeWorkGroupCountY = 65535;
				t.maxComputeWorkGroupCountZ = 65535; t.maxComputeWorkGroupSizeX = 1024; t.maxComputeWorkGroupSizeY = 1024;
				t.maxComputeWorkGroupSizeZ = 64; t.maxComputeUniformComponents = 1024; t.maxComputeTextureImageUnits = 16;
				t.maxComputeImageUniforms = 8; t.maxComputeAtomicCounters = 8; t.maxComputeAtomicCounterBuffers = 1;
				t.maxVaryingComponents = 60; t.maxVertexOutputComponents = 64; t.maxGeometryInputComponents = 64;
				t.maxGeometryOutputComponents = 128; t.maxFragmentInputComponents = 128; t.maxImageUnits = 8;
				t.maxCombinedImageUnitsAndFragmentOutputs = 8; t.maxCombinedShaderOutputResources = 8; t.maxImageSamples = 0;
				t.maxVertexImageUniforms = 0; t.maxTessControlImageUniforms = 0; t.maxTessEvaluationImageUniforms = 0;
				t.maxGeometryImageUniforms = 0; t.maxFragmentImageUniforms = 8; t.maxCombinedImageUniforms = 8;
				t.maxGeometryTextureImageUnits = 16; t.maxGeometryOutputVertices = 256; t.maxGeometryTotalOutputComponents = 1024;
				t.maxGeometryUniformComponents = 1024; t.maxGeometryVaryingComponents = 64; t.maxTessControlInputComponents = 128;
				t.maxTessControlOutputComponents = 128; t.maxTessControlTextureImageUnits = 16; t.maxTessControlUniformComponents = 1024;
				t.maxTessControlTotalOutputComponents = 4096; t.maxTessEvaluationInputComponents = 128;
				t.maxTessEvaluationOutputComponents = 128; t.maxTessEvaluationTextureImageUnits = 16;
				t.maxTessEvaluationUniformComponents = 1024; t.maxTessPatchComponents = 120; t.maxPatchVertices = 32;
				t.maxTessGenLevel = 64; t.maxViewports = 16; t.maxVertexAtomicCounters = 0; t.maxTessControlAtomicCounters = 0;
				t.maxTessEvaluationAtomicCounters = 0; t.maxGeometryAtomicCounters = 0; t.maxFragmentAtomicCounters = 8;
				t.maxCombinedAtomicCounters = 8; t.maxAtomicCounterBindings = 1; t.maxVertexAtomicCounterBuffers = 0;
				t.maxTessControlAtomicCounterBuffers = 0; t.maxTessEvaluationAtomicCounterBuffers = 0;
				t.maxGeometryAtomicCounterBuffers = 0; t.maxFragmentAtomicCounterBuffers = 1; t.maxCombinedAtomicCounterBuffers = 1;
				t.maxAtomicCounterBufferSize = 16384; t.maxTransformFeedbackBuffers = 4; t.maxTransformFeedbackInterleavedComponents = 64;
				t.maxCullDistances = 8; t.maxCombinedClipAndCullDistances = 8; t.maxSamples = 4;
				t.limits.nonInductiveForLoops = true; t.limits.whileLoops = true; t.limits.doWhileLoops = true;
				t.limits.generalUniformIndexing = true; t.limits.generalAttributeMatrixVectorIndexing = true;
				t.limits.generalVaryingIndexing = true; t.limits.generalSamplerIndexing = true; t.limits.generalVariableIndexing = true;
				t.limits.generalConstantMatrixVectorIndexing = true;
				return t;
			}();
			return r;
		}

		void initialize()
		{
			static std::once_flag once;
			std::call_once(once, [] { glslang::InitializeProcess(); });
		}
	}

	bool spirv_available() { return true; }
	std::string spirv_version() { return glslang::GetEsslVersionString(); }

	bool compile_spirv(ShaderStage stage, const std::string& source, std::vector<std::uint32_t>& spirv, std::string& error)
	{
		initialize();
		const EShLanguage language = stage == ShaderStage::Vertex ? EShLangVertex : stage == ShaderStage::Fragment ? EShLangFragment : EShLangCompute;
		glslang::TShader shader(language);
		const char* text = source.c_str();
		shader.setStrings(&text, 1);
		shader.setEnvInput(glslang::EShSourceGlsl, language, glslang::EShClientVulkan, 450);
		shader.setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_1);
		shader.setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_3);
		const EShMessages messages = (EShMessages)(EShMsgSpvRules | EShMsgVulkanRules);
		if (!shader.parse(&limits(), 450, false, messages))
		{
			error = std::string(shader.getInfoLog()) + shader.getInfoDebugLog();
			return false;
		}
		glslang::TProgram program;
		program.addShader(&shader);
		if (!program.link(messages))
		{
			error = std::string(program.getInfoLog()) + program.getInfoDebugLog();
			return false;
		}
		glslang::GlslangToSpv(*program.getIntermediate(language), spirv);
		return !spirv.empty();
	}
}
#else
namespace imgui_app
{
	bool spirv_available() { return false; }
	std::string spirv_version() { return std::string(); }

	bool compile_spirv(ShaderStage, const std::string&, std::vector<std::uint32_t>&, std::string& error)
	{
		error = "built without glslang (IMGUI_APP_GLSLANG)";
		return false;
	}
}
#endif
