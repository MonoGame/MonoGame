// MonoGame - Copyright (C) MonoGame Foundation, Inc
// This file is subject to the terms and conditions defined in
// file 'LICENSE.txt', which is part of this source code package.

#include "shader_profiles.h"
#include "pipeline_logger.h"
#include "shader_types.h"
#include "std_helpers.h"
#include "memstream.h"

#include <vulkan/vulkan_core.h>

#include <slang.h>
#include <memory>
#include <string>
#include <map>

#ifdef _WIN32
#include <combaseapi.h>
#endif

// Stuff for COM light DXC API.
#ifndef STDMETHODCALLTYPE
#define STDMETHODCALLTYPE
#endif
#ifndef STDMETHODVCALLTYPE
#define STDMETHODVCALLTYPE
#endif
#ifndef STDAPICALLTYPE
#define STDAPICALLTYPE
#endif
#ifndef Interface
#define Interface struct
#endif

#include <dxcapi_static.h>

#include <spirv_reflect.h>


template <typename T>
class DxcPtr
{
private:
	T* _ptr;

public:
	DxcPtr() noexcept
	{
		_ptr = nullptr;
	}

	DxcPtr(T* ptr) noexcept
	{
		_ptr = ptr;
	}

	DxcPtr(const DxcPtr& p) = delete;
	DxcPtr& operator=(const DxcPtr&) = delete;

	~DxcPtr()
	{
		if (_ptr)
			_ptr->Release();
	}

	operator T*() noexcept
	{
		return _ptr;
	}

	T* operator ->() noexcept
	{
		return _ptr;
	}

	operator T**() noexcept
	{
		return &_ptr;
	}

	operator bool () noexcept
	{
		return _ptr != nullptr;
	}


	// Called from COM calls that will assign a new ptr.
	T** ppv()
	{
		// Release first.
		if (_ptr)
			_ptr->Release();

		return &_ptr;
	}

	DxcPtr& operator=(T* ptr)
	{
		if (_ptr)
			_ptr->Release();
		_ptr = ptr;
	}

	bool operator == (std::nullptr_t) noexcept
	{
		return _ptr == nullptr;
	}

	bool operator != (std::nullptr_t) noexcept
	{
		return _ptr != nullptr;
	}
};

class VulkanShaderProfile : public ShaderProfile
{
protected:
	bool _initialized = false;
	DxcPtr<IDxcUtils> _utils;
	DxcPtr<IDxcCompiler3> _compiler;
	DxcPtr<IDxcContainerBuilder> _builder;

	bool Initialize();

public:

	VulkanShaderProfile() {}
	virtual ~VulkanShaderProfile();

	bool Supports(const char* profileOrPlatform) const
	{
		if (iequals(profileOrPlatform, "Vulkan"))
			return true;

		if (iequals(profileOrPlatform, "DesktopVK"))
			return true;

		return false;
	}

	const char* Defines() const { return "SM6\0VULKAN\0\0"; }
	uint8_t GetProfileId() const { return 80; }
	int SlangCompileTarget() const { return SLANG_HLSL; }
	const char* SlangTargetProfile() const { return "sm_6_0"; }

	bool Compile(
		const std::string& filename,
		Shader& shader,
		PipelineLogger& log);
};


REGISTER_SHADER_PROFILE(VulkanShaderProfile);


bool VulkanShaderProfile::Initialize()
{
	if (_initialized)
		return true;

	// Initialze the shared parts of DXC once.

	HRESULT hr;

	hr = DxcCreateInstance(CLSID_DxcUtils, IID_PPV_ARGS(_utils.ppv()));
	if (FAILED(hr))
		return false;

	hr = DxcCreateInstance(CLSID_DxcCompiler, IID_PPV_ARGS(_compiler.ppv()));
	if (FAILED(hr))
		return false;

	DxcCreateInstance(CLSID_DxcContainerBuilder, IID_PPV_ARGS(_builder.ppv()));
	if (FAILED(hr))
		return false;
	
	_initialized = true;
	return true;
}

VulkanShaderProfile::~VulkanShaderProfile()
{
}

static std::string DeslangIdentifier(std::string identifier)
{
	// Slang adds a `_0` or other index to the end of
	// member names so we scrub them here.					
	identifier.resize(identifier.find_last_of('_'));
	return identifier;
}

bool VulkanShaderProfile::Compile(
	const std::string& filename,
	Shader& shader,
	PipelineLogger& log)
{
	if (!Initialize())
	{
		log.error("Failed to initialize DXC.");
		return false;
	}

	HRESULT hr;

	DxcBuffer source_buffer;
	source_buffer.Ptr = shader.source.c_str();
	source_buffer.Size = shader.source.length();
	source_buffer.Encoding = DXC_CP_UTF8;

	std::wstring name(filename.cbegin(), filename.cend());
	std::wstring entry(shader.entrypoint.cbegin(), shader.entrypoint.cend());
	std::wstring profile;
	std::wstring symbol_path;

	std::string type_string;

	switch(shader.type)
	{
	default:
		log.error("Unknown shader type: ", (int)shader.type);
		return false;
	case ShaderType::Vertex:
		profile = L"vs_6_0";
		type_string = "_vs";
		break;
	case ShaderType::Pixel:
		profile = L"ps_6_0";
		type_string = "_ps";
		break;
	}

	std::vector<LPCWSTR> arguments;
	arguments.push_back(name.c_str());
	arguments.push_back(L"-T"); arguments.push_back(profile.c_str());

	// The MG runtime expects the entry point for Vulkan
	// shaders to be called "main".  We use a macro to rename
	// it here which should work in all cases.
	std::wstring entry_rename = entry + L"=main";
	arguments.push_back(L"-D"); arguments.push_back(entry_rename.c_str());
	arguments.push_back(L"-E"); arguments.push_back(L"main");

	// We're building for SPIRV
	arguments.push_back(L"-spirv");

	// TODO: Why exactly?
	arguments.push_back(L"-fvk-use-dx-layout");


	if (shader.type == ShaderType::Vertex)
	{
		arguments.push_back(L"-fvk-invert-y");
		arguments.push_back(L"-fvk-use-dx-position-w");
	}
	else
	{
		// Move pixel shaders into the second descriptor
		// to avoid overlapping bindings between the vertex
		// and pixel stages.
		arguments.push_back(L"-auto-binding-space 1");
	}

	// Offset the texture/sampler slots?
	const int SlotOffset = 32;
	arguments.push_back(L"-fvk-t-shift"); arguments.push_back(L"32"); arguments.push_back(L"all");
	arguments.push_back(L"-fvk-s-shift"); arguments.push_back(L"32"); arguments.push_back(L"all");

	// Pack matrix data in column-major order.
	//arguments.push_back(L"-Zpc");

	// Enable debug vs release build features.
	if (shader.debug)
	{
		arguments.push_back(L"-Zi");

		/*
		std::string debug_path = "\"";
		debug_path += shader.debug_symbol_path;
		debug_path += "\\";
		debug_path += get_filename_without_extension(filename);
		debug_path += "_";
		debug_path += shader.entrypoint;
		debug_path += type_string;
		debug_path += ".pdb\"";

		symbol_path = std::wstring(debug_path.begin(), debug_path.end());

		arguments.push_back(L"-Fd"); arguments.push_back(symbol_path.c_str());
		*/
	} 
	else
	{
		// Full optimization.
		arguments.push_back(L"-O3");

		// Strip all debug info from the shader.
		arguments.push_back(L"-Qstrip_debug");
	}

	DxcPtr<IDxcResult> result;

	// Compile the shader once to get the runtime binary.
	{
		hr = _compiler->Compile(
			&source_buffer,
			arguments.data(),
			static_cast<UINT32>(arguments.size()),
			nullptr,
			IID_PPV_ARGS(result.ppv())
		);

		if (FAILED(hr))
		{
			log.error("DXC Compile failed: ", hr);
			return false;
		}

		DxcPtr<IDxcBlobUtf8> errors;
		hr = result->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(errors.ppv()), nullptr);
		if (SUCCEEDED(hr) && errors)
		{
			if (errors->GetStringLength() > 0)
				log.info(errors->GetStringPointer());

		}

		// Be sure we didn't fail compiling.
		HRESULT status;
		hr = result->GetStatus(&status);
		if (FAILED(hr))
		{
			log.error("DXC GetStatus failed: ", hr);
			return false;
		}
		if (FAILED(status))
		{
			log.error("Failed to compile shader: ", status);
			return false;
		}

		// Gather the shader binary blob.
		{
			DxcPtr<IDxcBlob> blob;
			hr = result->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(blob.ppv()), nullptr);
			if (FAILED(hr))
			{
				log.error("DXC GetOutput failed: ", hr);
				return false;
			}

			shader.binary.resize(blob->GetBufferSize());
			memcpy(shader.binary.data(), blob->GetBufferPointer(), shader.binary.size());
		}
	}

	// Now we compile the shader again with reflection info.
	std::vector<uint8_t> reflect_binary;
	{
		arguments.push_back(L"-fspv-reflect");

		// Compile the shader and gather relection info.
		hr = _compiler->Compile(
			&source_buffer,
			arguments.data(),
			static_cast<UINT32>(arguments.size()),
			nullptr,
			IID_PPV_ARGS(result.ppv())
		);

		if (FAILED(hr))
		{
			log.error("DXC Compile failed: ", hr);
			return false;
		}

		// Be sure we didn't fail compiling.
		HRESULT status;
		hr = result->GetStatus(&status);
		if (FAILED(hr))
		{
			log.error("DXC GetStatus failed: ", hr);
			return false;
		}
		if (FAILED(status))
		{
			log.error("Failed to compile shader: ", status);
			return false;
		}

		// Gather the shader binary blob which includes spirv reflection.
		{
			DxcPtr<IDxcBlob> blob;
			hr = result->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(blob.ppv()), nullptr);
			if (FAILED(hr))
			{
				log.error("DXC GetOutput failed: ", hr);
				return false;
			}

			reflect_binary.resize(blob->GetBufferSize());
			memcpy(reflect_binary.data(), blob->GetBufferPointer(), reflect_binary.size());
		}
	}

	// Gather shader reflection information.
	uint32_t uniformSlots = 0;
	uint32_t textureSlots = 0;
	uint32_t samplerSlots = 0;
	uint32_t textureTypes[16] = { 0 };
	std::vector<VkDescriptorSetLayoutBinding> sbindings;
	{
		class Module : public SpvReflectShaderModule
		{
		public:
			Module() {};
			~Module() { spvReflectDestroyShaderModule(this); }
		};

		Module module;
		SpvReflectResult res = spvReflectCreateShaderModule(
			reflect_binary.size(),
			reflect_binary.data(),
			&module
		);

		if (res != SPV_REFLECT_RESULT_SUCCESS)
		{
			log.error("spirv_reflect failed: ", (int)res);
			return false;
		}

		// Process vertex shader input parameters into
		// input attribues for matching VBs to vertex shaders.
		if (shader.type == ShaderType::Vertex)
		{
			uint32_t inputCount = 0;
			res = spvReflectEnumerateInputVariables(&module, &inputCount, nullptr);
			if (res != SPV_REFLECT_RESULT_SUCCESS)
			{
				log.error("spirv_reflect spvReflectEnumerateInputVariables failed: ", (int)res);
				return false;
			}

			std::vector<SpvReflectInterfaceVariable*> inputs(inputCount);
			res = spvReflectEnumerateInputVariables(&module, &inputCount, inputs.data());
			if (res != SPV_REFLECT_RESULT_SUCCESS)
			{
				log.error("spirv_reflect spvReflectEnumerateInputVariables failed: ", (int)res);
				return false;
			}

			// TODO: Make sure inputs is in location order!
			for (auto var : inputs)
			{
				// Skip automatically generated inputs like SV_VertexID, SV_InstanceID, etc.
				//
				// TODO: Does this break the location?
				//
				if (var->decoration_flags & SPV_REFLECT_DECORATION_BUILT_IN)
					continue;

				InputAttribute input;

				// Get the vertex usage type from the name.
				//
				// TODO: Should we allow SV_POSITION as a input?
				// It is technically wrong but i've allowed it before.
				//
				int32_t semantic_index = 0;
				if (issemantic(var->semantic, "POSITION", &semantic_index))
				{
					input.name = "POSITION";
					input.usage = VertexUsage::Position;
				}
				else if (issemantic(var->semantic, "NORMAL", &semantic_index))
				{
					input.name = "NORMAL";
					input.usage = VertexUsage::Normal;
				}
				else if (issemantic(var->semantic, "TANGENT", &semantic_index))
				{
					input.name = "TANGENT";
					input.usage = VertexUsage::Tangent;
				}
				else if (issemantic(var->semantic, "BINORMAL", &semantic_index))
				{
					input.name = "BINORMAL";
					input.usage = VertexUsage::Binormal;
				}
				else if (issemantic(var->semantic, "TEXCOORD", &semantic_index))
				{
					input.name = "TEXCOORD";
					input.usage = VertexUsage::TextureCoordinate;
				}
				else if (issemantic(var->semantic, "COLOR", &semantic_index))
				{
					input.name = "COLOR";
					input.usage = VertexUsage::Color;
				}
				else if (issemantic(var->semantic, "BLENDINDICES", &semantic_index))
				{
					input.name = "BLENDINDICES";
					input.usage = VertexUsage::BlendIndices;
				}
				else if (issemantic(var->semantic, "BLENDWEIGHT", &semantic_index))
				{
					input.name = "BLENDWEIGHT";
					input.usage = VertexUsage::BlendWeight;
				}
				else if (issemantic(var->semantic, "DEPTH", &semantic_index))
				{
					input.name = "DEPTH";
					input.usage = VertexUsage::Depth;
				}
				else if (issemantic(var->semantic, "FOG", &semantic_index))
				{
					input.name = "FOG";
					input.usage = VertexUsage::Fog;
				}
				else if (issemantic(var->semantic, "POINTSIZE", &semantic_index))
				{
					input.name = "POINTSIZE";
					input.usage = VertexUsage::PointSize;
				}
				else if (issemantic(var->semantic, "TESSELLATEFACTOR", &semantic_index))
				{
					input.name = "TESSELLATEFACTOR";
					input.usage = VertexUsage::TessellateFactor;
				}
				else
				{
					log.error("spirv_reflect Unknown semantic name: ", input.name);
					continue;
				}

				input.index = semantic_index;
				input.location = var->location;

				shader.attributes.push_back(input);
			}
		}

		uint32_t count = 0;
		res = spvReflectEnumerateDescriptorBindings(&module, &count, nullptr);
		if (res != SPV_REFLECT_RESULT_SUCCESS)
		{
			log.error("spirv_reflect spvReflectEnumerateDescriptorBindings failed: ", (int)res);
			return false;
		}

		std::vector<SpvReflectDescriptorBinding*> bindings(count);
		res = spvReflectEnumerateDescriptorBindings(&module, &count, bindings.data());
		if (res != SPV_REFLECT_RESULT_SUCCESS)
		{
			log.error("spirv_reflect spvReflectEnumerateDescriptorBindings failed: ", (int)res);
			return false;
		}

		// Gather our constant buffers and parameters.
		for (int i=0; i < bindings.size(); i++)
		{
			SpvReflectDescriptorBinding* binding = bindings[i];
			if (binding->user_type != SPV_REFLECT_USER_TYPE_CBUFFER)
				continue;

			shader.cbuffers.push_back(ConstantBuffer());
			ConstantBuffer& cbuff = *(shader.cbuffers.end() - 1);
			cbuff.reg = binding->binding;
			cbuff.name = binding->name;
			cbuff.size = binding->block.padded_size;

			uniformSlots |= 1ul << cbuff.reg;

			VkDescriptorSetLayoutBinding sbind;
			sbind.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
			sbind.binding = binding->binding;
			sbind.descriptorCount = 1;
			sbind.stageFlags = shader.type == ShaderType::Vertex ? VK_SHADER_STAGE_VERTEX_BIT : VK_SHADER_STAGE_FRAGMENT_BIT;
			sbind.pImmutableSamplers = nullptr;
			sbindings.push_back(sbind);

			const SpvReflectBlockVariable* members = binding->block.members;
			int member_cout = binding->block.member_count;
			for (int m = 0; m < member_cout; )
			{
				const SpvReflectBlockVariable* var = members + m;

				if (var->type_description->type_name &&
					(
						strstr(var->type_description->type_name, "SLANG_ParameterGroup_") == var->type_description->type_name ||
						strcmp(var->type_description->type_name, "GlobalParams_0") == 0)
					)
				{
					if (strcmp(var->type_description->struct_member_name, binding->name) == 0)
					{
						m = 0;
						member_cout = var->member_count;
						members = var->members;
						continue;
					}
				}

				EffectParameter param;

				param.name = DeslangIdentifier(var->name);
				param.class_ = EffectParameterClass::Scalar;
				param.offset = var->offset;
				param.rows = 1;
				param.columns = 1;

				SpvReflectTypeFlags type = var->type_description->type_flags & 0xF;
				switch (type)
				{
				case SPV_REFLECT_TYPE_FLAG_VOID:
					param.type = EffectParameterType::Void;
					break;
				case SPV_REFLECT_TYPE_FLAG_BOOL:
					param.type = EffectParameterType::Bool;
					break;
				case SPV_REFLECT_TYPE_FLAG_INT:
					param.type = EffectParameterType::Int32;
					break;
				case SPV_REFLECT_TYPE_FLAG_FLOAT:
					param.type = EffectParameterType::Single;
					break;
				default:
					log.error("spirv_reflect Unsupported type: ", type);
					m++;
					continue;
				};

				const bool is_vector = var->type_description->type_flags & SPV_REFLECT_TYPE_FLAG_VECTOR;
				const bool is_matrix = var->type_description->type_flags & SPV_REFLECT_TYPE_FLAG_MATRIX;
				const bool is_struct = var->type_description->type_flags & SPV_REFLECT_TYPE_FLAG_STRUCT;
				const bool is_array = var->type_description->type_flags & SPV_REFLECT_TYPE_FLAG_ARRAY;

				if (is_matrix)
				{
					param.class_ = EffectParameterClass::Matrix;
					param.rows = var->numeric.matrix.row_count;
					param.columns = var->numeric.matrix.column_count;
				}
				else if (is_vector)
				{
					param.class_ = EffectParameterClass::Vector;
					param.rows = 1;
					param.columns = var->numeric.vector.component_count;
				}

				if (is_struct)
					param.class_ = EffectParameterClass::Struct;

				if (is_array)
				{
					EffectParameter mparam = param;
					mparam.name = std::string();
					for (int a=0; a < var->array.dims[0]; a++)
						param.elements.push_back(mparam);
				}
				
				/*
				//case D3D_SVC_OBJECT
					//param.class_ = EffectParameterClass::Object;
					//break;
				case D3D_SVC_INTERFACE_CLASS:
					log.error("DXC Unsupported class D3D_SVC_INTERFACE_CLASS");
					continue;
				case D3D_SVC_INTERFACE_POINTER:
					log.error("DXC Unsupported class D3D_SVC_INTERFACE_POINTER");
					continue;
				*/

				// Store the default value here.
				param.data.resize(param.rows * param.columns * 4, 0);

				// This is for runtime use in assigning effect parameter
				// values into the constant buffer.
				cbuff.params.push_back(ConstantBuffer::Param
					{
						(uint32_t)cbuff.parameters.size(),
						(uint16_t)param.offset,
					});

				// TODO: This is a mess... need to think out exactly how
				// EffectParameters are gatheed and shared between constant buffers.
				cbuff.parameters.push_back(param);
				shader.parameters.push_back(param);

				m++;
			}
		}

		// Gather the samplers and textures.
		std::map<UINT, SpvReflectDescriptorBinding*> samplers;
		std::map<UINT, SpvReflectDescriptorBinding*> textures;
		for (int i = 0; i < bindings.size(); i++)
		{
			SpvReflectDescriptorBinding* binding = bindings[i];

			if (binding->resource_type == SPV_REFLECT_RESOURCE_FLAG_SAMPLER)
				samplers.emplace(binding->binding, binding);
			else if (binding->resource_type == SPV_REFLECT_RESOURCE_FLAG_SRV)
				textures.emplace(binding->binding, binding);
		}

		// Process the the samplers and textures.
		// 
		// TODO: We're not handling solo samplers!
		for (auto& tex : textures)
		{
			SamplerInfo info;
			info.name = DeslangIdentifier(tex.second->name);
			info.texture_slot = tex.second->binding - SlotOffset;
			info.sampler_slot = samplers[tex.second->binding]->binding - SlotOffset;
			info.param_index = shader.parameters.size();

			VkDescriptorSetLayoutBinding sbind;
			sbind.descriptorCount = 1;
			sbind.stageFlags = shader.type == ShaderType::Vertex ? VK_SHADER_STAGE_VERTEX_BIT : VK_SHADER_STAGE_FRAGMENT_BIT;
			sbind.pImmutableSamplers = nullptr;

			if (info.texture_slot == info.sampler_slot)
			{				
				sbind.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
				sbind.binding = info.texture_slot + SlotOffset;
				sbindings.push_back(sbind);
			}
			else
			{
				if (info.texture_slot >= 0)
				{				
					sbind.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
					sbind.binding = info.texture_slot + SlotOffset;
					sbindings.push_back(sbind);
				}

				if (info.sampler_slot >= 0)
				{
					sbind.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
					sbind.binding = info.sampler_slot + SlotOffset;
					sbindings.push_back(sbind);
				}
			}

			textureSlots |= 1ul << info.texture_slot;
			samplerSlots |= 1ul << info.sampler_slot;

			EffectParameter param;
			param.name = info.name;
			param.class_ = EffectParameterClass::Object;
			param.rows = param.columns = param.offset = 0;

			switch (tex.second->image.dim)
			{
			case SpvDim1D:
				info.type = SamplerType::Sampler1D;
				param.type = EffectParameterType::Texture1D;
				textureTypes[info.texture_slot] = 0;
				break;
			case SpvDim2D:
				info.type = SamplerType::Sampler2D;
				param.type = EffectParameterType::Texture2D;
				textureTypes[info.texture_slot] = 0;
				break;
			case SpvDim3D:
			//case D3D_SRV_DIMENSION_TEXTURE2DARRAY:
				info.type = SamplerType::SamplerVolume;
				param.type = EffectParameterType::Texture3D;
				textureTypes[info.texture_slot] = 1;
				break;
			case SpvDimCube:
				info.type = SamplerType::SamplerCube;
				param.type = EffectParameterType::TextureCube;
				textureTypes[info.texture_slot] = 2;
				break;
			default:
				log.error("spirv_reflect unsupported texture type: ", tex.second->image.dim);
				continue;
			}

			shader.samplers.push_back(info);

			// Add the parameter to the shader.
			shader.parameters.push_back(param);
		}
	}

	{
		memstream mem;

		// Write the layout bindings from our cbuffers, samplers, and textures.
		mem.write((uint32_t)shader.cbuffers.size());
		mem.write(uniformSlots);
		mem.write(textureSlots);
		mem.write(samplerSlots);
		mem.write((uint8_t*)textureTypes, sizeof(textureTypes));
		mem.write((uint32_t)sbindings.size());
		mem.write((uint8_t*)sbindings.data(), sbindings.size() * sizeof(VkDescriptorSetLayoutBinding));

		// Finally write the shader bytecode.
		mem.write(shader.binary.data(), shader.binary.size());

		shader.binary = mem.buffer;
	}

	return true;
}
